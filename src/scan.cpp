#include "scan.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <system_error>
#include <vector>

ScanSummary scan(Device& source, const ScanOptions& options,
                 const std::function<void(const BlockResult&)>& onBlock,
                 const std::function<bool()>& shouldStop) {
    const auto size = source.size();
    if (options.offset > size || (options.length && *options.length > size - options.offset)) {
        throw std::invalid_argument("scan range exceeds source size");
    }
    const auto length = options.length.value_or(size - options.offset);
    if (options.blockSize == 0 || options.blockSize > maxBlockSize) {
        throw std::invalid_argument("block size must be between 1 and 67108864 bytes");
    }
    const auto alignment = source.alignment();
    if (alignment == 0) {
        throw std::runtime_error("source reported an invalid sector size");
    }
    if (options.offset % alignment || length % alignment || options.blockSize % alignment) {
        throw std::invalid_argument("offset, length and block size must be multiples of "
                                    + std::to_string(alignment) + " bytes");
    }

    using Clock = std::chrono::steady_clock;
    std::vector<char> buffer(static_cast<std::size_t>(std::min<std::uint64_t>(length, options.blockSize)));
    ScanSummary summary;
    while (summary.processed < length && !(shouldStop && shouldStop())) {
        const auto count = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(length - summary.processed, options.blockSize));
        BlockResult result{options.offset + summary.processed, count, 0, 0, ReadStatus::ioError, {}};
        const auto started = Clock::now();
        try {
            result.read = source.scanBlock(result.offset, buffer.data(), count);
            result.status = result.read == count ? ReadStatus::ok : ReadStatus::shortRead;
        } catch (const std::system_error& error) {
            if (error.code() == std::errc::timed_out) {
                result.status = ReadStatus::timeout;
            }
            result.error = error.what();
        }
        result.latencyNs = source.lastReadLatencyNs();
        if (result.latencyNs < 0) {
            result.latencyNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started).count();
        }

        summary.processed += count;
        summary.failed += result.status != ReadStatus::ok;
        onBlock(result);
    }
    return summary;
}
