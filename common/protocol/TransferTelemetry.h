#pragma once
#include <algorithm>
#include <cstdint>

namespace rc::transfer {
struct TransferRate {
    uint64_t bytesPerSecond{};
    uint64_t etaSeconds{};
};

inline TransferRate estimateRate(uint64_t done, uint64_t total, uint64_t elapsedMs) {
    if (elapsedMs < 750 || done == 0 || done > total) return {};
    // Floating point avoids overflowing a byte count when converting ms -> s.
    const auto speed = static_cast<uint64_t>(std::min(1.0e12, (static_cast<double>(done) * 1000.0) / static_cast<double>(elapsedMs)));
    if (!speed) return {};
    const uint64_t remaining = total - done;
    return {speed, remaining / speed + (remaining % speed != 0 ? 1u : 0u)};
}
}
