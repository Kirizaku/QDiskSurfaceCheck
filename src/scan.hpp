#pragma once

#include "device.hpp"

#include <functional>
#include <optional>
#include <string>

constexpr std::uint32_t defaultBlockSize = 128 * 1024;

struct ScanOptions {
    std::uint64_t offset = 0;
    std::optional<std::uint64_t> length;
    std::uint32_t blockSize = defaultBlockSize;
};

enum class ReadStatus { ok, shortRead, ioError, timeout };

struct BlockResult {
    std::uint64_t offset;
    std::uint32_t requested;
    std::uint32_t read;
    std::int64_t latencyNs;
    ReadStatus status;
    std::string error;
};

struct ScanSummary {
    std::uint64_t processed = 0;
    std::uint64_t failed = 0;
};

constexpr std::uint32_t maxBlockSize = 64 * 1024 * 1024;
ScanSummary scan(Device& source, const ScanOptions& options,
                 const std::function<void(const BlockResult&)>& onBlock,
                 const std::function<bool()>& shouldStop = {});
