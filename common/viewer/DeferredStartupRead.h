#pragma once
#include <atomic>
#include <memory>
#include <thread>
#include <utility>

namespace rc::startup {
// Worker owns only a result object, never an HWND or mutable GUI/session state.
// Publish once with release/acquire; closing or replacing a window simply drops
// its shared pointer, so a late result cannot act on a different window.
template<class T> struct DeferredRead {
    std::atomic<bool> done{false};
    T value{};
    bool failed=false;
};
template<class T,class F> std::shared_ptr<DeferredRead<T>> readAsync(F read){
    auto result=std::make_shared<DeferredRead<T>>();
    try {
        std::thread([result,read=std::move(read)]() mutable {
            try{result->value=read();}catch(...){result->failed=true;}
            result->done.store(true,std::memory_order_release);
        }).detach();
    }catch(...){result->failed=true;result->done.store(true,std::memory_order_release);}
    return result;
}
}
