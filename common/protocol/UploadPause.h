#pragma once
#include <atomic>
#include <cstdint>

namespace rc::transfer {
// The original authenticated connection and both open streams remain alive.
// Pausing never changes a transfer ID or authorizes seeking to an offset.
class UploadPause {
    static constexpr uint64_t inactive = 0;
    static constexpr uint64_t active = 1;
    std::atomic<uint64_t> state{inactive};
public:
    static constexpr uint64_t maxPauseMs = 120000;
    enum class Mode { Inactive, Sending, Paused, Expired };
    void begin() noexcept { state.store(active); }
    void end() noexcept { state.store(inactive); }
    Mode mode(uint64_t now) const noexcept {
        const auto s=state.load();
        if(s==inactive) return Mode::Inactive;
        if(s==active) return Mode::Sending;
        const auto at=s-2;
        return now>=at && now-at<maxPauseMs?Mode::Paused:Mode::Expired;
    }
    Mode toggle(uint64_t now) noexcept {
        auto s=state.load();
        while (s!=inactive) {
            if(s!=active && (now<s-2 || now-(s-2)>=maxPauseMs)) return Mode::Expired;
            const auto next=s==active?now+2:active;
            if (state.compare_exchange_weak(s,next)) return next==active?Mode::Sending:Mode::Paused;
        }
        return Mode::Inactive;
    }
};
}
