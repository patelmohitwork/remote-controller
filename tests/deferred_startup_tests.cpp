#ifdef NDEBUG
#undef NDEBUG
#endif
#include "DeferredStartupRead.h"
#include <cassert>
#include <chrono>
#include <stdexcept>
#include <vector>
int main(){
 using namespace rc::startup;
 auto r=readAsync<std::vector<int>>([]{return std::vector<int>{1,2,3};});
 for(int i=0;i<200&&!r->done.load(std::memory_order_acquire);++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
 assert(r->done.load(std::memory_order_acquire)&&!r->failed&&r->value.size()==3);
 auto fail=readAsync<int>([]{throw std::runtime_error("fixture");return 1;});
 for(int i=0;i<200&&!fail->done.load(std::memory_order_acquire);++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
 assert(fail->done.load(std::memory_order_acquire)&&fail->failed);
 auto abandoned=readAsync<int>([]{std::this_thread::sleep_for(std::chrono::milliseconds(20));return 7;});abandoned.reset();
 auto next=readAsync<int>([]{return 8;});
 for(int i=0;i<200&&!next->done.load(std::memory_order_acquire);++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
 assert(next->done.load(std::memory_order_acquire)&&next->value==8);
 std::this_thread::sleep_for(std::chrono::milliseconds(30));
}
