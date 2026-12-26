#include "MfHardwareEncoder.h"
#include <iostream>
#include <chrono>
#include <string>
#include <vector>
#include <algorithm>
int main(int argc,char**argv){
    using namespace rc::video;using Clock=std::chrono::steady_clock;
    const std::string selection=argc>1?argv[1]:"auto";
    const UINT vendor=selection=="amd"?0x1002:selection=="nvidia"?0x10de:selection=="intel"?0x8086:0;
    if(selection!="auto"&&!vendor){std::cerr<<"Usage: rc_hardware_selftest [auto|amd|nvidia|intel] [720|1440]\n";return 2;}
    const int h=argc>2 && std::string(argv[2])=="720"?720:1440,w=h*16/9,fps=60;
    MfHardwareEncoder hw;int actualFps=fps;
    if(!hw.start(w,h,actualFps,targetBitrate(w,h,actualFps),vendor)){
        hw.reset();actualFps=30;
        if(!hw.start(w,h,actualFps,targetBitrate(w,h,actualFps),vendor)){
            std::cout<<"No compatible hardware encoder for "<<selection<<": "<<hw.failure()<<"\nNormal Remote Expert will fall back to CPU OpenH264.\n";return 3;}
    }
    Decoder decoder;std::vector<uint8_t> p(size_t(w)*h*4),bits,decoded;
    constexpr int frames=120;double encode=0,decode=0;size_t length=0;int dw=0,dh=0;
    for(int n=0;n<frames;++n){
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){size_t i=(size_t(y)*w+x)*4;const bool moving=x>(n*21)%w&&x<(n*21)%w+w/4&&y>h/4&&y<3*h/4;const uint8_t text=((x/13+y/18+n/3)%4)?230:50;p[i]=moving?text:uint8_t(x*150/w);p[i+1]=moving?text:uint8_t(y*150/h);p[i+2]=moving?text:90;p[i+3]=255;}
        const auto t=Clock::now();if(!hw.encode(p.data(),w*4,n*1000/actualFps,bits)||bits.empty()){std::cerr<<"Hardware encode failed: "<<hw.failure()<<"\n";return 1;}encode+=std::chrono::duration<double,std::milli>(Clock::now()-t).count();length+=bits.size();
        const auto d=Clock::now();if(!decoder.decode(bits.data(),bits.size(),decoded,dw,dh)||dw!=w||dh!=h){std::cerr<<"Round-trip H264 decode failed at frame "<<n<<"\n";return 1;}decode+=std::chrono::duration<double,std::milli>(Clock::now()-d).count();
    }
    std::cout<<"Encoder: "<<hw.engine()<<" | "<<w<<"x"<<h<<" | requested "<<actualFps<<" FPS\nFrames encoded and decoded: "<<frames<<"\nMean encode ms: "<<encode/frames<<"\nMean CPU decode ms: "<<decode/frames<<"\nNominal payload Mb/s: "<<length*8.0/(frames/double(actualFps)*1e6)<<"\nPASS - synthetic only, not live capture/network performance.\n";
    return 0;
}
