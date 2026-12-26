#include "UploadPause.h"
int main() {
    using rc::transfer::UploadPause;
    using M=UploadPause::Mode;
    UploadPause state;
    if(state.toggle(0)!=M::Inactive) return 1;
    state.begin();
    if(state.mode(100)!=M::Sending || state.toggle(100)!=M::Paused) return 2;
    if(state.mode(100+UploadPause::maxPauseMs-1)!=M::Paused) return 3;
    if(state.toggle(120)!=M::Sending || state.mode(1000000)!=M::Sending) return 4;
    if(state.toggle(1000000)!=M::Paused || state.mode(1000000+UploadPause::maxPauseMs)!=M::Expired) return 5;
    if(state.toggle(1000000+UploadPause::maxPauseMs)!=M::Expired) return 6;
    state.end();
    if(state.mode(0)!=M::Inactive || state.toggle(0)!=M::Inactive) return 7;
    state.begin();
    if(state.mode(99999999)!=M::Sending) return 8;
}
