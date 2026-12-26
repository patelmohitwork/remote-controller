#pragma once
#include <windows.h>
#include <array>
#include <cstdio>

// Bounded, local startup measurement: labels + elapsed/delta ms only.
// No addresses, credentials, filenames, clipboard data or session content.
namespace rc::startup {
struct Event { const char* name=nullptr; ULONGLONG tick=0; };
struct Trace {
    ULONGLONG begin=0;
    std::array<Event,40> events{};
    unsigned n=0, written=0;
    const char* role="";
    void start(const char* r){role=r;begin=GetTickCount64();n=written=0;mark("WinMain");}
    void mark(const char* label){if(begin && n<events.size())events[n++]={label,GetTickCount64()};}
    void flush(){
        if(!n||written==n)return;
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        const bool rotate=GetFileAttributesExW(L"remote_expert_startup.log",GetFileExInfoStandard,&attr)
            && (attr.nFileSizeHigh || attr.nFileSizeLow>65536);
        FILE* f=std::fopen("remote_expert_startup.log",rotate?"w":"a");
        if(!f)return;
        if(written==0||rotate)std::fprintf(f,"\n%s startup, process %lu\n",role,(unsigned long)GetCurrentProcessId());
        for(;written<n;++written){
            const auto &e=events[written];
            const auto prev=written?events[written-1].tick:begin;
            std::fprintf(f,"%s: %llu ms (+%llu ms)\n",e.name,
                (unsigned long long)(e.tick-begin),(unsigned long long)(e.tick-prev));
        }
        std::fclose(f);
    }
};
inline Trace trace;
}
