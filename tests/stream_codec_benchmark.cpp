#include "H264.h"
#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <vector>

using Clock=std::chrono::steady_clock;
static double ms(Clock::duration d){return std::chrono::duration<double,std::milli>(d).count();}
static double mean(const std::vector<double>& v){return std::accumulate(v.begin(),v.end(),0.0)/v.size();}
static double p95(std::vector<double> v){std::sort(v.begin(),v.end());return v[static_cast<size_t>(0.95*(v.size()-1))];}

int main() {
    using namespace rc::video;
    if(!available) {std::cerr<<"H.264 unavailable\n";return 77;}
    for(const auto dims:{std::pair<int,int>{960,540}, {1280,720}, {1920,1080}}) {
        const int w=dims.first,h=dims.second;
        std::vector<uint8_t> src(size_t(w)*h*4),payload,out;
        Encoder codec; Decoder decoder;
        std::vector<double> times,decTimes;
        for(int i=0;i<65;++i) {
            for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
                const int bar=((x+i*9)/60)%2;
                auto* dst=src.data()+(size_t(y)*w+x)*4;
                dst[0]=uint8_t((x+y+i)%256);dst[1]=bar?44:160;dst[2]=uint8_t((y+i*3)%256);dst[3]=255;
            }
            // Change parameters late to validate a bounded adaptation/decoder refresh.
            const int fps=i<50?60:45;
            const auto a=Clock::now();
            if(!codec.encode(src.data(),w,h,w*4,fps,payload,i<50?100:70)) return 1;
            const auto b=Clock::now();
            int gotW=0,gotH=0;
            if(!decoder.decode(payload.data(),payload.size(),out,gotW,gotH) ||
               gotW!=w || gotH!=h || out.size()!=src.size()) return 2;
            const auto c=Clock::now();
            if(i>=5 && i<50) {times.push_back(ms(b-a));decTimes.push_back(ms(c-b));}
        }
        std::cout<<std::fixed<<std::setprecision(2)<<w<<"x"<<h<<" synthetic frames, 60 target: encode "
                  <<mean(times)<<" ms avg / "<<p95(times)<<" ms p95; decode "
                  <<mean(decTimes)<<" ms avg / "<<p95(decTimes)<<" ms p95; no capture/network/UI\n";
    }
}
