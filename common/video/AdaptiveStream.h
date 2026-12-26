#pragma once
#include <algorithm>
#include <cstdint>

namespace rc::video {
// A conservative local budget controller. Send time includes local socket
// backpressure, not RTT or measured link speed. Limits never exceed the
// host's selected maxima. Favor frame rate over visual quality on congestion.
class AdaptiveStream {
    int maxFps_, maxQuality_;
    int fps_, quality_, level_=100;
    unsigned over_=0, networkOver_=0, under_=0;
    std::uint64_t lastChange_=0;
public:
    explicit AdaptiveStream(int fps=60,int quality=75)
        : maxFps_(std::clamp(fps,1,60)),maxQuality_(std::clamp(quality,10,100)),
          fps_(maxFps_),quality_(maxQuality_) {}
    int fps() const { return fps_; }
    int quality() const { return quality_; }
    int bitratePercent() const { return level_; }
    int delayMs() const { return std::max(1,1000/fps_); }
    bool observe(std::uint64_t now,unsigned encodeMs,unsigned sendMs) {
        return observeUs(now,uint64_t(encodeMs)*1000,uint64_t(sendMs)*1000);
    }
    bool observeIdle(std::uint64_t now,std::uint64_t captureUs){
        // A static desktop does not produce encoded frames. Still learn about
        // the capture budget and probe upward so a previous motion burst
        // cannot leave the stream permanently at the minimum FPS.
        return observeUs(now,captureUs,0);
    }
    bool observeUs(std::uint64_t now,std::uint64_t encodeUs,std::uint64_t sendUs) {
        const auto elapsed=encodeUs+sendUs;
        const auto budget=(1000000ULL/static_cast<unsigned>(fps_));
        if(elapsed>budget) {
            over_=std::min(over_+1,20u); under_=0;
            if(sendUs*100>=budget*35) networkOver_=std::min(networkOver_+1,20u);
        } else if(elapsed*100<budget*80 && sendUs*100<budget*25) {
            under_=std::min(under_+1,150u);over_=networkOver_=0;
        } else {over_=networkOver_=under_=0;}
        if(now-lastChange_<2500) return false;
        const int previousFps=fps_,previousQuality=quality_,previousLevel=level_;
        if(over_>=8) {
            // Sustained network pressure: reduce compressed bitrate and JPEG
            // quality first. Only reduce FPS after these have hit their floors.
            // CPU-only overload needs a lower capture/encode cadence instead.
            const int qualityFloor=std::min(maxQuality_,35);
            if(networkOver_*2>=over_ && (quality_>qualityFloor || level_>30)) {
                quality_=std::max(qualityFloor,quality_-10);
                level_=std::max(30,level_-20);
            } else {
                fps_=std::max(std::min(8,maxFps_),fps_-std::max(1,fps_/5));
            }
        } else if(under_>=25) {
            // Restore cadence first. Restore quality separately so that a single
            // adjustment can't simultaneously increase frame frequency and size.
            if(fps_<maxFps_)
                fps_=std::min(maxFps_,fps_+std::max(2,fps_/4));
            else {
                quality_=std::min(maxQuality_,quality_+4);
                level_=std::min(100,level_+8);
            }
        }
        if(previousFps==fps_&&previousQuality==quality_&&previousLevel==level_)return false;
        lastChange_=now;over_=networkOver_=under_=0;return true;
    }
};
}
