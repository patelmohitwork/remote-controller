#pragma once
#include <algorithm>
#include <cmath>
namespace rc::hostlayout {
inline constexpr int contentWidth=620, contentHeight=810;
// Frame and margin allowance keeps the complete native layout visible on
// common 720p/768p as well as larger desktop work areas.
inline double fit(int availableWidth,int availableHeight,int frameWidth,int frameHeight){
    const double w=double(std::max(1,availableWidth-frameWidth-16))/contentWidth;
    const double h=double(std::max(1,availableHeight-frameHeight-16))/contentHeight;
    return std::clamp(std::min(w,h),0.55,1.0);
}
inline int px(int v,double scale){return static_cast<int>(std::lround(v*scale));}
}
