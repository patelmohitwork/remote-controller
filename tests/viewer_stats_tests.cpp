#include "StreamStats.h"
#include <cmath>
#include <iostream>

static int failures = 0;
static void check(bool pass, const char* message) {
    if (!pass) { std::cerr << message << "\n"; ++failures; }
}
static bool near(double a, double b) { return std::abs(a-b) < 0.001; }

int main() {
    rc::StreamStats s;
    check(!s.snapshot(100).hasFrame, "no frame before the first decode");
    for (unsigned i=0;i<60;++i) s.record(4000 + i*30, 6000, 1920, 1080);
    auto full = s.snapshot(6000);
    check(full.hasFrame && !full.stale && full.width==1920 && full.height==1080, "live frame and dimensions");
    check(near(full.framesPerSecond,30) && near(full.payloadMbps,1.44), "separate frame and payload rates");
    s.record(5000, 99999, 1, 1);
    check(s.snapshot(6000).width==1920, "out-of-order sample ignored");
    const auto idle = s.snapshot(8000);
    check(idle.stale && near(idle.framesPerSecond,0) && near(idle.payloadMbps,0), "idle rate goes to zero");
    s.record(8100,12000,1280,720);
    const auto next = s.snapshot(8100);
    check(!next.stale && next.width==1280 && next.height==720 && near(next.framesPerSecond,.5), "new data clears idle and updates geometry");
    rc::StreamStats burst;
    for (unsigned i=0;i<1000;++i) burst.record(0, 20, 1, 1);
    check(near(burst.snapshot(0).framesPerSecond, 1000), "same-tick burst is counted");
    check(!burst.snapshot(2000).framesPerSecond, "whole bucket expires");
    return failures != 0;
}
