#pragma once
#include <windows.h>
#include <psapi.h>
#include <string>
namespace rc::diagnostics {
inline std::string memoryStats(){
    using Query=BOOL(WINAPI*)(HANDLE,PPROCESS_MEMORY_COUNTERS,DWORD);
    const auto kernel=GetModuleHandleW(L"kernel32.dll");
    const auto query=kernel?reinterpret_cast<Query>(GetProcAddress(kernel,"K32GetProcessMemoryInfo")):nullptr;
    PROCESS_MEMORY_COUNTERS_EX counters{};counters.cb=sizeof(counters);
    if(!query||!query(GetCurrentProcess(),reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&counters),sizeof(counters)))return {};
    constexpr auto MiB=1024ull*1024ull;
    return " workingSetMiB="+std::to_string(counters.WorkingSetSize/MiB)+
           " privateCommitMiB="+std::to_string(counters.PrivateUsage/MiB);
}
}
