#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace rc::video {
// Reusable nearest-neighbor scaler for a mapped DXGI texture. Maps only the
// selected output, respects RowPitch and never reads padding as image data.
class ScaleBgra {
    int sw_=0,sh_=0,dw_=0,dh_=0;
    std::vector<size_t> xs_,ys_;
public:
    bool configure(int sw,int sh,int dw,int dh){
        if(sw<1||sh<1||dw<1||dh<1||sw>8192||sh>8192||dw>sw||dh>sh||uint64_t(dw)*dh>32000000ULL)return false;
        sw_=sw;sh_=sh;dw_=dw;dh_=dh;xs_.resize(dw);ys_.resize(dh);
        for(int x=0;x<dw;++x)xs_[x]=size_t(uint64_t(x)*sw/dw)*4;
        for(int y=0;y<dh;++y)ys_[y]=size_t(uint64_t(y)*sh/dh);
        return true;
    }
    bool copy(const void* mapped,size_t pitch,std::vector<uint8_t>& out)const{
        if(!mapped||!sw_||pitch<size_t(sw_)*4||pitch>131072)return false;
        out.resize(size_t(dw_)*dh_*4);
        const auto* base=static_cast<const uint8_t*>(mapped);
        for(int y=0;y<dh_;++y){
            const auto* src=base+ys_[y]*pitch;auto* dst=out.data()+size_t(y)*dw_*4;
            if(dw_==sw_)memcpy(dst,src,size_t(dw_)*4);
            else for(int x=0;x<dw_;++x)memcpy(dst+size_t(x)*4,src+xs_[x],4);
        }
        return true;
    }
};
}
