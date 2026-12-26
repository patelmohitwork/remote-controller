#pragma once
#include "ServiceConfig.h"
#include <fstream>
#include <mutex>
#include <string>

namespace rc::svc {

inline void serviceLog(const std::string& message) {
#ifdef _WIN32
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    std::wstring dir;
    if (!ensureStrictServiceDir(dir)) return;
    const std::wstring path = dir + L"\\service.log";
    std::ifstream existing(path, std::ios::binary | std::ios::ate);
    if (existing && existing.tellg() >= 1024 * 1024) return;
    existing.close();
    std::ofstream out(path, std::ios::app);
    if (!out) return;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    out << t.wYear << '-' << t.wMonth << '-' << t.wDay << ' '
        << t.wHour << ':' << t.wMinute << ':' << t.wSecond
        << " PID " << GetCurrentProcessId() << ": " << message << '\n';
#else
    (void)message;
#endif
}

} // namespace rc::svc
