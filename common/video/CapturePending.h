#pragma once
namespace rc::video {
// Desktop Duplication already tells us whether a new desktop image arrived.
// Keep only that image; retry a pending image after a codec rate-control skip.
// GDI still uses exact byte comparison because it has no presentation event.
class CapturePending {
    bool pending_=false;
public:
    void reset(){pending_=false;}
    void updated(){pending_=true;}
    bool shouldEncode(bool hasPixels)const{return pending_&&hasPixels;}
    void delivered(){pending_=false;}
};
}
