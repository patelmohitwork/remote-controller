#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
namespace rc::video {
inline constexpr size_t maxAccessUnitBytes=8*1024*1024;
struct H264Nals {bool sps=false,pps=false,idr=false,picture=false;};
inline size_t annexStart(const uint8_t* p,size_t n,size_t i){
    if(i+3<=n&&p[i]==0&&p[i+1]==0&&p[i+2]==1)return 3;
    if(i+4<=n&&p[i]==0&&p[i+1]==0&&p[i+2]==0&&p[i+3]==1)return 4;
    return 0;
}
inline H264Nals inspectAnnexB(const uint8_t*p,size_t n){H264Nals a{};if(!p)return a;for(size_t i=0;i+3<n;++i){const size_t k=annexStart(p,n,i);if(!k||i+k>=n)continue;const uint8_t type=p[i+k]&31;a.sps|=type==7;a.pps|=type==8;a.idr|=type==5;a.picture|=type>=1&&type<=5;i+=k-1;}return a;}
inline bool normalizeH264(const uint8_t*p,size_t n,std::vector<uint8_t>&out){
    out.clear();if(!p||n<5||n>maxAccessUnitBytes)return false;
    if(annexStart(p,n,0)){out.assign(p,p+n);return true;}
    // Some driver MFTs return four-byte big-endian NAL sizes. Validate each length.
    size_t offset=0;while(offset+4<=n){uint32_t len=uint32_t(p[offset])<<24|uint32_t(p[offset+1])<<16|uint32_t(p[offset+2])<<8|p[offset+3];offset+=4;
        if(!len||len>n-offset||out.size()+4+len>maxAccessUnitBytes){out.clear();return false;}
        out.insert(out.end(),{0,0,0,1});out.insert(out.end(),p+offset,p+offset+len);offset+=len;}
    if(offset!=n||out.empty()){out.clear();return false;}return true;
}
inline bool withParameterSets(std::vector<uint8_t>&bytes,const std::vector<uint8_t>&header,bool first){
    const auto n=inspectAnnexB(bytes.data(),bytes.size());if(!n.picture)return false;
    if(first&&!n.idr)return false;
    if(n.idr&&(!n.sps||!n.pps)){
        const auto h=inspectAnnexB(header.data(),header.size());if(!h.sps||!h.pps||header.size()+bytes.size()>maxAccessUnitBytes)return false;
        bytes.insert(bytes.begin(),header.begin(),header.end());
    }return true;
}
}
