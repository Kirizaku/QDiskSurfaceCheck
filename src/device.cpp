#include "device.hpp"

#include <array>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <algorithm>

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>

namespace {

std::string diskModel(const std::filesystem::path& path) {
    const auto handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }

    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;
    std::array<char, 4096> response{};
    DWORD returned = 0;
    const bool success = DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query),
                                         response.data(), static_cast<DWORD>(response.size()), &returned,
                                         nullptr) != FALSE;
    CloseHandle(handle);
    if (!success || returned < sizeof(STORAGE_DEVICE_DESCRIPTOR) || returned > response.size()) {
        return {};
    }

    STORAGE_DEVICE_DESCRIPTOR descriptor{};
    std::memcpy(&descriptor, response.data(), sizeof(descriptor));
    const auto field = [&](DWORD offset) -> std::string {
        if (offset < sizeof(STORAGE_DESCRIPTOR_HEADER) || offset >= returned) {
            return {};
        }
        const auto* begin = response.data() + offset;
        const auto* end = static_cast<const char*>(std::memchr(begin, '\0', returned - offset));
        if (!end) {
            return {};
        }
        std::string value(begin, end);
        const auto first = value.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            return {};
        }
        return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
    };

    const auto vendor = field(descriptor.VendorIdOffset);
    const auto model = field(descriptor.ProductIdOffset);
    if (model.empty()) {
        return vendor;
    }
    if (vendor.empty() || model == vendor || model.compare(0, vendor.size() + 1, vendor + ' ') == 0) {
        return model;
    }
    return vendor + ' ' + model;
}

class Disk final : public Device {
public:
    explicit Disk(const std::filesystem::path& path, bool direct) {
        const auto name = path.native();
        const std::wstring prefix = L"\\\\.\\PhysicalDrive";
        if (name.compare(0, prefix.size(), prefix) != 0 || name.size() == prefix.size() ||
            name.find_first_not_of(L"0123456789", prefix.size()) != std::wstring::npos) {
            throw std::invalid_argument("expected \\\\.\\PhysicalDriveN");
        }
        m_handle = CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, direct ? FILE_FLAG_NO_BUFFERING : 0, nullptr);
        if (m_handle == INVALID_HANDLE_VALUE) {
            fail("open physical disk");
        }
        DISK_GEOMETRY_EX geometry{};
        DWORD returned = 0;
        if (!DeviceIoControl(m_handle, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0,
                             &geometry, sizeof(geometry), &returned, nullptr)) {
            const auto error = GetLastError();
            CloseHandle(m_handle);
            throw std::system_error(error, std::system_category(), "query disk geometry");
        }
        m_size = static_cast<std::uint64_t>(geometry.DiskSize.QuadPart);
        m_sector = geometry.Geometry.BytesPerSector;
    }

    ~Disk() override {
        if (m_buffer) {
            VirtualFree(m_buffer, 0, MEM_RELEASE);
        }
        CloseHandle(m_handle);
    }
    std::uint64_t size() const override { return m_size; }
    std::uint32_t alignment() const override { return m_sector; }

    std::uint32_t read(std::uint64_t offset, char* buffer, std::uint32_t count) override {
        LARGE_INTEGER position{};
        position.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(m_handle, position, nullptr, FILE_BEGIN)) {
            fail("seek physical disk");
        }
        // Volume and disk handles can require an aligned I/O buffer
        if (count > m_capacity) {
            void* allocation = VirtualAlloc(nullptr, count, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (!allocation) {
                fail("allocate disk read buffer");
            }
            if (m_buffer) {
                VirtualFree(m_buffer, 0, MEM_RELEASE);
            }
            m_buffer = allocation;
            m_capacity = count;
        }
        DWORD readBytes = 0;
        if (!ReadFile(m_handle, m_buffer, count, &readBytes, nullptr)) {
            const auto error = GetLastError();
            if (error == ERROR_SEM_TIMEOUT || error == ERROR_TIMEOUT) {
                throw std::system_error(std::make_error_code(std::errc::timed_out), "read physical disk");
            }
            throw std::system_error(error, std::system_category(), "read physical disk");
        }
        std::memcpy(buffer, m_buffer, readBytes);
        return readBytes;
    }

private:
    [[noreturn]] static void fail(const char* operation) {
        throw std::system_error(GetLastError(), std::system_category(), operation);
    }

    HANDLE m_handle;
    void* m_buffer = nullptr;
    std::uint32_t m_capacity = 0;
    std::uint64_t m_size;
    std::uint32_t m_sector;
};

} // namespace
#elif defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

class Disk final : public Device {
public:
    explicit Disk(const std::filesystem::path& path, bool direct) : m_direct(direct) {
        m_fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | (direct ? O_DIRECT : 0));
        if (m_fd == -1) {
            throw std::system_error(errno, std::generic_category(), "open block device");
        }
        inspect();
    }

    ~Disk() override {
        std::free(m_buffer);
        close(m_fd);
    }
    std::uint64_t size() const override { return m_size; }
    std::uint32_t alignment() const override { return m_sector; }

    std::uint32_t read(std::uint64_t offset, char* buffer, std::uint32_t count) override {
        char* destination = buffer;
        if (m_direct) {
            if (count > m_capacity) {
                void* allocation = nullptr;
                const auto pageSize = sysconf(_SC_PAGESIZE);
                const auto alignment = std::max<std::size_t>(
                    pageSize > 0 ? static_cast<std::size_t>(pageSize) : 4096, m_sector);
                const int error = posix_memalign(&allocation, alignment, count);
                if (error != 0) {
                    throw std::system_error(error, std::generic_category(), "allocate direct read buffer");
                }
                std::free(m_buffer);
                m_buffer = allocation;
                m_capacity = count;
            }
            destination = static_cast<char*>(m_buffer);
        }
        ssize_t result;
        do {
            result = pread(m_fd, destination, count, static_cast<off_t>(offset));
        } while (result == -1 && errno == EINTR);
        if (result == -1) {
            throw std::system_error(errno, std::generic_category(), "read block device");
        }
        if (m_direct) {
            std::memcpy(buffer, destination, static_cast<std::size_t>(result));
        }
        return static_cast<std::uint32_t>(result);
    }

private:
    void inspect() {
        struct stat info{};
        if (fstat(m_fd, &info) == -1) {
            failOpen("inspect block device");
        }
        if (!S_ISBLK(info.st_mode)) {
            close(m_fd);
            throw std::invalid_argument("expected a Linux block device");
        }
        if (ioctl(m_fd, BLKGETSIZE64, &m_size) == -1 ||
            ioctl(m_fd, BLKSSZGET, &m_sector) == -1) {
            failOpen("query block device geometry");
        }
    }

    [[noreturn]] void failOpen(const char* operation) {
        const auto error = errno;
        close(m_fd);
        throw std::system_error(error, std::generic_category(), operation);
    }

    int m_fd;
    bool m_direct;
    void* m_buffer = nullptr;
    std::uint32_t m_capacity = 0;
    std::uint64_t m_size;
    std::uint32_t m_sector;
};

} // namespace
#endif

std::unique_ptr<Device> openDisk(const std::filesystem::path& path, bool direct) {
#if defined(_WIN32) || defined(__linux__)
    return std::make_unique<Disk>(path, direct);
#else
    (void)path;
    (void)direct;
    throw std::runtime_error("physical disk access is unavailable on this platform");
#endif
}

std::vector<DiskEntry> listDisks() {
    std::vector<DiskEntry> disks;
#ifdef __linux__
    for (const auto& entry : std::filesystem::directory_iterator("/sys/block")) {
        const auto name = entry.path().filename();
        const auto path = std::filesystem::path("/dev") / name;
        std::error_code error;
        if (!std::filesystem::is_block_file(path, error) ||
            !std::filesystem::exists(entry.path() / "device", error)) {
            continue;
        }
        std::ifstream modelFile(entry.path() / "device/model");
        std::string model;
        std::getline(modelFile, model);
        if (const auto last = model.find_last_not_of(" \t\r"); last != std::string::npos) {
            model.erase(last + 1);
        } else {
            model.clear();
        }
        disks.push_back({path, model});
    }
#elif defined(_WIN32)
    std::vector<wchar_t> names(32768);
    while (!QueryDosDeviceW(nullptr, names.data(), static_cast<DWORD>(names.size()))) {
        const auto error = GetLastError();
        if (error != ERROR_INSUFFICIENT_BUFFER || names.size() >= 1048576) {
            throw std::system_error(error, std::system_category(), "list physical disks");
        }
        names.resize(names.size() * 2);
    }
    for (const wchar_t* name = names.data(); *name;) {
        const std::wstring entry(name);
        if (entry.compare(0, 13, L"PhysicalDrive") == 0 &&
            entry.size() > 13 && entry.find_first_not_of(L"0123456789", 13) == std::wstring::npos) {
            const auto path = std::filesystem::path(L"\\\\.\\" + entry);
            disks.push_back({path, diskModel(path)});
        }
        name += entry.size() + 1;
    }
#endif
    std::sort(disks.begin(), disks.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.path < rhs.path;
    });
    return disks;
}
