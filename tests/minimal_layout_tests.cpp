#ifdef NDEBUG
#undef NDEBUG
#endif
#include "MinimalLayout.h"
#include <cassert>
int main() {
    using namespace rc::ui;
    for(int width=0;width<=2560;++width) {
        assert(videoWidth(width,false)==width);
        assert(chatWidth(width,false)==0);
        assert(videoWidth(width,true)>=0);
        if(width>=640){
            assert(chatWidth(width,true)>=230 && chatWidth(width,true)<=330);
            assert(videoWidth(width,true)+chatWidth(width,true)==width);
            assert(videoWidth(width,true)>=410);
        }
    }
}
