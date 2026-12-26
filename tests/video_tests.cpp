#include "H264.h"
#include "VideoNegotiation.h"
#include "ConnectionInput.h"
#include "H264AnnexB.h"
#include "Nv12Conversion.h"
#include "NvidiaHardwareFixture.h"
#include <cmath>
#include <iostream>

static int flags = 0;
static void check(bool ok,const char* why) { if(!ok){std::cerr<<why<<'\n';++flags;} }

int main() {
    using namespace rc::video;
    char name[64]="Viewer";
    check(!offeredH264(name),"legacy request remains JPEG");
    offerH264(name);
    check(offeredH264(name) && std::strcmp(name,"Viewer")==0,"offer preserves legacy name");
    name[63]='?';
    check(!offeredH264(name),"partial magic must not negotiate");
    check(useH264(true,true,true) && !useH264(true,false,true) && !useH264(false,true,true),
          "both ends and preference must agree");
    check(rc::parsePort("65535")==65535 && rc::parsePort(" 5000 ")==5000 &&
        !rc::parsePort("65536") && !rc::parsePort("0") && !rc::parsePort("12x"),"port ranges");
    check(rc::validHost("desk-1.local") && rc::validHost("192.168.1.12") &&
        !rc::validHost("http://host") && !rc::validHost(""),"endpoint validation");
    check(targetBitrate(1920,1080,60)==3800000 && targetBitrate(1920,1080,60,30)==1140000 &&
          targetBitrate(16,16,1)==150000 && maxBitrate(3800000)<=4200000,"video rate budget and limits");
    std::vector<uint8_t> normalized;
    const uint8_t avcc[]={0,0,0,2,0x67,0x11,0,0,0,2,0x68,0x22,0,0,0,2,0x65,0x33};
    check(normalizeH264(avcc,sizeof(avcc),normalized),"AVCC conversion to Annex B");
    const auto nals=inspectAnnexB(normalized.data(),normalized.size());
    check(nals.sps&&nals.pps&&nals.idr&&nals.picture,"SPS, PPS, IDR detected");
    const uint8_t truncated[]={0,0,0,5,0x67,0x00};
    check(!normalizeH264(truncated,sizeof(truncated),normalized),"malformed NAL length rejected");
    std::vector<uint8_t> header={0,0,0,1,0x67,0x11,0,0,0,1,0x68,0x22};
    std::vector<uint8_t> idr={0,0,0,1,0x65,0x22};check(withParameterSets(idr,header,true)&&inspectAnnexB(idr.data(),idr.size()).sps,"first IDR receives parameter sets");
    std::vector<uint8_t> nonKey={0,0,0,1,0x41,0x22};check(!withParameterSets(nonKey,header,true),"first non-IDR fails closed to software");
    std::vector<uint8_t> bgra(16*16*4,0),nv12(16*16*3/2);for(size_t i=3;i<bgra.size();i+=4)bgra[i]=255;
    check(bgraToNv12(bgra.data(),16,16,64,nv12.data(),nv12.size())&&nv12[0]==16&&nv12[256]==128&&nv12[257]==128,"NV12 black color and chroma");
    check(!bgraToNv12(bgra.data(),16,16,64,nv12.data(),10),"NV12 capacity safely bounded");
    constexpr int W=320,H=192;
    std::vector<uint8_t> src(W*H*4),bits,out;
    Encoder enc; Decoder dec; int w=0,h=0;
    if (!available) {
        check(!enc.encode(src.data(),W,H,W*4,30,bits),"JPEG-only build does not advertise a working codec");
        return flags!=0;
    }
    // Regression: a valid NVIDIA 1440p hardware IDR initially had bufferStatus=0
    // and one pending frame. Decode must emit that first frame on a static desktop.
    {Decoder hardwareDecoder;size_t offset=0;std::vector<uint8_t> hwPixels;int hwW=0,hwH=0;
     for(const auto length:rc::test::nvidiaProbeAccessUnits){
        check(hardwareDecoder.decode(rc::test::nvidiaProbeStream+offset,length,hwPixels,hwW,hwH)&&hwW==2560&&hwH==1440&&hwPixels.size()==size_t(2560)*1440*4,"real NVIDIA synthetic stream round-trip including pending first IDR");
        offset+=length;
     }
     check(offset==sizeof(rc::test::nvidiaProbeStream),"hardware fixture packet boundaries");
    }
    for(int n=0;n<8;++n) {
        for(int j=0;j<H;++j) for(int i=0;i<W;++i) {
            auto* p=src.data()+(j*W+i)*4;
            p[0]=25+n*5;p[1]=80+i/4;p[2]=145+j/4;p[3]=255;
        }
        bool ok=true;
        // RC can skip a frame without reporting an encoding error.
        for(int retry=0;retry<30;++retry){
            ok=enc.encode(src.data(),W,H,W*4,30,bits,n<3?100:n<6?60:100);
            if(!ok || !bits.empty()) break;
        }
        if(!ok || bits.empty() ||
           !dec.decode(bits.data(),bits.size(),out,w,h) || w!=W || h!=H || out.size()!=src.size()) {
            check(false,"encode/decode or decoded geometry failed"); return 1;
        }
        double err=0;
        for(size_t i=0;i<out.size();++i)err+=std::abs(int(out[i])-int(src[i]));
        check(err/out.size()<18,"decoded colors within lossy tolerance");
    }
    dec.reset(); enc.forceKeyframe();
    bool keyOk=true;
    for(int retry=0;retry<30;++retry){
        keyOk=enc.encode(src.data(),W,H,W*4,30,bits);
        if(!keyOk || !bits.empty())break;
    }
    check(keyOk && !bits.empty() && dec.decode(bits.data(),bits.size(),out,w,h),
          "fresh decoder can resume from a forced keyframe");
    check(!enc.encode(src.data(),319,H,W*4,30,bits),"odd width returns JPEG fallback");
    // Use changing, high-entropy frames at a deliberately low bitrate so
    // OpenH264 actually exercises its frame-skip path. Skips must be successful
    // empty outputs, and every transmitted access unit must still decode.
    constexpr int SW=640,SH=360;
    std::vector<uint8_t> noise(SW*SH*4);
    Encoder stress; Decoder stressDecoder;
    uint32_t seed=0x12345678u;
    int sent=0,skipped=0;
    for(int n=0;n<90;++n) {
        for(size_t i=0;i<noise.size();i+=4) {
            seed=seed*1664525u+1013904223u;
            noise[i]=uint8_t(seed>>24);noise[i+1]=uint8_t(seed>>16);
            noise[i+2]=uint8_t(seed>>8);noise[i+3]=255;
        }
        if(!stress.encode(noise.data(),SW,SH,SW*4,60,bits,30)) {
            check(false,"rate-controlled encoder returned failure");break;
        }
        if(bits.empty()){++skipped;continue;}
        ++sent;
        if(!stressDecoder.decode(bits.data(),bits.size(),out,w,h) || w!=SW || h!=SH){
            check(false,"rate-controlled H.264 output did not decode");break;
        }
    }
    std::cout<<"Rate-controlled stress frames: sent="<<sent<<", deliberate skip="<<skipped<<"\n";
    check(sent>0 && skipped>0,"rate-control skip path exercised");
    if(!flags)std::cout<<"H.264 BGRA round-trip, fallback, and negotiation checks passed\n";
    return flags!=0;
}
