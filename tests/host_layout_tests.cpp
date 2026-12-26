#ifdef NDEBUG
#undef NDEBUG
#endif
#include "HostLayout.h"
#include <cassert>
int main(){
 using namespace rc::hostlayout;
 for(auto h:{720,768,900,1080,1440}){
  auto s=fit(1280,h,18,45);
  assert(s>0.7&&s<=1);
  assert(px(contentHeight,s)+45+16<=h+1);
  assert(px(contentWidth,s)+18+16<=1280);
  assert(px(743,s)+px(36,s)<px(contentHeight,s));
 }
}
