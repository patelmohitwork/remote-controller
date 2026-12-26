#pragma once

#include "SessionGraphics.h"

namespace rcui {

struct DemoPlayback {
    std::uint64_t started = GetTickCount64();
    std::uint64_t pausedAt = 0;
    bool paused = false;

    std::uint64_t elapsed(std::uint64_t now) const {
        return (paused ? pausedAt : now) - started;
    }
};

inline LRESULT CALLBACK demoWindow(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        const auto* p = reinterpret_cast<CREATESTRUCTA*>(l);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p->lpCreateParams));
        return TRUE;
    }
    auto* state = reinterpret_cast<DemoPlayback*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, 1, 40, nullptr);
        return 0;
    case WM_TIMER:
        if (state && !state->paused) InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (w == VK_SPACE && state && !(l & (1LL<<30))) {
            const auto now=GetTickCount64();
            if (state->paused) state->started += now - state->pausedAt;
            else state->pausedAt = now;
            state->paused=!state->paused;
            InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC screen=BeginPaint(hwnd,&ps);
        RECT r{};
        GetClientRect(hwnd,&r);
        const long height=r.bottom-r.top, width=r.right-r.left;
        if (width>0 && height>0) {
            HDC buffer=CreateCompatibleDC(screen);
            HBITMAP bitmap=buffer ? CreateCompatibleBitmap(screen,width,height) : nullptr;
            auto old=bitmap ? SelectObject(buffer,bitmap) : nullptr;
            HDC dc=old ? buffer : screen;
            const long footer=std::min(34L,height);
            demo(dc,{0,0,width,height-footer},state ? state->elapsed(GetTickCount64()) : 0);
            status(dc,{0,height-footer,width,height},
                state && state->paused ? "PAUSED   /   Offline demo   /   Network off" :
                                          "PREVIEW   /   Offline demo   /   Network off",
                "Space: pause   Esc: close",!(state && state->paused));
            if (old) { BitBlt(screen,0,0,width,height,buffer,0,0,SRCCOPY); SelectObject(buffer,old); }
            if (bitmap) DeleteObject(bitmap);
            if (buffer) DeleteDC(buffer);
        }
        EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* minmax=reinterpret_cast<MINMAXINFO*>(l);
        minmax->ptMinTrackSize={410,310};
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd,1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd,msg,w,l);
}

inline bool runCockpitDemo() {
    const auto instance=GetModuleHandleA(nullptr);
    WNDCLASSA wc{};
    wc.lpfnWndProc=demoWindow;
    wc.hInstance=instance;
    wc.lpszClassName="RemoteExpertCockpitDemo";
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    if (!RegisterClassA(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    DemoPlayback state;
    const int width=std::min(1000,GetSystemMetrics(SM_CXSCREEN)-28);
    const int height=std::min(620,GetSystemMetrics(SM_CYSCREEN)-64);
    const auto hwnd=CreateWindowA(wc.lpszClassName,"Remote Expert | Offline cockpit demo",
        WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,width,height,nullptr,nullptr,instance,&state);
    if (!hwnd) return false;
    ShowWindow(hwnd,SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg{};
    BOOL result=0;
    while ((result=GetMessageA(&msg,nullptr,0,0))>0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    return result>=0;
}

} // namespace rcui
