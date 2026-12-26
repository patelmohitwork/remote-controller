#pragma once
#include <algorithm>
#include <chrono>

namespace rc::video {
// Integral nanosecond pacing avoids the 16-ms truncation at 60 fps.
// Never burst delayed frames after a socket stall; restart cadence instead.
class FramePacer {
public:
    using Clock=std::chrono::steady_clock;
    using Time=Clock::time_point;
    static std::chrono::nanoseconds period(int fps) {
        return std::chrono::nanoseconds(1000000000LL/std::clamp(fps,1,60));
    }
    Time next(Time started,Time now,int fps) {
        const auto step=period(fps);
        if(!started_ || fps!=fps_) {
            started_=true;fps_=fps;deadline_=started;
        }
        deadline_+=step;
        if(deadline_<=now) deadline_=now;
        return deadline_;
    }
    void reset(){started_=false;}
private:
    Time deadline_{};
    bool started_=false;
    int fps_=0;
};
}
