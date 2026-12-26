#pragma once
#include "H264.h"
#ifdef _WIN32
#include "MfHardwareEncoder.h"
#endif
#include <string>
#include <chrono>
namespace rc::video {
// Wire format remains ordinary H.264 Annex B. An unsupported or failing GPU
// encoder is permanently replaced with a fresh software IDR for this session.
class HostH264Encoder {
    Encoder software_;
#ifdef _WIN32
    MfHardwareEncoder hardware_;
#endif
    bool attempted_=false,hardwareActive_=false,preferHardware_=true,hardwareDelivered_=false;
    int w_=0,h_=0,fps_=0,percent_=0,hwFps_=0;
    std::string engine_="OpenH264",notice_;
public:
    explicit HostH264Encoder(bool preferHardware=true):preferHardware_(preferHardware){}
    const std::string& engine()const{return engine_;}
    const std::string& notice()const{return notice_;}
    int maxFps()const{return hardwareActive_?hwFps_:60;}
    void reset(){
#ifdef _WIN32
        hardware_.reset();
#endif
        software_.reset();attempted_=hardwareActive_=hardwareDelivered_=false;w_=h_=fps_=percent_=hwFps_=0;engine_="OpenH264";notice_.clear();
    }
    bool encode(const uint8_t* pixels,int w,int h,int stride,int fps,std::vector<uint8_t>&out,int percent=100,int64_t pts=-1){
        if(pts<0)pts=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#ifdef _WIN32
        if(!attempted_&&preferHardware_){
            attempted_=true;w_=w;h_=h;fps_=fps;percent_=percent;
            hwFps_=fps;hardwareActive_=hardware_.start(w,h,hwFps_,targetBitrate(w,h,hwFps_,percent));
            // A driver may expose only a 30 FPS H.264 mode at a specific size.
            if(!hardwareActive_&&fps>30){hardware_.reset();hwFps_=30;hardwareActive_=hardware_.start(w,h,hwFps_,targetBitrate(w,h,hwFps_,percent));}
            if(hardwareActive_){engine_=hardware_.engine();notice_="Hardware H.264 active: "+engine_;}
            else{notice_="Hardware H.264 unavailable: "+hardware_.failure()+"; OpenH264 fallback.";hardware_.reset();}
        }
        if(hardwareActive_){
            if(w==w_&&h==h_&&fps==fps_&&percent!=percent_&&hardware_.changeBitrate(targetBitrate(w,h,hwFps_,percent)))percent_=percent;
            if(w!=w_||h!=h_||fps!=fps_||percent!=percent_){
                // Restart only if the driver cannot apply the bitrate update or the format changed.
                hardware_.reset();hardwareDelivered_=false;w_=w;h_=h;fps_=fps;percent_=percent;hwFps_=std::min(hwFps_,fps);
                hardwareActive_=hardware_.start(w,h,hwFps_,targetBitrate(w,h,hwFps_,percent));
            }
            auto deliver=[&]{
                if(!hardware_.encode(pixels,stride,pts,out))return false;
                if(!hardwareDelivered_){
                    // Test the first hardware IDR against the exact decoder shipped
                    // on the viewer before publishing a new stream. This is a one-time
                    // validation cost, not per-frame CPU decoding.
                    Decoder validator;std::vector<uint8_t> decoded;int dw=0,dh=0;
                    if(!validator.decode(out.data(),out.size(),decoded,dw,dh)||dw!=w||dh!=h){
                        notice_="Hardware first IDR not decodable by OpenH264; trying another encoder or CPU fallback.";out.clear();return false;
                    }
                }
                hardwareDelivered_=true;if(engine_!=hardware_.engine()){engine_=hardware_.engine();notice_="Hardware H.264 active: "+engine_;}return true;
            };
            if(hardwareActive_&&deliver())return true;
            // If initialization succeeded but no picture was ever produced, try another
            // physical adapter or a system-memory input path before CPU fallback.
            if(!hardwareDelivered_&&hardwareActive_&&hardware_.selectedAdapter()>=0){
                const int i=hardware_.selectedAdapter();hardware_.reset();out.clear();
                hardwareActive_=hardware_.start(w,h,hwFps_,targetBitrate(w,h,hwFps_,percent),0,i,false);
                if(hardwareActive_&&deliver())return true;
                hardware_.reset();out.clear();hardwareActive_=hardware_.start(w,h,hwFps_,targetBitrate(w,h,hwFps_,percent),0,i+1,true);
                if(hardwareActive_&&deliver())return true;
            }
            notice_="Hardware H.264 failed: "+hardware_.failure()+"; OpenH264 fallback.";hardware_.reset();hardwareActive_=false;engine_="OpenH264";software_.reset();out.clear();
        }
#endif
        return software_.encode(pixels,w,h,stride,fps,out,percent,pts);
    }
};
}
