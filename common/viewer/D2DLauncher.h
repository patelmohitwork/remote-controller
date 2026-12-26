#pragma once
#include <windows.h>
#include <algorithm>
#include <functional>
#include <string>
#include <vector>
#include "D2DTheme.h"

namespace rc::d2d {

struct SavedComputer {
    std::wstring name;
    std::wstring address;
    int port = 5000;
};

struct LauncherCallbacks {
    std::function<void(const std::wstring& addr, const std::wstring& port, const std::wstring& pass, int modeIdx)> onConnect;
    std::function<void()> onPaste;
    std::function<void(const std::wstring&,const std::wstring&)> onSaveComputer;
    std::function<void(int)> onRemoveComputer;

};

struct LauncherUi {
    static constexpr int kDesignW = 576;
    static constexpr int kDesignH = 572;

    static constexpr int kBtnConnect = 1;
    static constexpr int kBtnPaste = 2;
    static constexpr int kComboMode = 3;
    static constexpr int kBtnSave = 5,kBtnRemove = 6;

    Surface surf;
    HWND hwnd = nullptr;
    HWND editAddr = nullptr;
    HWND editPort = nullptr;
    HWND editPass = nullptr;
    HFONT fontBody = nullptr;
    HFONT fontMono = nullptr;
    bool savedLoading=false;
    bool initialPaint=false;
    int fontScale100 = 0;

    std::vector<std::wstring> videoModes = { L"Smooth (H.264, up to 60 FPS)", L"Balanced (H.264, 30 FPS)", L"Low bandwidth (H.264, 15 FPS)", L"JPEG compatibility (30 FPS)" };
    std::vector<SavedComputer> saved;
    bool videoModeEnabled = true;
    int videoModeIdx = 0;
    std::wstring statusText = L"Connect only to a computer you own or have permission to use.";

    int hoverId = 0;
    int pressId = 0;
    int hoverSaved = -1;
    int selectedSaved=-1,savedScroll=0;
    bool hoverAddr = false, hoverPort = false, hoverPass = false, trackingLeave = false;

    D2D1_RECT_F addrBox{}, portBox{}, passBox{}, modeBox{}, btnConnect{}, btnPaste{}, savedBox{},btnSave{},btnRemove{};
    LauncherCallbacks cb;

    void ComputeRects(float w) {
        const float padX = 24.0f;
        const float cw = w - padX * 2.0f;
        const float col12 = (cw - 11.0f * 12.0f) / 12.0f;
        float y = 24.0f + 32.0f + 4.0f + 20.0f + 24.0f;
        const float addrW = col12 * 9.0f + 8.0f * 12.0f;
        addrBox = RectF(padX, y + 22.0f, addrW, 36.0f);
        portBox = RectF(padX + addrW + 12.0f, y + 22.0f, cw - addrW - 12.0f, 36.0f);
        y += 58.0f + 12.0f;
        const float half = (cw - 12.0f) * 0.5f;
        passBox = RectF(padX, y + 22.0f, half, 38.0f);
        modeBox = RectF(padX + half + 12.0f, y + 22.0f, cw - half - 12.0f, 38.0f);
        y += 60.0f + 24.0f;
        const float col8 = (cw - 11.0f * 8.0f) / 12.0f;
        const float connW = col8 * 8.0f + 7.0f * 8.0f;
        btnConnect = RectF(padX, y, connW, 46.0f);
        btnPaste = RectF(padX + connW + 8.0f, y, cw - connW - 8.0f, 46.0f);
        y+=46.0f+8.0f+56.0f+10.0f;
        y+=8.0f;
        // Divider + label + saved box
        savedBox = RectF(padX, y + 35.0f, cw, 98.0f);
        btnSave=RectF(padX,savedBox.bottom+8,(cw-8)*0.5f,32);
        btnRemove=RectF(padX+(cw-8)*0.5f+8,savedBox.bottom+8,(cw-8)*0.5f,32);
    }

    void LayoutEdits() {
        if (!hwnd) return;
        const float s = WindowScale(hwnd);
        RECT cr{}; GetClientRect(hwnd, &cr);
        ComputeRects((cr.right - cr.left) / s);
        // WM_SIZE and status changes can fire repeatedly. Reuse font handles
        // at the same actual DPI; only update them on a DPI change.
        const int scale100=static_cast<int>(s*100.0f+0.5f);
        if(!fontBody||!fontMono||fontScale100!=scale100){
            HFONT nextBody=Context::Get().MakeGdiFont(static_cast<int>(14.0f*s),false);
            HFONT nextMono=Context::Get().MakeGdiFont(static_cast<int>(13.0f*s),true);
            if(nextBody&&nextMono){
                auto oldBody=fontBody,oldMono=fontMono;
                fontBody=nextBody;fontMono=nextMono;fontScale100=scale100;
                for(HWND e:{editAddr,editPort,editPass})if(e)
                    SendMessageW(e,WM_SETFONT,reinterpret_cast<WPARAM>(e==editPass?fontBody:fontMono),FALSE);
                if(oldBody)DeleteObject(oldBody);
                if(oldMono)DeleteObject(oldMono);
            }else{if(nextBody)DeleteObject(nextBody);if(nextMono)DeleteObject(nextMono);}
        }
        auto place = [&](HWND e, const D2D1_RECT_F& r, HFONT f, float dy) {
            if (!e) return;
            SendMessageW(e, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
            MoveWindow(e, static_cast<int>((r.left + 13.0f) * s), static_cast<int>((r.top + dy) * s),
                       static_cast<int>((r.right - r.left - 26.0f) * s), static_cast<int>(19.0f * s), TRUE);
        };
        place(editAddr, addrBox, fontMono, 9.0f);
        place(editPort, portBox, fontMono, 9.0f);
        place(editPass, passBox, fontBody, 10.0f);
    }

    void Paint() {
        if (!surf.Ensure(hwnd,true)) return;
        surf.SyncDpi();
        const float s = WindowScale(hwnd);
        RECT cr{}; GetClientRect(hwnd, &cr);
        const float w = (cr.right - cr.left) / s;
        ComputeRects(w);
        auto& ctx = Context::Get();
        const float padX = 24.0f;
        const float cw = w - padX * 2.0f;

        surf.rt->BeginDraw();
        surf.rt->Clear(col::surface);

        surf.Text(L"Remote Expert", RectF(padX, 24.0f, cw, 32.0f), ctx.title.Get(), col::ink);
        surf.Text(L"Connect securely to a computer you own or have permission to use.",
                  RectF(padX, 60.0f, cw, 20.0f), ctx.body.Get(), col::muted);

        surf.Text(L"Computer address (IP or hostname)", RectF(addrBox.left, addrBox.top - 22.0f, addrBox.right - addrBox.left, 18.0f), ctx.label.Get(), col::ink);
        surf.InputFrame(addrBox, hoverAddr, GetFocus() == editAddr, true);

        surf.Text(L"Port", RectF(portBox.left, portBox.top - 22.0f, portBox.right - portBox.left, 18.0f), ctx.label.Get(), col::ink);
        surf.InputFrame(portBox, hoverPort, GetFocus() == editPort, true);

        surf.Text(L"Password (if configured on host)", RectF(passBox.left, passBox.top - 22.0f, passBox.right - passBox.left, 18.0f), ctx.label.Get(), col::ink);
        surf.InputFrame(passBox, hoverPass, GetFocus() == editPass, true);

        surf.Text(L"Stream profile", RectF(modeBox.left, modeBox.top - 22.0f, modeBox.right - modeBox.left, 18.0f), ctx.label.Get(), col::ink);
        const std::wstring mText = (videoModeIdx >= 0 && videoModeIdx < static_cast<int>(videoModes.size())) ? videoModes[videoModeIdx] : L"JPEG compatibility";
        surf.ComboBox(modeBox, mText, hoverId == kComboMode, false, videoModeEnabled, false);

        surf.Button(btnConnect, L"Connect with Remote Expert", rc::iconfonts::glyph::login, 15.0f, ctx.buttonLg.Get(),
                    true, false, hoverId == kBtnConnect, pressId == kBtnConnect, true, false);
        surf.Button(btnPaste, L"Paste address", rc::iconfonts::glyph::contentPaste, 14.0f, ctx.buttonLg.Get(),
                    false, false, hoverId == kBtnPaste, pressId == kBtnPaste, true, false);

        surf.Text(statusText, RectF(padX, btnConnect.bottom + 7.0f, cw, 56.0f), ctx.smallText.Get(), col::muted,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        const float divY = savedBox.top - 35.0f;
        surf.Fill(RectF(padX, divY, cw, 1.0f), col::divider);
        surf.Text(L"Saved computers", RectF(padX, divY + 9.0f, cw, 18.0f), ctx.label.Get(), col::ink);

        surf.FillRoundBorder(savedBox, 8.0f, col::surface, col::border, 1.0f);
        if (saved.empty()) {
            surf.Icon(rc::iconfonts::glyph::devices,
                      RectF(savedBox.left, savedBox.top + 25.0f, cw, 22.0f), 18.0f, col::muted);
            surf.Text(savedLoading?L"Loading saved computers...":L"No saved computers yet.",
                      RectF(savedBox.left, savedBox.top + 51.0f, cw, 20.0f), ctx.body.Get(), col::muted,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            D2D1_RECT_F inner = D2D1::RectF(savedBox.left + 1.0f, savedBox.top + 1.0f, savedBox.right - 1.0f, savedBox.bottom - 1.0f);
            surf.rt->PushAxisAlignedClip(inner, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            const float rowH = 32.0f;
            savedScroll=std::clamp(savedScroll,0,std::max(0,int(saved.size())-3));
            for (int i = savedScroll; i < static_cast<int>(saved.size()) && i < savedScroll+3; ++i) {
                D2D1_RECT_F rr = RectF(inner.left, inner.top + (i-savedScroll) * rowH, inner.right - inner.left, rowH);
                if(i==selectedSaved)surf.Fill(rr,col::accentSoft);else if (i == hoverSaved) surf.Fill(rr, col::surfaceLow);
                if (i > savedScroll) surf.Fill(RectF(rr.left, rr.top, rr.right - rr.left, 1.0f), col::divider);
                surf.Icon(rc::iconfonts::glyph::desktopWindows, RectF(rr.left + 12.0f, rr.top, 14.0f, rowH), 14.0f, col::accent);
                surf.Text(saved[i].name, D2D1::RectF(rr.left + 34.0f, rr.top, rr.right - 150.0f, rr.bottom),
                          ctx.body.Get(), col::ink, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
                surf.Text(saved[i].address + L":" + std::to_wstring(saved[i].port),
                          D2D1::RectF(rr.right - 148.0f, rr.top, rr.right - 12.0f, rr.bottom),
                          ctx.mono.Get(), col::muted, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            surf.rt->PopAxisAlignedClip();
        }

        surf.Button(btnSave,L"Save current PC",L"",0,ctx.buttonSm.Get(),false,false,hoverId==kBtnSave,pressId==kBtnSave,!savedLoading,false);
        surf.Button(btnRemove,L"Remove selected PC",L"",0,ctx.buttonSm.Get(),false,false,hoverId==kBtnRemove,pressId==kBtnRemove,selectedSaved>=0&&!savedLoading,false);
        const HRESULT paintResult=surf.rt->EndDraw();
        if(paintResult==D2DERR_RECREATE_TARGET)surf.Reset();
        if(SUCCEEDED(paintResult)&&!initialPaint){initialPaint=true;rc::startup::trace.mark("Launcher first full paint");rc::startup::trace.flush();}
    }

    int HitButton(float x, float y) const {
        if (!savedLoading&&Hit(btnSave,x,y))return kBtnSave;
        if (!savedLoading&&selectedSaved>=0&&Hit(btnRemove,x,y))return kBtnRemove;
        if (Hit(btnConnect, x, y)) return kBtnConnect;
        if (Hit(btnPaste, x, y)) return kBtnPaste;
        if (videoModeEnabled && Hit(modeBox, x, y)) return kComboMode;
        return 0;
    }

    int HitSaved(float x, float y) const {
        if (saved.empty() || !Hit(savedBox, x, y)) return -1;
        const int idx = savedScroll+static_cast<int>((y - savedBox.top - 1.0f) / 32.0f);
        return (idx >= 0 && idx < static_cast<int>(saved.size()) && idx < savedScroll+3) ? idx : -1;
    }

    void FireButton(int id) {
        if(id==kBtnSave&&cb.onSaveComputer&&!savedLoading){
            wchar_t a[260]{},p[32]{};if(editAddr)GetWindowTextW(editAddr,a,260);if(editPort)GetWindowTextW(editPort,p,32);
            cb.onSaveComputer(a,p);
        } else if(id==kBtnRemove&&cb.onRemoveComputer&&!savedLoading){
            cb.onRemoveComputer(selectedSaved);
        } else if (id == kBtnConnect && cb.onConnect) {
            wchar_t a[260]{}, p[32]{}, pw[128]{};
            if (editAddr) GetWindowTextW(editAddr, a, 260);
            if (editPort) GetWindowTextW(editPort, p, 32);
            if (editPass) GetWindowTextW(editPass, pw, 128);
            cb.onConnect(a, p, pw, videoModeIdx);
            SecureZeroMemory(pw, sizeof(pw));
        } else if (id == kBtnPaste && cb.onPaste) {
            cb.onPaste();
        } else if (id == kComboMode) {
            ShowComboPopup(hwnd, modeBox, videoModes, videoModeIdx, [this](int picked) {
                videoModeIdx = picked;
                InvalidateRect(hwnd, nullptr, FALSE);
            });
        }
    }

    void Cleanup() {
        surf.Reset();
        if (fontBody) { DeleteObject(fontBody); fontBody = nullptr; }
        if (fontMono) { DeleteObject(fontMono); fontMono = nullptr; }
    }
};

} // namespace rc::d2d
