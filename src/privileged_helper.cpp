#include "device.hpp"
#include "scan.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <csignal>
#include <filesystem>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <memory>
#include <poll.h>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace {

void writeAll(const char* data, std::size_t size) {
    while (size) {
        const auto written = ::write(STDOUT_FILENO, data, size);
        if (written > 0) {
            data += written;
            size -= static_cast<std::size_t>(written);
        } else if (written == -1 && errno == EINTR) {
            continue;
        } else {
            throw std::runtime_error("helper output closed");
        }
    }
}

void writeLine(std::string_view line) {
    writeAll(line.data(), line.size());
    writeAll("\n", 1);
}

std::string readPipeLine() {
    std::string line;
    for (;;) {
        char ch;
        const auto got = ::read(STDIN_FILENO, &ch, 1);
        if (got == 0) return {};
        if (got == -1 && errno == EINTR) continue;
        if (got == -1) throw std::runtime_error("helper input failed");
        if (ch == '\n') return line;
        if (line.size() >= 8192) throw std::runtime_error("request line too long");
        line.push_back(ch);
    }
}

std::vector<std::string_view> split(std::string_view line) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (;;) {
        const auto end = line.find('\t', start);
        parts.push_back(line.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) return parts;
        start = end + 1;
    }
}

template <typename Number>
Number number(std::string_view value) {
    Number result{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
        throw std::invalid_argument("invalid numeric helper request");
    }
    return result;
}

void validateDevicePath(std::string_view value) {
    if (value.size() < 6 || value.substr(0, 5) != "/dev/" ||
        value.find_first_of("\t\r\n") != std::string_view::npos) {
        throw std::invalid_argument("expected a device path under /dev");
    }
}

void replyError(const std::string& message, int errorCode = 0) {
    const std::string header = "ERR\t" + std::to_string(errorCode) + "\t" +
                               std::to_string(message.size()) + "\n";
    writeAll(header.data(), header.size());
    writeAll(message.data(), message.size());
}

struct SmartResult {
    int status = 1;
    std::string output;
    std::string error;
};

SmartResult runSmart(std::string_view device) {
    validateDevicePath(device);
    const std::string path(device);
    struct stat info{};
    if (::stat(path.c_str(), &info) == -1 || (!S_ISBLK(info.st_mode) && !S_ISCHR(info.st_mode))) {
        throw std::invalid_argument("expected a block or character device");
    }

    const char* program = nullptr;
    for (const char* candidate : {"/usr/sbin/smartctl", "/usr/bin/smartctl"}) {
        if (::access(candidate, X_OK) == 0) { program = candidate; break; }
    }
    if (!program) throw std::runtime_error("smartctl is not installed");

    int outPipe[2], errPipe[2];
    if (::pipe2(outPipe, O_CLOEXEC) == -1) {
        throw std::runtime_error("could not create smartctl output pipes");
    }
    if (::pipe2(errPipe, O_CLOEXEC) == -1) {
        ::close(outPipe[0]); ::close(outPipe[1]);
        throw std::runtime_error("could not create smartctl output pipes");
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, outPipe[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, errPipe[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, outPipe[0]);
    posix_spawn_file_actions_addclose(&actions, errPipe[0]);
    char all[] = "-a", json[] = "--json=v", separator[] = "--";
    char* args[] = {const_cast<char*>(program), all, json, separator, const_cast<char*>(path.c_str()), nullptr};
    pid_t pid = -1;
    const int spawnError = posix_spawn(&pid, program, &actions, nullptr, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(outPipe[1]);
    ::close(errPipe[1]);
    if (spawnError != 0) {
        ::close(outPipe[0]); ::close(errPipe[0]);
        throw std::runtime_error("could not start smartctl");
    }

    SmartResult result;
    bool outOpen = true, errOpen = true;
    std::array<char, 8192> buffer{};
    pollfd descriptors[2]{{outPipe[0], POLLIN, 0}, {errPipe[0], POLLIN, 0}};
    while (outOpen || errOpen) {
        const int ready = ::poll(descriptors, 2, -1);
        if (ready == -1 && errno == EINTR) continue;
        if (ready == -1) break;
        for (int i = 0; i < 2; ++i) {
            const bool& open = i == 0 ? outOpen : errOpen;
            if (!open || !(descriptors[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            const auto count = ::read(descriptors[i].fd, buffer.data(), buffer.size());
            if (count > 0) {
                auto& destination = i == 0 ? result.output : result.error;
                if (destination.size() + static_cast<std::size_t>(count) > 8 * 1024 * 1024) {
                    ::kill(pid, SIGKILL);
                    outOpen = errOpen = false;
                    break;
                }
                destination.append(buffer.data(), static_cast<std::size_t>(count));
            } else if (count == 0 || (count == -1 && errno != EINTR)) {
                (i == 0 ? outOpen : errOpen) = false;
                descriptors[i].fd = -1;
            }
        }
    }
    ::close(outPipe[0]); ::close(errPipe[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) == -1 && errno == EINTR) {}
    if (WIFEXITED(status)) result.status = WEXITSTATUS(status);
    else throw std::runtime_error("smartctl terminated unexpectedly");
    return result;
}

void serve() {
    std::map<std::uint64_t, std::unique_ptr<Device>> disks;
    std::uint64_t nextId = 1;
    std::vector<char> data;
    writeLine("READY");
    for (;;) {
        const auto line = readPipeLine();
        if (line.empty()) return;
        try {
            const auto fields = split(line);
            if (fields[0] == "QUIT" && fields.size() == 1) return;
            if (fields[0] == "OPEN" && fields.size() == 3) {
                validateDevicePath(fields[1]);
                if (fields[2] != "0" && fields[2] != "1") throw std::invalid_argument("invalid direct-read flag");
                auto disk = openDisk(std::filesystem::path(fields[1]), fields[2] == "1");
                const auto id = nextId++;
                const auto size = disk->size();
                const auto alignment = disk->alignment();
                disks.emplace(id, std::move(disk));
                writeLine("OK\t" + std::to_string(id) + "\t" + std::to_string(size) + "\t" + std::to_string(alignment));
            } else if ((fields[0] == "READ" || fields[0] == "SCAN") && fields.size() == 4) {
                const auto id = number<std::uint64_t>(fields[1]);
                const auto offset = number<std::uint64_t>(fields[2]);
                const auto count = number<std::uint32_t>(fields[3]);
                const auto found = disks.find(id);
                if (found == disks.end() || count == 0 || count > maxBlockSize) throw std::invalid_argument("invalid disk read request");
                data.resize(count);
                const auto started = std::chrono::steady_clock::now();
                const auto actual = found->second->read(offset, data.data(), count);
                const auto latency = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - started).count();
                writeLine("OK\t" + std::to_string(actual) + "\t" + std::to_string(latency));
                if (fields[0] == "READ") writeAll(data.data(), actual);
            } else if (fields[0] == "CLOSE" && fields.size() == 2) {
                disks.erase(number<std::uint64_t>(fields[1]));
                writeLine("OK");
            } else if (fields[0] == "SMART" && fields.size() == 2) {
                const auto result = runSmart(fields[1]);
                writeLine("SMART\t" + std::to_string(result.status) + "\t" +
                          std::to_string(result.output.size()) + "\t" + std::to_string(result.error.size()));
                writeAll(result.output.data(), result.output.size());
                writeAll(result.error.data(), result.error.size());
            } else {
                throw std::invalid_argument("unknown helper request");
            }
        } catch (const std::system_error& error) {
            replyError(error.what(), error.code().value());
        } catch (const std::exception& error) {
            replyError(error.what());
        }
    }
}

} // namespace

int main() {
    try {
        serve();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
