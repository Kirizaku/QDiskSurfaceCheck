#pragma once

#include "device.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

struct PrivilegedSmartResult {
    std::string output;
    std::string error;
    int exitCode = 1;
};

class PrivilegedClient {
public:
    PrivilegedClient();
    ~PrivilegedClient();
    PrivilegedClient(const PrivilegedClient&) = delete;
    PrivilegedClient& operator=(const PrivilegedClient&) = delete;

    void start();
    std::unique_ptr<Device> openDisk(const std::filesystem::path& path, bool direct);
    PrivilegedSmartResult readSmart(const std::filesystem::path& path);

    // Used by the read-only Device proxy while scan work runs on worker threads
    std::vector<std::string> request(const std::string& line);
    void readExact(char* data, std::size_t size);
    std::uint32_t readRemote(std::uint64_t id, std::uint64_t offset, char* buffer, std::uint32_t count, std::int64_t& latencyNs);
    void closeRemote(std::uint64_t id);

private:
    std::mutex m_mutex;
    int m_toHelper = -1;
    int m_fromHelper = -1;
    int m_process = -1;
};
