#include "privileged_client.hpp"

#include <stdexcept>

#ifdef __linux__
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <cerrno>
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <stdexcept>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {

void writeAll(int fd, const char* data, std::size_t size) {
    while (size) {
        const auto written = ::write(fd, data, size);
        if (written > 0) {
            data += written;
            size -= static_cast<std::size_t>(written);
        } else if (written == -1 && errno == EINTR) {
            continue;
        } else {
            throw std::runtime_error("privileged disk helper stopped");
        }
    }
}

std::string readLine(int fd) {
    std::string line;
    for (;;) {
        char ch;
        const auto got = ::read(fd, &ch, 1);
        if (got == 0) throw std::runtime_error("privileged disk helper closed its output");
        if (got == -1 && errno == EINTR) continue;
        if (got == -1) throw std::runtime_error("could not read from privileged disk helper");
        if (ch == '\n') return line;
        if (line.size() >= 8192) throw std::runtime_error("invalid response from privileged disk helper");
        line.push_back(ch);
    }
}

std::vector<std::string_view> split(std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t start = 0;
    for (;;) {
        const auto end = line.find('\t', start);
        fields.push_back(line.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) return fields;
        start = end + 1;
    }
}

template <typename Number>
Number parse(std::string_view value) {
    Number result{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
        throw std::runtime_error("invalid response from privileged disk helper");
    }
    return result;
}

class RemoteDisk final : public Device {
public:
    RemoteDisk(PrivilegedClient& client, std::uint64_t id, std::uint64_t size, std::uint32_t alignment)
        : m_client(client), m_id(id), m_size(size), m_alignment(alignment) {}
    ~RemoteDisk() override { m_client.closeRemote(m_id); }
    std::uint64_t size() const override { return m_size; }
    std::uint32_t alignment() const override { return m_alignment; }
    std::uint32_t read(std::uint64_t offset, char* buffer, std::uint32_t count) override {
        return m_client.readRemote(m_id, offset, buffer, count, m_latencyNs);
    }
    std::uint32_t scanBlock(std::uint64_t offset, char*, std::uint32_t count) override {
        m_latencyNs = -1;
        return m_client.readRemote(m_id, offset, nullptr, count, m_latencyNs);
    }
    std::int64_t lastReadLatencyNs() const override { return m_latencyNs; }
private:
    PrivilegedClient& m_client;
    std::uint64_t m_id;
    std::uint64_t m_size;
    std::uint32_t m_alignment;
    std::int64_t m_latencyNs = -1;
};

} // namespace

PrivilegedClient::PrivilegedClient() = default;

PrivilegedClient::~PrivilegedClient() {
    std::lock_guard lock(m_mutex);
    if (m_toHelper >= 0) {
        try { writeAll(m_toHelper, "QUIT\n", 5); } catch (...) {}
        ::close(m_toHelper);
        m_toHelper = -1;
    }
    if (m_fromHelper >= 0) {
        ::close(m_fromHelper);
        m_fromHelper = -1;
    }
    if (m_process > 0) {
        int status = 0;
        while (::waitpid(m_process, &status, 0) == -1 && errno == EINTR) {}
    }
}

void PrivilegedClient::start() {
    std::lock_guard lock(m_mutex);
    if (m_process > 0) return;
    const auto appDir = QCoreApplication::applicationDirPath();
    QString helper;
    for (const auto& candidate : {appDir + QStringLiteral("/qdisksurfacecheck-helper"),
                                  appDir + QStringLiteral("/../libexec/qdisksurfacecheck-helper"),
                                  QStringLiteral("/usr/libexec/qdisksurfacecheck-helper"),
                                  QStringLiteral("/usr/local/libexec/qdisksurfacecheck-helper"),
                                  QStringLiteral("/usr/lib/qdisksurfacecheck/qdisksurfacecheck-helper")}) {
        const QFileInfo info(candidate);
        if (info.isFile() && info.isExecutable()) { helper = info.canonicalFilePath(); break; }
    }
    if (helper.isEmpty()) throw std::runtime_error("The privileged disk helper is missing from this installation.");

    const bool elevate = geteuid() != 0;
    std::unique_ptr<QTemporaryDir> staging;
    if (elevate && !qEnvironmentVariableIsEmpty("APPIMAGE")) {
        const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (cache.isEmpty() || !QDir().mkpath(cache)) {
            throw std::runtime_error("Cannot create the AppImage helper cache directory.");
        }
        staging = std::make_unique<QTemporaryDir>(cache + QStringLiteral("/helper-XXXXXX"));
        if (!staging->isValid()) throw std::runtime_error(staging->errorString().toStdString());
        const auto copy = staging->filePath(QStringLiteral("qdisksurfacecheck-helper"));
        QFile source(helper);
        if (!source.copy(copy)) {
            throw std::runtime_error("Cannot copy the AppImage helper: " + source.errorString().toStdString());
        }
        if (!QFile::setPermissions(copy, QFile::ReadOwner | QFile::ExeOwner) ||
            ::access(QFile::encodeName(copy).constData(), X_OK) != 0) {
            throw std::runtime_error("Cannot execute the AppImage helper from " + cache.toStdString());
        }
        helper = copy;
    }

    int input[2], output[2];
    if (::pipe2(input, O_CLOEXEC) == -1) throw std::runtime_error("Could not create helper input pipe.");
    if (::pipe2(output, O_CLOEXEC) == -1) {
        ::close(input[0]); ::close(input[1]);
        throw std::runtime_error("Could not create helper output pipe.");
    }
    const auto pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
    if (elevate && pkexec.isEmpty()) {
        ::close(input[0]); ::close(input[1]); ::close(output[0]); ::close(output[1]);
        throw std::runtime_error("pkexec is required to authorize physical disk access at startup.");
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, input[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
    for (const int fd : {input[0], input[1], output[0], output[1]}) {
        if (fd != STDIN_FILENO && fd != STDOUT_FILENO && fd != STDERR_FILENO) {
            posix_spawn_file_actions_addclose(&actions, fd);
        }
    }
    const auto command = elevate ? pkexec : helper;
    const QByteArray commandBytes = QFile::encodeName(command);
    const QByteArray helperBytes = QFile::encodeName(helper);
    char* args[] = {const_cast<char*>(commandBytes.constData()),
                    elevate ? const_cast<char*>(helperBytes.constData()) : nullptr, nullptr};
    pid_t child = -1;
    const int error = ::posix_spawnp(&child, commandBytes.constData(), &actions, nullptr, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(input[0]); ::close(output[1]);
    if (error != 0) {
        ::close(input[1]); ::close(output[0]);
        throw std::runtime_error("Could not start " + command.toStdString() + ": " + std::strerror(error));
    }
    m_process = child;
    m_toHelper = input[1];
    m_fromHelper = output[0];
    try {
        if (readLine(m_fromHelper) != "READY") throw std::runtime_error("The privileged disk helper did not become ready.");
    } catch (...) {
        ::close(m_toHelper); ::close(m_fromHelper);
        m_toHelper = m_fromHelper = -1;
        int status = 0;
        pid_t waited;
        do { waited = ::waitpid(m_process, &status, 0); } while (waited == -1 && errno == EINTR);
        m_process = -1;
        if (waited < 0) throw;
        if (WIFSIGNALED(status)) {
            throw std::runtime_error("Disk helper terminated by signal " + std::to_string(WTERMSIG(status)));
        }
        if (!WIFEXITED(status)) throw;
        const int code = WEXITSTATUS(status);
        if (elevate && code == 126) throw std::runtime_error("Administrator authorization was canceled.");
        if (elevate && code == 127) {
            throw std::runtime_error("pkexec could not authorize or launch the disk helper (exit 127). "
                                     "Check that a polkit authentication agent is running.");
        }
        throw std::runtime_error("Disk helper exited before it was ready (exit " + std::to_string(code) + ").");
    }
}

std::vector<std::string> PrivilegedClient::request(const std::string& line) {
    writeAll(m_toHelper, line.data(), line.size());
    writeAll(m_toHelper, "\n", 1);
    const auto header = readLine(m_fromHelper);
    const auto fields = split(header);
    if (!fields.empty() && fields[0] == "ERR" && fields.size() == 3) {
        const auto errorCode = parse<int>(fields[1]);
        const auto size = parse<std::size_t>(fields[2]);
        if (size > 1024 * 1024) throw std::runtime_error("invalid error response from privileged disk helper");
        std::string message(size, '\0');
        readExact(message.data(), message.size());
        if (errorCode != 0) throw std::system_error(errorCode, std::generic_category(), message);
        throw std::runtime_error(message);
    }
    std::vector<std::string> result;
    result.reserve(fields.size());
    for (const auto field : fields) result.emplace_back(field);
    return result;
}

void PrivilegedClient::readExact(char* data, std::size_t size) {
    while (size) {
        const auto got = ::read(m_fromHelper, data, size);
        if (got > 0) {
            data += got;
            size -= static_cast<std::size_t>(got);
        } else if (got == -1 && errno == EINTR) continue;
        else throw std::runtime_error("privileged disk helper stopped during a disk read");
    }
}

std::unique_ptr<Device> PrivilegedClient::openDisk(const std::filesystem::path& path, bool direct) {
    std::lock_guard lock(m_mutex);
    const auto pathBytes = path.string();
    if (pathBytes.find_first_of("\t\r\n") != std::string::npos) throw std::invalid_argument("invalid device path");
    const auto fields = request("OPEN\t" + pathBytes + "\t" + (direct ? "1" : "0"));
    if (fields.size() != 4 || fields[0] != "OK") throw std::runtime_error("invalid response from privileged disk helper");
    return std::make_unique<RemoteDisk>(*this, parse<std::uint64_t>(fields[1]),
        parse<std::uint64_t>(fields[2]), parse<std::uint32_t>(fields[3]));
}

std::uint32_t PrivilegedClient::readRemote(std::uint64_t id, std::uint64_t offset, char* buffer, std::uint32_t count, std::int64_t& latencyNs) {
    std::lock_guard lock(m_mutex);
    const std::string command = buffer ? "READ\t" : "SCAN\t";
    const auto fields = request(command + std::to_string(id) + "\t" + std::to_string(offset) + "\t" + std::to_string(count));
    if (fields.size() != 3 || fields[0] != "OK") throw std::runtime_error("invalid response from privileged disk helper");
    const auto actual = parse<std::uint32_t>(fields[1]);
    if (actual > count) throw std::runtime_error("invalid disk read size from privileged disk helper");
    latencyNs = parse<std::int64_t>(fields[2]);
    if (buffer) readExact(buffer, actual);
    return actual;
}

void PrivilegedClient::closeRemote(std::uint64_t id) {
    std::lock_guard lock(m_mutex);
    if (m_toHelper < 0) return;
    try { request("CLOSE\t" + std::to_string(id)); } catch (...) {}
}

PrivilegedSmartResult PrivilegedClient::readSmart(const std::filesystem::path& path) {
    std::lock_guard lock(m_mutex);
    const auto pathBytes = path.string();
    if (pathBytes.find_first_of("\t\r\n") != std::string::npos) throw std::invalid_argument("invalid device path");
    const auto fields = request("SMART\t" + pathBytes);
    if (fields.size() != 4 || fields[0] != "SMART") throw std::runtime_error("invalid response from privileged disk helper");
    PrivilegedSmartResult result;
    result.exitCode = parse<int>(fields[1]);
    const auto outputSize = parse<std::size_t>(fields[2]);
    const auto errorSize = parse<std::size_t>(fields[3]);
    if (outputSize > 8 * 1024 * 1024 || errorSize > 8 * 1024 * 1024) {
        throw std::runtime_error("smartctl returned an unexpectedly large report");
    }
    result.output.resize(outputSize);
    result.error.resize(errorSize);
    readExact(result.output.data(), outputSize);
    readExact(result.error.data(), errorSize);
    return result;
}

#else
PrivilegedClient::PrivilegedClient() = default;
PrivilegedClient::~PrivilegedClient() = default;
void PrivilegedClient::start() {}
std::unique_ptr<Device> PrivilegedClient::openDisk(const std::filesystem::path&, bool) {
    throw std::runtime_error("privileged disk access is available on Linux only");
}
PrivilegedSmartResult PrivilegedClient::readSmart(const std::filesystem::path&) {
    throw std::runtime_error("privileged SMART access is available on Linux only");
}
#endif
