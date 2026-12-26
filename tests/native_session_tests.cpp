#include "SessionDisconnect.h"
#include "StreamProfiles.h"
#include <iostream>
int main(){
    using namespace rc::session;
    const uint8_t reason=protectedDesktopReason, other=0;
    if(!protectedDesktopDisconnect(&reason,1)||protectedDesktopDisconnect(&reason,0)||protectedDesktopDisconnect(nullptr,1)||protectedDesktopDisconnect(&other,1)||protectedDesktopDisconnect(&reason,2))return 1;
    if(disconnectNotice(&reason,1).find("UAC")==std::string::npos||
       disconnectNotice(&other,1).find("normally")==std::string::npos||
       connectFailure(10061).find("Start sharing")==std::string::npos||
       connectFailure(10060).find("did not respond")==std::string::npos||
       connectFailure(999).find("999")==std::string::npos)return 3;
    using namespace rc::viewer;
    if(streamProfile(0,true).fps!=60||streamProfile(1,true).fps!=30||streamProfile(2,true).fps!=15||
       streamProfile(3,true).h264||streamProfile(2,false).h264||profileIndex(15,true,true)!=2||profileIndex(60,false,true)!=3)return 2;
    std::cout<<"Native session notice and stream profile checks passed\n";
}
