#include "CapturePending.h"
#include <iostream>
int main(){
    rc::video::CapturePending p;
    if(p.shouldEncode(true)||p.shouldEncode(false))return 1;
    p.updated();if(p.shouldEncode(false)||!p.shouldEncode(true))return 2;
    // A skipped codec output is NOT a delivered frame. Idle retries the pending image.
    for(int i=0;i<10;++i)if(!p.shouldEncode(true))return 3;
    p.updated();if(!p.shouldEncode(true))return 4;
    p.delivered();if(p.shouldEncode(true))return 5;
    p.updated();p.reset();if(p.shouldEncode(true))return 6;
    std::cout<<"DXGI pending frame delivery and skip checks passed\n";
}
