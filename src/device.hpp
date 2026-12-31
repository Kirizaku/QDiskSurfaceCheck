#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class Device {
public:
    virtual ~Device() = default;
    virtual std::uint64_t size() const = 0;
    virtual std::uint32_t alignment() const = 0;
    virtual std::uint32_t read(std::uint64_t offset, char* buffer, std::uint32_t count) = 0;
    virtual std::uint32_t scanBlock(std::uint64_t offset, char* buffer, std::uint32_t count) {
        return read(offset, buffer, count);
    }
    virtual std::int64_t lastReadLatencyNs() const { return -1; }
};

std::unique_ptr<Device> openDisk(const std::filesystem::path& path, bool direct = false);

struct DiskEntry {
    std::filesystem::path path;
    std::string model;
};

std::vector<DiskEntry> listDisks();
