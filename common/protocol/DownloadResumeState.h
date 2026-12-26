#pragma once

#include "TransferValidation.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <streambuf>
#include <string>

namespace rc::transfer {
struct DownloadResumeTicket {
    std::string path;
    uint64_t fileSize{}, sentBytes{}, stoppedAt{};
    std::array<uint8_t, 32> sha256{};

    bool matches(const std::string& candidate, uint64_t size, uint64_t offset,
                 const uint8_t* hash, uint64_t now) const {
        return !path.empty() && candidate == path && size == fileSize &&
            validDownloadPrefix(size, offset) && offset <= sentBytes &&
            now >= stoppedAt && now-stoppedAt < downloadPauseMs &&
            hash && std::memcmp(sha256.data(), hash, sha256.size()) == 0;
    }
};

// Present a bounded (optionally cancellable) prefix of the already-open
// source to the existing streaming SHA-256 implementation.
class CancelAwareBuffer final : public std::streambuf {
public:
    CancelAwareBuffer(std::streambuf* source, const std::atomic<bool>& cancelled,
                      uint64_t limit = UINT64_MAX) : source_(source), cancelled_(cancelled), remaining_(limit) {}
    uint64_t bytesRead() const { return read_; }
protected:
    std::streamsize xsgetn(char* target, std::streamsize count) override {
        if (cancelled_ || !remaining_ || count <= 0) return 0;
        const auto n = source_->sgetn(target, static_cast<std::streamsize>(std::min<uint64_t>(remaining_, count)));
        remaining_ -= static_cast<uint64_t>(n);
        read_ += static_cast<uint64_t>(n);
        return n;
    }
    int_type underflow() override {
        return cancelled_ || !remaining_ ? traits_type::eof() : source_->sgetc();
    }
private:
    std::streambuf* source_;
    const std::atomic<bool>& cancelled_;
    uint64_t remaining_;
    uint64_t read_ = 0;
};
}
