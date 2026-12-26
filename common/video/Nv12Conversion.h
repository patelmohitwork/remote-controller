#pragma once
#include <cstddef>
#include <cstdint>
#include <algorithm>
namespace rc::video {
inline uint8_t nv12Clamp(int x){return uint8_t(std::clamp(x,0,255));}
// Same BT.601 limited-range coefficients as existing OpenH264 conversion.
inline bool bgraToNv12(const uint8_t*bgra,int width,int height,int stride,uint8_t*out,size_t capacity){
    if(!bgra||!out||width<16||height<16||width>4096||height>4096||width%2||height%2||stride<width*4)return false;
    const size_t n=size_t(width)*height;if(capacity<n+n/2)return false;uint8_t*uv=out+n;
    for(int y=0;y<height;y+=2)for(int x=0;x<width;x+=2){int r=0,g=0,b=0;
        for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){const auto*p=bgra+size_t(y+dy)*stride+size_t(x+dx)*4;const int B=p[0],G=p[1],R=p[2];out[size_t(y+dy)*width+x+dx]=nv12Clamp(((66*R+129*G+25*B+128)>>8)+16);r+=R;g+=G;b+=B;}
        const size_t offset=size_t(y/2)*width+x;uv[offset]=nv12Clamp(((-38*r-74*g+112*b+512)>>10)+128);uv[offset+1]=nv12Clamp(((112*r-94*g-18*b+512)>>10)+128);
    }return true;
}
}
