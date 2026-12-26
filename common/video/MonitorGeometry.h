#pragma once
#include <algorithm>
#include <cstdint>
namespace rc::video {
struct MonitorRect {
    int x=0,y=0,w=0,h=0;
    bool valid()const {return w>0 && h>0 && w<=32768 && h<=32768;}
    bool operator==(const MonitorRect& other)const {return x==other.x&&y==other.y&&w==other.w&&h==other.h;}
};
inline int mapAxis(int pixel,int scaled,int origin,int extent) {
    if(scaled<1||extent<1)return origin;
    const auto clipped=std::clamp(pixel,0,scaled-1);
    // Endpoint-preserving mapping avoids rounding beyond the selected monitor.
    const auto local=scaled==1 ? std::int64_t(extent-1)/2 :
        std::int64_t(clipped)*(extent-1)/(scaled-1);
    return int(std::int64_t(origin)+local);
}
}
