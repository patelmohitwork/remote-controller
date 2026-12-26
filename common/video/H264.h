#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <thread>
#ifdef RC_HAVE_OPENH264
#include <wels/codec_api.h>
#endif
namespace rc::video {
inline bool validSize(int w,int h){return w>=16 && h>=16 && w<=4096 && h<=4096 && w%2==0 && h%2==0;}
inline uint8_t clampByte(int x){return static_cast<uint8_t>(std::clamp(x,0,255));}
// Nominal compressed-video budget: leave roughly 1 Mbps of a 5 Mbps
// path available for protocol overhead, control messages and short bursts.
// The codec's target is an average, not a hard network throughput guarantee.
inline int targetBitrate(int w,int h,int fps,int percent=100){
 const int64_t raw=std::clamp<int64_t>(int64_t(w)*h*fps/7,150000,3800000);
 return int(std::clamp<int64_t>(raw*std::clamp(percent,30,100)/100,150000,3800000));
}
inline int maxBitrate(int target){return std::min(4200000,target+target/10);}
#ifdef RC_HAVE_OPENH264
inline constexpr bool available=true;
class Encoder {
 ISVCEncoder* p=nullptr; int w_=0,h_=0,fps_=0,bitratePercent_=0; bool force_=true; std::int64_t timestampUs_=0,firstTimestampMs_=-1,lastTimestampMs_=-1; std::vector<uint8_t> planes_;
public:
 Encoder()=default; Encoder(const Encoder&)=delete; Encoder& operator=(const Encoder&)=delete; ~Encoder(){reset();}
 void reset(){if(p){p->Uninitialize();WelsDestroySVCEncoder(p);p=nullptr;}w_=h_=fps_=bitratePercent_=0;force_=true;timestampUs_=0;firstTimestampMs_=lastTimestampMs_=-1;}
 void forceKeyframe(){force_=true;}
 bool encode(const uint8_t* bgra,int w,int h,int stride,int fps,std::vector<uint8_t>& out,int bitratePercent=100,std::int64_t presentationMs=-1){
  out.clear(); if(!bgra || !validSize(w,h) || stride<w*4 || stride>65536 || fps<1 || fps>60)return false;
  bitratePercent=std::clamp(bitratePercent,30,100);
  // Update bitrate on the same encoder; don't emit a fresh IDR and reset
  // its rate-control state on every adaptive bitrate adjustment.
  if(p && w==w_ && h==h_ && fps==fps_ && bitratePercent!=bitratePercent_){
   const int prev=targetBitrate(w,h,fps,bitratePercent_);
   const int next=targetBitrate(w,h,fps,bitratePercent);
   SBitrateInfo rate{SPATIAL_LAYER_ALL,next}, maxRate{SPATIAL_LAYER_ALL,maxBitrate(next)};
   const auto setRate=[&]{return p->SetOption(ENCODER_OPTION_BITRATE,&rate)==0;};
   const auto setMax=[&]{return p->SetOption(ENCODER_OPTION_MAX_BITRATE,&maxRate)==0;};
   if((next>=prev ? setMax()&&setRate() : setRate()&&setMax())) bitratePercent_=bitratePercent;
   else reset(); // Safe fallback for codec versions lacking runtime adjustment.
  }
  if(!p||w!=w_||h!=h_||fps!=fps_||bitratePercent!=bitratePercent_){reset();if(WelsCreateSVCEncoder(&p)!=0 || !p)return false;
   SEncParamExt e{}; if(p->GetDefaultParams(&e)!=0){reset();return false;}
   const int bitrate=targetBitrate(w,h,fps,bitratePercent);
   e.iUsageType=SCREEN_CONTENT_REAL_TIME;e.iPicWidth=w;e.iPicHeight=h;e.iTargetBitrate=bitrate;e.iMaxBitrate=maxBitrate(bitrate);e.iRCMode=RC_TIMESTAMP_MODE;e.fMaxFrameRate=float(fps);e.iTemporalLayerNum=1;e.iSpatialLayerNum=1;e.iComplexityMode=LOW_COMPLEXITY;e.iMultipleThreadIdc=1;e.bEnableFrameSkip=true;e.bEnableAdaptiveQuant=false;e.bEnableBackgroundDetection=false;e.iMinQp=22;e.iMaxQp=48;e.uiIntraPeriod=unsigned(fps*2);
   auto& l=e.sSpatialLayers[0];l.iVideoWidth=w;l.iVideoHeight=h;l.fFrameRate=float(fps);l.iSpatialBitrate=bitrate;l.iMaxSpatialBitrate=maxBitrate(bitrate);
   const auto cpu=std::thread::hardware_concurrency();
   const int workers=cpu>=8 && std::int64_t(w)*h>=1280*720 ? 4 :
       cpu>=4 && std::int64_t(w)*h>=640*360 ? 2 : 1;
   if(workers>1) {
       e.iMultipleThreadIdc=workers;
       l.sSliceArgument.uiSliceMode=SM_FIXEDSLCNUM_SLICE;
       l.sSliceArgument.uiSliceNum=workers;
   }
   if(p->InitializeExt(&e)!=0){
       if(workers<=1){reset();return false;}
       reset(); if(WelsCreateSVCEncoder(&p)!=0 || !p)return false;
       e.iMultipleThreadIdc=1;l.sSliceArgument.uiSliceMode=SM_SINGLE_SLICE;l.sSliceArgument.uiSliceNum=1;
       if(p->InitializeExt(&e)!=0){reset();return false;}
   }
   w_=w;h_=h;fps_=fps;bitratePercent_=bitratePercent;
  }
  const size_t count=size_t(w)*h; planes_.resize(count+count/2); auto* y=planes_.data(); auto* u=y+count; auto* v=u+count/4;
  for(int j=0;j<h;j+=2)for(int i=0;i<w;i+=2){int R=0,G=0,B=0;for(int dj=0;dj<2;++dj)for(int di=0;di<2;++di){auto* a=bgra+size_t(j+dj)*stride+size_t(i+di)*4;const int b=a[0],g=a[1],r=a[2];y[size_t(j+dj)*w+i+di]=clampByte(((66*r+129*g+25*b+128)>>8)+16);R+=r;G+=g;B+=b;}
   u[size_t(j/2)*(w/2)+i/2]=clampByte(((-38*R-74*G+112*B+512)>>10)+128);v[size_t(j/2)*(w/2)+i/2]=clampByte(((112*R-94*G-18*B+512)>>10)+128);}
  SSourcePicture pic{};pic.iColorFormat=videoFormatI420;pic.iPicWidth=w;pic.iPicHeight=h;pic.iStride[0]=w;pic.iStride[1]=pic.iStride[2]=w/2;pic.pData[0]=y;pic.pData[1]=u;pic.pData[2]=v;if(presentationMs>=0){if(firstTimestampMs_<0)firstTimestampMs_=presentationMs;
      const auto elapsed=std::max<std::int64_t>(0,presentationMs-firstTimestampMs_);
      lastTimestampMs_=std::max(lastTimestampMs_+1,elapsed);
  }else{lastTimestampMs_=std::max(lastTimestampMs_+1,timestampUs_/1000);timestampUs_+=1000000/fps;}
  pic.uiTimeStamp=lastTimestampMs_;
  if(force_ && p->ForceIntraFrame(true)!=0){reset();return false;}
  SFrameBSInfo info{};if(p->EncodeFrame(&pic,&info)!=0){reset();return false;}
  // A deliberate RC skip is successful with no NAL units. The caller
  // should send nothing, not fall back to JPEG or mark pixels as delivered.
  // Retain a pending forced keyframe if the codec skipped it.
  if(info.eFrameType==videoFrameTypeSkip)return true;
  if(info.iLayerNum<1 || info.iLayerNum>MAX_LAYER_NUM_OF_FRAME){reset();return false;}
  force_=false;
  for(int i=0;i<info.iLayerNum;++i){const auto& layer=info.sLayerInfo[i];size_t n=0;if(!layer.pBsBuf || !layer.pNalLengthInByte || layer.iNalCount<1 || layer.iNalCount>4096){out.clear();reset();return false;}for(int k=0;k<layer.iNalCount;++k){const int z=layer.pNalLengthInByte[k];if(z<1 || out.size()+n>8*1024*1024 || size_t(z)>8*1024*1024-out.size()-n){out.clear();reset();return false;}n+=size_t(z);}out.insert(out.end(),layer.pBsBuf,layer.pBsBuf+n);}
  return !out.empty();
 }
};
class Decoder {
 ISVCDecoder* p=nullptr;
public:
 Decoder()=default;Decoder(const Decoder&)=delete;Decoder& operator=(const Decoder&)=delete;~Decoder(){reset();}
 void reset(){if(p){p->Uninitialize();WelsDestroyDecoder(p);p=nullptr;}}
 bool decode(const uint8_t* data,size_t len,std::vector<uint8_t>& out,int& w,int& h){
  w=h=0;out.clear();if(!data||len<5||len>8*1024*1024)return false;
  if(!p){if(WelsCreateDecoder(&p)!=0||!p)return false;SDecodingParam d{};d.uiTargetDqLayer=255;d.sVideoProperty.size=sizeof(SVideoProperty);d.sVideoProperty.eVideoBsType=VIDEO_BITSTREAM_AVC;d.eEcActiveIdc=ERROR_CON_DISABLE;if(p->Initialize(&d)!=0){reset();return false;}}
  uint8_t* planes[3]{};SBufferInfo info{};const auto state=p->DecodeFrameNoDelay(data,int(len),planes,&info);
  if(state!=dsErrorFree)return false;
  // Some low-latency hardware Main-profile encoders advertise a one-frame
  // display reorder buffer even without B pictures. OpenH264 may report an
  // error-free decode but no output on the initial IDR. Our protocol sends one
  // complete low-latency access unit at a time; flush exactly one queued frame.
  // Never expose plane pointers unless the decoder explicitly reports output.
  if(info.iBufferStatus==0){
      int remaining=0;
      if(p->GetOption(DECODER_OPTION_NUM_OF_FRAMES_REMAINING_IN_BUFFER,&remaining)!=0||remaining!=1)return false;
      SBufferInfo flushed{};uint8_t* outputPlanes[3]{};
      if(p->FlushFrame(outputPlanes,&flushed)!=dsErrorFree||flushed.iBufferStatus!=1)return false;
      info=flushed;for(int i=0;i<3;++i)planes[i]=outputPlanes[i];
  }
  if(info.iBufferStatus!=1)return false;
  const auto& g=info.UsrData.sSystemBuffer;const int x=g.iWidth,y=g.iHeight,ys=g.iStride[0],cs=g.iStride[1];if(!validSize(x,y) || ys<x || cs<x/2 || ys>65536 || cs>65536 || !planes[0] || !planes[1] || !planes[2])return false;
  out.resize(size_t(x)*y*4);for(int j=0;j<y;++j)for(int i=0;i<x;++i){const int L=std::max(0,int(planes[0][size_t(j)*ys+i])-16),U=int(planes[1][size_t(j/2)*cs+i/2])-128,V=int(planes[2][size_t(j/2)*cs+i/2])-128;auto* b=out.data()+(size_t(j)*x+i)*4;b[0]=clampByte((298*L+516*U+128)>>8);b[1]=clampByte((298*L-100*U-208*V+128)>>8);b[2]=clampByte((298*L+409*V+128)>>8);b[3]=255;}
  w=x;h=y;return true;
 }
};
#else
inline constexpr bool available=false;
class Encoder {public: void reset(){} void forceKeyframe(){} bool encode(const uint8_t*,int,int,int,int,std::vector<uint8_t>& out,int=100,std::int64_t=-1){out.clear();return false;}};
class Decoder {public: void reset(){} bool decode(const uint8_t*,size_t,std::vector<uint8_t>& out,int& w,int& h){out.clear();w=h=0;return false;}};
#endif
}
