#include "FramePacing.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
using namespace std::chrono;
int main(){
    using rc::video::FramePacer;
    FramePacer p;
    FramePacer::Time start{}, now{};
    for(int i=0;i<60;i++) {
        now=start+milliseconds(4);
        start=p.next(start,now,60);
    }
    assert(duration_cast<nanoseconds>(start.time_since_epoch()).count()==999999960);
    now=start+milliseconds(100);
    const auto late=p.next(start,now,60);
    assert(late==now);
    assert(p.next(late,late+milliseconds(4),60)==late+FramePacer::period(60));
    auto lower=p.next(now,now+milliseconds(5),30);
    assert(lower==now+FramePacer::period(30));
}
