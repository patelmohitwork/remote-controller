#pragma once
namespace rc::viewer {
struct StreamProfile{
    int fps;
    int quality;
    bool h264;
};
inline StreamProfile streamProfile(int index,bool hasH264){
    if(!hasH264||index==3) return {30,65,false};
    switch(index){
    case 1:return {30,65,true};
    case 2:return {15,50,true};
    default:return {60,75,true};
    }
}
inline int profileIndex(int fps,bool h264,bool hasH264){
    if(!h264||!hasH264)return 3;
    return fps<=15?2:fps<=30?1:0;
}
}
