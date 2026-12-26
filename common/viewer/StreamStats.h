#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>

namespace rc {

struct StreamSnapshot {
    double framesPerSecond = 0;
    double payloadMbps = 0;
    unsigned width = 0;
    unsigned height = 0;
    bool hasFrame = false;
    bool stale = false;
};

// This class is intentionally independent of Windows. Call from one thread or lock externally.
class StreamStats {
public:
    void record(std::uint64_t nowMs, std::size_t bytes, unsigned width, unsigned height) {
        if (hasFrame_ && nowMs < lastFrame_) return;
        if (!hasFrame_) firstFrame_ = nowMs;
        hasFrame_ = true;
        lastFrame_ = nowMs;
        width_ = width;
        height_ = height;
        trim(nowMs);
        if (!buckets_.empty() && buckets_.back().last / 100 == nowMs / 100) {
            auto& b = buckets_.back();
            b.last = nowMs;
            ++b.frames;
            b.bytes += bytes;
        } else {
            buckets_.push_back({nowMs, 1, bytes});
        }
    }

    StreamSnapshot snapshot(std::uint64_t nowMs) {
        if (!hasFrame_ || nowMs < lastFrame_) return {};
        trim(nowMs);
        std::uint64_t bytes = 0, frames = 0;
        for (const auto& b : buckets_) {
            bytes += b.bytes;
            frames += b.frames;
        }
        const auto duration = std::clamp(nowMs - firstFrame_, std::uint64_t{1000}, windowMs);
        return {frames * 1000.0 / duration, bytes * 0.008 / duration,
                width_, height_, true, nowMs - lastFrame_ >= windowMs};
    }

private:
    struct Bucket { std::uint64_t last, frames, bytes; };
    static constexpr std::uint64_t windowMs = 2000;
    std::deque<Bucket> buckets_;
    std::uint64_t firstFrame_ = 0, lastFrame_ = 0;
    unsigned width_ = 0, height_ = 0;
    bool hasFrame_ = false;

    void trim(std::uint64_t nowMs) {
        while (!buckets_.empty() && nowMs >= buckets_.front().last &&
               nowMs - buckets_.front().last >= windowMs) {
            buckets_.pop_front();
        }
    }
};

} // namespace rc
