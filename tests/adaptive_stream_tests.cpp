#ifdef NDEBUG
#undef NDEBUG
#endif
#include "AdaptiveStream.h"
#include "MonitorGeometry.h"
#include "ScaleBgra.h"
#include <cassert>
int main(){
    using namespace rc::video;
    AdaptiveStream a(40,75);
    for(unsigned i=0;i<15;i++)a.observe(i*200,8,30);
    assert(a.fps()==40 && a.quality()<75 && a.bitratePercent()<100);
    for(unsigned i=0;i<300;i++)a.observe(4000+i*200,100,100);
    assert(a.fps()>=8 && a.fps()<40 && a.quality()==35 && a.bitratePercent()==30);
    for(unsigned i=0;i<5000;i++)a.observe(65000+i*100,1,1);
    assert(a.fps()==40 && a.quality()==75 && a.bitratePercent()==100);
    AdaptiveStream cpu(60,75);
    for(unsigned i=0;i<20;i++) cpu.observe(i*200,45,0);
    assert(cpu.fps()<60 && cpu.quality()==75 && cpu.bitratePercent()==100);
    AdaptiveStream mixed(60,75);
    for(unsigned i=0;i<50;i++) mixed.observe(i*100,(i%2)?5:25,(i%2)?25:5);
    assert(mixed.fps()==60 && mixed.bitratePercent()<100);
    // Reproduce the old 8-FPS trap: after expensive moving frames, a quiet desktop
    // should recover its capture cadence without requiring transmitted frames.
    AdaptiveStream recovery(60,75);
    for(unsigned i=0;i<200;i++)recovery.observeUs(i*250,108000,200);
    assert(recovery.fps()==8);
    for(unsigned i=0;i<1200;i++)recovery.observeIdle(50000+i*50,2000);
    assert(recovery.fps()==60);
    // A mapped 4x2 BGRA texture with padded rows, resized to 2x2; do not read padding.
    ScaleBgra scaler;std::vector<uint8_t> padded(48,0xEE),scaled;
    for(int y=0;y<2;++y)for(int x=0;x<4;++x)for(int c=0;c<4;++c)padded[y*24+x*4+c]=uint8_t(y*40+x*4+c);
    assert(scaler.configure(4,2,2,2)&&scaler.copy(padded.data(),24,scaled)&&scaled.size()==16);
    assert(scaled[0]==0&&scaled[4]==8&&scaled[8]==40&&scaled[12]==48);
    assert(!scaler.copy(padded.data(),12,scaled));
    assert(!scaler.configure(4,2,5,2));
    AdaptiveStream low(3,20);
    for(unsigned i=0;i<100;i++)low.observe(i*300,1000,1000);
    assert(low.fps()==3 && low.quality()==20);
    assert(mapAxis(-10,960,-1920,1920)==-1920);
    assert(mapAxis(959,960,-1920,1920)==-1);
    assert(mapAxis(960,960,-1920,1920)==-1);
    assert(mapAxis(499,500,0,1000)==999);
    assert(mapAxis(0,1,-1080,1080)==-541);
}
