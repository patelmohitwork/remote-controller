#pragma once
#include <windows.h>
#include <algorithm>
#include <cwctype>
#include <functional>
#include <string>
#include <vector>
#include "D2DTheme.h"

namespace rc::d2d {

struct AddressEntry {
    std::wstring name;
    std::wstring ip;
    const wchar_t* icon = rc::iconfonts::glyph::lan;
};

struct HostCallbacks {
    std::function<void(const std::wstring& port, const std::wstring& passOrIp, int qualityIdx, int monitorIdx)> onStartStop;
    std::function<void()> onDisconnect;
    std::function<void()> onRefresh;
    std::function<void(const std::wstring& ip)> onCopyIp;
    std::function<void()> onOpenFiles;
    std::function<void()> onOpenChat;
    std::function<void()> onCloseRequested;
    std::function<void(int command,int index)> onTrustChange;
    std::function<void()> onAdminMode,onTrustedGuide,onUnattended;
    std::function<void(bool unattended)> onTabChanged;
    std::function<void()> onSvcSaveStart, onSvcStart, onSvcStop, onSvcEnroll, onSvcRevoke, onSvcOpenLog, onSvcUninstall;
};

struct HostUi {
    static constexpr int kDesignW = 576;
    static constexpr int kDesignH = 704;
    static constexpr int kAdminH = 718;
    static constexpr int kBtnTrustSave=9,kBtnAdminMode=10,kBtnUnattended=11,kBtnTrustGuide=12,kBtnTrustEdit=100,kBtnTrustDelete=200;
    static constexpr int kTabLive = 20, kTabUnattended = 21;
    static constexpr int kSvcComboScale = 22, kSvcComboFps = 23;
    static constexpr int kSvcChkRequireEnroll = 24, kSvcChkFirewall = 25;
    static constexpr int kSvcBtnSaveStart = 26, kSvcBtnStart = 27, kSvcBtnStop = 28;
    static constexpr int kSvcBtnEnroll = 29, kSvcBtnRevoke = 30, kSvcBtnOpenLog = 31, kSvcBtnUninstall = 32;
    static constexpr UINT_PTR kCopiedTimer = 901;

    static constexpr int kBtnStart = 1;
    static constexpr int kBtnChat = 2;
    static constexpr int kBtnDisc = 3;
    static constexpr int kBtnCopy = 4;
    static constexpr int kBtnRefresh = 5;
    static constexpr int kBtnFiles = 6;
    static constexpr int kComboQuality = 7;
    static constexpr int kComboMonitor = 8;

    Surface surf;
    HWND hwnd = nullptr;
    HWND editPort = nullptr;
    HWND editPass = nullptr;
    HWND editTrust = nullptr;
    HWND editSvcPort = nullptr;
    HWND editSvcPass = nullptr;
    HWND editSvcAllowIps = nullptr;
    HFONT fontBody = nullptr;
    HFONT fontMono = nullptr;
    int fontScale100 = 0;

    bool isAdmin = false;
    bool unattendedTab = false;
    bool unattendedInstalled = false;
    bool unattendedRunning = false;
    bool unattendedConfigured = false;
    bool unattendedRequireTrusted = false;
    int unattendedPort = 0;
    int unattendedEnrolledCount = 0;
    bool svcHasConfig = false;
    bool svcRequireEnroll = false;
    bool svcFirewall = true;
    bool svcEnrolling = false;
    int svcQualityIdx = 1;
    int svcFpsIdx = 1;
    std::vector<std::wstring> svcFpsOptions = { L"15 FPS", L"30 FPS", L"60 FPS" };
    std::wstring svcBannerText = L"Tip: Leave unattended mode ON to reach this PC across UAC, lock & reboot.";
    bool svcBannerHighlight = false;
    bool addressesLoading=false;
    bool initialPaint=false;
    bool isSharing = false;
    bool isStopping = false;
    bool isConnected = false;
    bool copied = false;
    bool comboOpen = false;
    std::wstring statusText = L"Ready to share. Choose a display and start.";
    std::wstring badgeText = L"Ready";
    std::vector<AddressEntry> addresses;
    std::vector<std::wstring> monitors;
    std::vector<std::wstring> qualities = { L"Low (25%)", L"Medium (50%)", L"High (75%)", L"Native (100%)" };
    int selectedAddr = 0;
    int hoverAddr = -1;
    int addrScroll = 0;
    std::vector<std::wstring> trustedIps;
    int trustScroll=0,editingTrust=-1;
    int AddressRows() const {return 2;}
    float AddrRowH() const { return (addrBox.bottom - addrBox.top - 2.0f) / static_cast<float>(AddressRows()); }
    float TrustRowH() const { return (trustBox.bottom - trustBox.top - 2.0f) / 2.0f; }
    int qualityIdx = 1;
    int monitorIdx = 0;

    int hoverId = 0;
    int pressId = 0;
    bool hoverPort = false;
    bool hoverPass = false;
    bool hoverTrust = false;
    bool hoverSvcPort = false;
    bool hoverSvcPass = false;
    bool hoverSvcIps = false;
    bool trackingLeave = false;

    D2D1_RECT_F portBox{}, passBox{}, qualityBox{}, monitorBox{}, addrBox{};
    D2D1_RECT_F trustBox{},trustInput{},trustSave{},btnAdminMode{},btnUnattended{},btnTrustGuide{};
    D2D1_RECT_F btnStart{}, btnChat{}, btnDisc{}, btnCopy{}, btnRefresh{}, btnFiles{};
    D2D1_RECT_F tabBar{}, tabLive{}, tabUnattended{};
    D2D1_RECT_F svcPortBox{}, svcQualityBox{}, svcFpsBox{}, svcPassBox{}, svcAllowIpsBox{};
    D2D1_RECT_F svcChkEnroll{}, svcChkFirewall{};
    D2D1_RECT_F svcBtnSaveStart{}, svcBtnStart{}, svcBtnStop{};
    D2D1_RECT_F svcBtnEnroll{}, svcBtnRevoke{}, svcBtnOpenLog{}, svcBtnUninstall{}, svcBannerBox{};
    HostCallbacks cb;

    void ComputeRects(float w) {
        const float padX = 24.0f;
        const float cw = w - padX * 2.0f;
        const float colUnit = (cw - 11.0f * 12.0f) / 12.0f;
        if(isAdmin) {
            const float half = (cw - 8.0f) * 0.5f;
            tabBar = RectF(padX, 67.0f, cw, 34.0f);
            const float tabPad = 3.0f;
            const float tabW = (cw - tabPad * 2.0f - 4.0f) * 0.5f;
            tabLive = RectF(tabBar.left + tabPad, tabBar.top + tabPad, tabW, tabBar.bottom - tabBar.top - tabPad * 2.0f);
            tabUnattended = RectF(tabLive.right + 4.0f, tabBar.top + tabPad, tabW, tabBar.bottom - tabBar.top - tabPad * 2.0f);
            btnChat = RectF(0, 0, 0, 0);
            btnFiles = RectF(0, 0, 0, 0);
            btnAdminMode = RectF(0, 0, 0, 0);
            btnUnattended = RectF(0, 0, 0, 0);
            btnTrustGuide = RectF(0, 0, 0, 0);
            if (!unattendedTab) {
                const float portW = cw * 0.32f;
                portBox = RectF(padX, 131.0f, portW, 36.0f);
                qualityBox = RectF(padX + portW + 12.0f, 131.0f, cw - portW - 12.0f, 36.0f);
                passBox = RectF(padX, 197.0f, cw, 36.0f);
                btnStart = RectF(padX, 259.0f, half, 40.0f);
                btnDisc = RectF(padX + half + 8.0f, 259.0f, half, 40.0f);
                addrBox = RectF(padX, 338.0f, cw, 73.5f);
                btnCopy = RectF(padX, 419.0f, half, 34.0f);
                btnRefresh = RectF(padX + half + 8.0f, 419.0f, half, 34.0f);
                trustInput = RectF(padX, 493.0f, cw - 104.0f, 36.0f);
                trustSave = RectF(padX + cw - 96.0f, 493.0f, 96.0f, 36.0f);
                trustBox = RectF(padX, 537.0f, cw, 74.0f);
                monitorBox = RectF(padX, 666.0f, cw, 36.0f);
                svcPortBox = svcQualityBox = svcFpsBox = svcPassBox = svcAllowIpsBox = RectF(0, 0, 0, 0);
                svcChkEnroll = svcChkFirewall = svcBannerBox = RectF(0, 0, 0, 0);
                svcBtnSaveStart = svcBtnStart = svcBtnStop = RectF(0, 0, 0, 0);
                svcBtnEnroll = svcBtnRevoke = svcBtnOpenLog = svcBtnUninstall = RectF(0, 0, 0, 0);
            } else {
                portBox = passBox = qualityBox = monitorBox = trustBox = trustInput = trustSave = RectF(0, 0, 0, 0);
                btnStart = btnDisc = RectF(0, 0, 0, 0);
                const float pW = 136.0f, qW = 200.0f, fW = cw - pW - qW - 24.0f;
                svcPortBox = RectF(padX, 131.0f, pW, 36.0f);
                svcQualityBox = RectF(svcPortBox.right + 12.0f, 131.0f, qW, 36.0f);
                svcFpsBox = RectF(svcQualityBox.right + 12.0f, 131.0f, fW, 36.0f);
                svcPassBox = RectF(padX, 199.0f, cw, 36.0f);
                svcAllowIpsBox = RectF(padX, 286.0f, cw, 36.0f);
                svcChkEnroll = RectF(padX, 336.0f, cw, 24.0f);
                svcChkFirewall = RectF(padX, 364.0f, cw, 24.0f);
                const float saveW = 260.0f;
                const float ssW = (cw - saveW - 16.0f) * 0.5f;
                svcBtnSaveStart = RectF(padX, 400.0f, saveW, 40.0f);
                svcBtnStart = RectF(svcBtnSaveStart.right + 8.0f, 400.0f, ssW, 40.0f);
                svcBtnStop = RectF(svcBtnStart.right + 8.0f, 400.0f, cw - saveW - ssW - 16.0f, 40.0f);
                const float qtr = (cw - 24.0f) / 4.0f;
                svcBtnEnroll = RectF(padX, 448.0f, qtr, 34.0f);
                svcBtnRevoke = RectF(svcBtnEnroll.right + 8.0f, 448.0f, qtr, 34.0f);
                svcBtnOpenLog = RectF(svcBtnRevoke.right + 8.0f, 448.0f, qtr, 34.0f);
                svcBtnUninstall = RectF(svcBtnOpenLog.right + 8.0f, 448.0f, cw - qtr * 3.0f - 24.0f, 34.0f);
                addrBox = RectF(padX, 524.0f, cw, 73.5f);
                btnCopy = RectF(padX, 605.0f, half, 34.0f);
                btnRefresh = RectF(padX + half + 8.0f, 605.0f, half, 34.0f);
                svcBannerBox = RectF(padX, 656.0f, cw, 46.0f);
            }
            return;
        }
        tabBar = tabLive = tabUnattended = RectF(0, 0, 0, 0);
        svcPortBox = svcQualityBox = svcFpsBox = svcPassBox = svcAllowIpsBox = RectF(0, 0, 0, 0);
        svcChkEnroll = svcChkFirewall = svcBannerBox = RectF(0, 0, 0, 0);
        svcBtnSaveStart = svcBtnStart = svcBtnStop = RectF(0, 0, 0, 0);
        svcBtnEnroll = svcBtnRevoke = svcBtnOpenLog = svcBtnUninstall = RectF(0, 0, 0, 0);
        float y = 24.0f;
        // Heading + subtitle (56) + gap (24) -> y = 104
        y += 32.0f + 4.0f + 20.0f + 24.0f;
        // Port + Screen quality row (label 18 + gap 4 + input 38 = 60)
        const float portW = colUnit * 4.0f + 3.0f * 12.0f;
        portBox = RectF(padX, y + 22.0f, portW, 38.0f);
        qualityBox = RectF(padX + portW + 12.0f, y + 22.0f, cw - portW - 12.0f, 38.0f);
        y += 60.0f + 12.0f;
        // Password / Admin IPv4 row (label 18 + gap 4 + input 38 + gap 4 + hint 16 = 80)
        passBox = RectF(padX, y + 22.0f, cw, 38.0f);
        y += 80.0f + 24.0f;
        // Start sharing (44) + gap (8) + Chat/Disconnect (38)
        btnStart = RectF(padX, y, cw, 44.0f);
        y += 44.0f + 8.0f;
        const float half = (cw - 8.0f) * 0.5f;
        btnChat = RectF(padX, y, half, 38.0f);
        btnDisc = RectF(padX + half + 8.0f, y, half, 38.0f);
        y += 38.0f + 24.0f;
        // Addresses divider + header (1 + 8 + 18 + 8 = 35)
        y += 35.0f;
        addrBox = RectF(padX, y, cw, 75.5f);
        y += 75.5f + 8.0f;
        // 3 equal action buttons (36)
        const float third = (cw - 16.0f) / 3.0f;
        btnCopy = RectF(padX, y, third, 36.0f);
        btnRefresh = RectF(padX + third + 8.0f, y, third, 36.0f);
        btnFiles = RectF(padX + (third + 8.0f) * 2.0f, y, cw - (third + 8.0f) * 2.0f, 36.0f);
        y += 36.0f + 8.0f + 32.0f + 24.0f;
        btnAdminMode=RectF(padX,btnCopy.bottom+8,third,32);
        btnUnattended=RectF(padX+third+8.0f,btnCopy.bottom+8,third,32);
        btnTrustGuide=RectF(padX+(third+8.0f)*2.0f,btnCopy.bottom+8,cw-(third+8.0f)*2.0f,32);
        // Monitor divider + label + combo (1 + 8 + 18 + 4 + 38)
        monitorBox = RectF(padX, y + 31.0f, cw, 38.0f);
    }

    void LayoutEdits() {
        if (!hwnd) return;
        const float s = WindowScale(hwnd);
        RECT cr{}; GetClientRect(hwnd, &cr);
        const float w = (cr.right - cr.left) / s;
        ComputeRects(w);
        // WM_SIZE and status changes can fire repeatedly. Reuse font handles
        // at the same actual DPI; only update them on a DPI change.
        const int scale100=static_cast<int>(s*100.0f+0.5f);
        if(!fontBody||!fontMono||fontScale100!=scale100){
            HFONT nextBody=Context::Get().MakeGdiFont(static_cast<int>(14.0f*s),false);
            HFONT nextMono=Context::Get().MakeGdiFont(static_cast<int>(13.0f*s),true);
            if(nextBody&&nextMono){
                auto oldBody=fontBody,oldMono=fontMono;
                fontBody=nextBody;fontMono=nextMono;fontScale100=scale100;
                for(HWND e:{editPort,editPass,editTrust,editSvcPort,editSvcPass,editSvcAllowIps})if(e)
                    SendMessageW(e,WM_SETFONT,reinterpret_cast<WPARAM>((e==editPass||e==editSvcPass)?fontBody:fontMono),FALSE);
                if(oldBody)DeleteObject(oldBody);
                if(oldMono)DeleteObject(oldMono);
            }else{if(nextBody)DeleteObject(nextBody);if(nextMono)DeleteObject(nextMono);}
        }
        auto placeEdit = [s](HWND e, const D2D1_RECT_F& box, HFONT font, bool show, bool enabled) {
            if (!e) return;
            if (!show) {
                ShowWindow(e, SW_HIDE);
                return;
            }
            const float boxH = box.bottom - box.top;
            const float editH = 19.0f;
            const float topOff = std::max(4.0f, (boxH - editH) * 0.5f);
            SendMessageW(e, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            MoveWindow(e,
                       static_cast<int>((box.left + 13.0f) * s),
                       static_cast<int>((box.top + topOff) * s),
                       static_cast<int>(std::max(10.0f, box.right - box.left - 26.0f) * s),
                       static_cast<int>(editH * s), TRUE);
            EnableWindow(e, enabled);
            ShowWindow(e, SW_SHOW);
        };
        const bool showLive = !isAdmin || !unattendedTab;
        const bool showSvc = isAdmin && unattendedTab;
        placeEdit(editPort, portBox, fontMono, showLive, !isSharing);
        placeEdit(editPass, passBox, fontBody, showLive, !isSharing);
        placeEdit(editTrust, trustInput, fontMono, isAdmin && showLive, !isSharing);
        placeEdit(editSvcPort, svcPortBox, fontMono, showSvc, true);
        placeEdit(editSvcPass, svcPassBox, fontBody, showSvc, true);
        placeEdit(editSvcAllowIps, svcAllowIpsBox, fontMono, showSvc, true);
    }

    void PaintAddressesAndActions(float padX, float cw) {
        auto& ctx = Context::Get();
        const float div1Y = addrBox.top - 31.0f;
        surf.Fill(RectF(padX, div1Y, cw, 1.0f), col::divider);
        surf.Text(L"This PC's addresses", RectF(padX, div1Y + 8.0f, cw * 0.55f, 18.0f), ctx.label.Get(), col::ink);
        surf.Text(unattendedTab && isAdmin ? L"Select an IP to copy for viewer" : L"Scroll list; select an IP to copy",
                  RectF(padX + cw * 0.45f, div1Y + 8.0f, cw * 0.55f, 18.0f),
                  ctx.smallText.Get(), col::muted, DWRITE_TEXT_ALIGNMENT_TRAILING);

        surf.FillRoundBorder(addrBox, 8.0f, col::surface, col::border, 1.0f);
        D2D1_RECT_F innerAddr = D2D1::RectF(addrBox.left + 1.0f, addrBox.top + 1.0f, addrBox.right - 1.0f, addrBox.bottom - 1.0f);
        surf.rt->PushAxisAlignedClip(innerAddr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (addresses.empty()) {
            surf.Text(addressesLoading?L"Loading local addresses...":L"No active IPv4 addresses found. Connect and refresh.", innerAddr,
                      ctx.smallText.Get(), col::muted, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            const float rowH = AddrRowH();
            const int maxScroll = std::max(0, static_cast<int>(addresses.size()) - AddressRows());
            addrScroll = std::clamp(addrScroll, 0, maxScroll);
            for (int i = addrScroll; i < static_cast<int>(addresses.size()) && i < addrScroll + AddressRows(); ++i) {
                const auto& a = addresses[i];
                const float ry = innerAddr.top + static_cast<float>(i - addrScroll) * rowH;
                D2D1_RECT_F rr = RectF(innerAddr.left, ry, innerAddr.right - innerAddr.left, rowH);
                const bool sel = (i == selectedAddr);
                const bool hov = (i == hoverAddr);
                if (sel) {
                    const D2D1_COLOR_F selFill = hov ? col::accentSoftHov : col::accentSoft;
                    const bool roundTop = (i == addrScroll);
                    const bool roundBot = (i == addrScroll + AddressRows() - 1);
                    if (roundTop || roundBot) {
                        surf.FillRound(rr, 7.0f, selFill);
                        if (!roundTop) surf.Fill(RectF(rr.left, rr.top, rr.right - rr.left, 10.0f), selFill);
                        if (!roundBot) surf.Fill(RectF(rr.left, rr.bottom - 10.0f, rr.right - rr.left, 10.0f), selFill);
                    } else {
                        surf.Fill(rr, selFill);
                    }
                } else if (hov) {
                    surf.Fill(rr, col::surfaceLow);
                }
                if (i > addrScroll) surf.Fill(RectF(rr.left, ry, rr.right - rr.left, 1.0f), col::divider);
                surf.Icon(a.icon, D2D1::RectF(rr.left + 12.0f, rr.top, rr.left + 26.0f, rr.bottom),
                          14.0f, sel ? col::accent : col::muted);
                surf.Text(a.name, D2D1::RectF(rr.left + 34.0f, rr.top, rr.right - 134.0f, rr.bottom),
                          ctx.body.Get(), sel ? col::accentSoftInk : col::ink,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
                surf.Text(a.ip, D2D1::RectF(rr.right - 132.0f, rr.top, rr.right - 12.0f, rr.bottom),
                          ctx.mono.Get(), sel ? col::accentSoftInk : col::muted,
                          DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
        surf.rt->PopAxisAlignedClip();

        const bool copyEn = !addresses.empty() && selectedAddr >= 0 && selectedAddr < static_cast<int>(addresses.size());
        surf.Button(btnCopy, copied ? L"Copied" : L"Copy IP",
                    rc::iconfonts::glyph::contentCopy, 14.0f, ctx.buttonSm.Get(),
                    false, false, hoverId == kBtnCopy, pressId == kBtnCopy, copyEn, false);
        surf.Button(btnRefresh, L"Refresh",
                    rc::iconfonts::glyph::refresh, 14.0f, ctx.buttonSm.Get(),
                    false, false, hoverId == kBtnRefresh, pressId == kBtnRefresh, !addressesLoading, false);
    }

    void PaintAdminTabs() {
        auto& ctx = Context::Get();
        surf.FillRoundBorder(tabBar, 8.0f, col::surfaceLow, col::divider, 1.0f);
        auto drawTab = [&](const D2D1_RECT_F& r, int id, const std::wstring& label, const wchar_t* glyph, bool active, bool showDot, bool dotLive) {
            const bool hov = (hoverId == id);
            if (active) {
                surf.FillRoundBorder(r, 6.0f, col::surface, col::border, 1.0f);
            } else if (hov) {
                surf.FillRound(r, 6.0f, col::surfaceHigh);
            }
            const D2D1_COLOR_F ink = active ? col::accent : col::muted;
            const float iconPx = 14.0f;
            const float gap = 6.0f;
            const float textW = surf.MeasureText(label, ctx.buttonSm.Get());
            const float dotSpace = showDot ? 13.0f : 0.0f;
            const float totalW = iconPx + gap + textW + dotSpace;
            float x = (r.left + r.right - totalW) * 0.5f;
            surf.Icon(glyph, D2D1::RectF(x, r.top, x + iconPx, r.bottom), iconPx, ink);
            x += iconPx + gap;
            surf.Text(label, D2D1::RectF(x, r.top, x + textW + 4.0f, r.bottom), ctx.buttonSm.Get(),
                      active ? col::ink : col::muted, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (showDot) {
                surf.Circle(x + textW + 9.0f, (r.top + r.bottom) * 0.5f, 3.5f, dotLive ? col::live : col::borderStrong);
            }
        };
        drawTab(tabLive, kTabLive, L"Live sharing", rc::iconfonts::glyph::screenShare, !unattendedTab, isSharing, isConnected);
        drawTab(tabUnattended, kTabUnattended, L"Unattended service", rc::iconfonts::glyph::lock, unattendedTab, unattendedInstalled, unattendedRunning);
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

        // Heading + unclipped Status Badge
        const float headY = isAdmin ? 10.0f : 24.0f;
        surf.Text(isAdmin ? L"Remote Expert | Admin" : L"Remote Expert | Host",
                  RectF(padX, headY, cw - 130.0f, 30.0f), ctx.title.Get(), col::ink,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
        if (isAdmin && unattendedTab) {
            const std::wstring svcBadge = unattendedRunning ? L"Service ON" : unattendedInstalled ? L"Stopped" : L"Not installed";
            surf.StatusBadge(w - padX, headY + 15.0f, svcBadge, unattendedRunning);
            std::wstring sub;
            if (unattendedRunning) {
                sub = L"RUNNING on port " + std::to_wstring(unattendedPort) +
                      L"  \u00B7  " + (unattendedRequireTrusted ? L"Trusted viewer + password" : L"Password-only") +
                      L"  \u00B7  Enrolled: " + std::to_wstring(unattendedEnrolledCount) + L"/16";
            } else if (unattendedInstalled) {
                sub = L"INSTALLED (stopped)  \u00B7  Port: " + std::to_wstring(unattendedPort) +
                      L"  \u00B7  Enrolled: " + std::to_wstring(unattendedEnrolledCount) + L"/16";
            } else {
                sub = L"Not installed. Set a password and click Save & Start Service.";
            }
            surf.Text(sub, RectF(padX, headY + 32.0f, cw, 18.0f), ctx.body.Get(), col::muted,
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
            PaintAdminTabs();
        } else {
            surf.StatusBadge(w - padX, headY + (isAdmin ? 15.0f : 16.0f), badgeText, isConnected);
            surf.Text(statusText, RectF(padX, headY + (isAdmin ? 32.0f : 36.0f), cw, isAdmin ? 18.0f : 20.0f),
                      ctx.body.Get(), col::muted,
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
            if (isAdmin) PaintAdminTabs();
        }

        if (isAdmin && unattendedTab) {
            surf.Text(L"Port", RectF(svcPortBox.left, svcPortBox.top - 20.0f, svcPortBox.right - svcPortBox.left, 16.0f),
                      ctx.label.Get(), col::ink);
            surf.InputFrame(svcPortBox, hoverSvcPort, GetFocus() == editSvcPort, true);

            surf.Text(L"Screen quality", RectF(svcQualityBox.left, svcQualityBox.top - 20.0f, svcQualityBox.right - svcQualityBox.left, 16.0f),
                      ctx.label.Get(), col::ink);
            const std::wstring qText = (svcQualityIdx >= 0 && svcQualityIdx < static_cast<int>(qualities.size())) ? qualities[svcQualityIdx] : L"Medium (50%)";
            surf.ComboBox(svcQualityBox, qText, hoverId == kSvcComboScale, false, true, false);

            surf.Text(L"Max FPS", RectF(svcFpsBox.left, svcFpsBox.top - 20.0f, svcFpsBox.right - svcFpsBox.left, 16.0f),
                      ctx.label.Get(), col::ink);
            const std::wstring fText = (svcFpsIdx >= 0 && svcFpsIdx < static_cast<int>(svcFpsOptions.size())) ? svcFpsOptions[svcFpsIdx] : L"30 FPS";
            surf.ComboBox(svcFpsBox, fText, hoverId == kSvcComboFps, false, true, false);

            surf.Text(L"Unattended password (12\u201363 characters)", RectF(svcPassBox.left, svcPassBox.top - 20.0f, cw, 16.0f),
                      ctx.label.Get(), col::ink);
            surf.InputFrame(svcPassBox, hoverSvcPass, GetFocus() == editSvcPass, true);
            surf.Text(svcHasConfig
                          ? L"Leave blank to keep the saved password."
                          : L"Required on first setup: 12\u201363 characters.",
                      RectF(svcPassBox.left, svcPassBox.bottom + 3.0f, cw, 16.0f), ctx.smallText.Get(), col::muted);

            surf.Text(L"Allowed viewer IPs (optional LAN / Tailscale IPv4, comma-separated)",
                      RectF(svcAllowIpsBox.left, svcAllowIpsBox.top - 20.0f, cw, 16.0f), ctx.label.Get(), col::ink);
            surf.InputFrame(svcAllowIpsBox, hoverSvcIps, GetFocus() == editSvcAllowIps, true);

            surf.CheckBox(svcChkEnroll,
                          L"Require enrolled viewer device (uncheck for password-only)",
                          svcRequireEnroll, hoverId == kSvcChkRequireEnroll, true);
            surf.CheckBox(svcChkFirewall,
                          L"Allow inbound TCP port in Windows Firewall (LAN / Tailscale only)",
                          svcFirewall, hoverId == kSvcChkFirewall, true);

            surf.Button(svcBtnSaveStart, L"Save & Start Service",
                        rc::iconfonts::glyph::lock, 14.0f, ctx.buttonLg.Get(),
                        true, false, hoverId == kSvcBtnSaveStart, pressId == kSvcBtnSaveStart, true, false);
            surf.Button(svcBtnStart, L"Start",
                        L"", 0, ctx.buttonLg.Get(),
                        false, false, hoverId == kSvcBtnStart, pressId == kSvcBtnStart, unattendedInstalled && !unattendedRunning, false);
            surf.Button(svcBtnStop, L"Stop",
                        L"", 0, ctx.buttonLg.Get(),
                        false, unattendedRunning, hoverId == kSvcBtnStop, pressId == kSvcBtnStop, unattendedRunning, false);

            surf.Button(svcBtnEnroll, L"Enroll Viewer",
                        L"", 0, ctx.buttonSm.Get(),
                        false, false, hoverId == kSvcBtnEnroll, pressId == kSvcBtnEnroll, unattendedRunning && !svcEnrolling, false);
            surf.Button(svcBtnRevoke, L"Revoke Viewers",
                        L"", 0, ctx.buttonSm.Get(),
                        false, false, hoverId == kSvcBtnRevoke, pressId == kSvcBtnRevoke, unattendedConfigured && unattendedEnrolledCount > 0, false);
            surf.Button(svcBtnOpenLog, L"Open Log",
                        L"", 0, ctx.buttonSm.Get(),
                        false, false, hoverId == kSvcBtnOpenLog, pressId == kSvcBtnOpenLog, true, false);
            surf.Button(svcBtnUninstall, L"Uninstall",
                        L"", 0, ctx.buttonSm.Get(),
                        false, false, hoverId == kSvcBtnUninstall, pressId == kSvcBtnUninstall, unattendedInstalled, false);

            PaintAddressesAndActions(padX, cw);

            surf.Fill(RectF(padX, svcBannerBox.top - 9.0f, cw, 1.0f), col::divider);
            surf.FillRoundBorder(svcBannerBox, 8.0f,
                                 svcBannerHighlight ? col::accentSoft : col::surfaceLow,
                                 svcBannerHighlight ? col::accentSoftHov : col::divider, 1.0f);
            surf.Icon(unattendedRunning ? rc::iconfonts::glyph::checkCircle : rc::iconfonts::glyph::lock,
                      D2D1::RectF(svcBannerBox.left + 10.0f, svcBannerBox.top, svcBannerBox.left + 26.0f, svcBannerBox.bottom),
                      14.0f, svcBannerHighlight ? col::accent : (unattendedRunning ? col::liveInk : col::muted));
            surf.Text(svcBannerText,
                      D2D1::RectF(svcBannerBox.left + 32.0f, svcBannerBox.top + 4.0f, svcBannerBox.right - 12.0f, svcBannerBox.bottom - 4.0f),
                      ctx.smallText.Get(), svcBannerHighlight ? col::ink : col::muted,
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, true);

            const HRESULT paintResult = surf.rt->EndDraw();
            if (paintResult == D2DERR_RECREATE_TARGET) surf.Reset();
            if (SUCCEEDED(paintResult) && !initialPaint) { initialPaint = true; rc::startup::trace.mark("Host first full paint"); rc::startup::trace.flush(); }
            return;
        }

        // Port & Screen quality
        surf.Text(L"Port", RectF(portBox.left, portBox.top - 20.0f, portBox.right - portBox.left, 16.0f),
                  ctx.label.Get(), col::ink);
        surf.InputFrame(portBox, hoverPort, GetFocus() == editPort, !isSharing);

        surf.Text(L"Screen quality", RectF(qualityBox.left, qualityBox.top - 20.0f, qualityBox.right - qualityBox.left, 16.0f),
                  ctx.label.Get(), col::ink);
        const std::wstring qText = (qualityIdx >= 0 && qualityIdx < static_cast<int>(qualities.size())) ? qualities[qualityIdx] : L"Medium (50%)";
        surf.ComboBox(qualityBox, qText, hoverId == kComboQuality, false, !isSharing, false);

        // Password / Admin IPv4
        surf.Text(isAdmin ? L"Session password (required)" : L"Password (optional)",
                  RectF(passBox.left, passBox.top - 20.0f, cw, 16.0f), ctx.label.Get(), col::ink);
        surf.InputFrame(passBox, hoverPass, GetFocus() == editPass, !isSharing);
        surf.Text(isAdmin ? L"At least 12 characters. Local approval required for every admin session."
                          : L"Verify and choose session access once per connection.",
                  RectF(passBox.left, passBox.bottom + 3.0f, cw, 16.0f), ctx.smallText.Get(), col::muted);

        // Primary & session buttons
        surf.Button(btnStart,
                    isStopping ? L"Stopping..." : isSharing ? L"Stop sharing" : L"Start sharing",
                    rc::iconfonts::glyph::screenShare, 15.0f, ctx.buttonLg.Get(),
                    !isSharing, isSharing, hoverId == kBtnStart, pressId == kBtnStart, !isStopping, false);
        if(!isAdmin)surf.Button(btnChat,
                    L"Chat",
                    rc::iconfonts::glyph::chatBubbleOutline, 14.0f, ctx.buttonLg.Get(),
                    false, false, hoverId == kBtnChat, pressId == kBtnChat, true, false);
        const bool discEnabled = isSharing && !isStopping;
        surf.Button(btnDisc,
                    L"Disconnect viewer",
                    rc::iconfonts::glyph::personOff, 14.0f, ctx.buttonLg.Get(),
                    false, false, hoverId == kBtnDisc, pressId == kBtnDisc, discEnabled, false);

        PaintAddressesAndActions(padX, cw);

        if(!isAdmin){
            surf.Button(btnFiles, L"Received files",
                        rc::iconfonts::glyph::folderOpen, 14.0f, ctx.buttonSm.Get(),
                        false, false, hoverId == kBtnFiles, pressId == kBtnFiles, true, false);
            const std::wstring unattendedLabel = unattendedRunning ? L"Unattended: ON" : unattendedInstalled ? L"Unattended (off)" : L"Unattended setup";
            surf.Button(btnAdminMode,L"Admin mode",L"",0,ctx.buttonSm.Get(),false,false,hoverId==kBtnAdminMode,pressId==kBtnAdminMode,!isSharing,false);
            surf.Button(btnUnattended,unattendedLabel,L"",0,ctx.buttonSm.Get(),unattendedRunning,false,hoverId==kBtnUnattended,pressId==kBtnUnattended,true,false);
            surf.Button(btnTrustGuide,L"Trusted devices",L"",0,ctx.buttonSm.Get(),false,false,hoverId==kBtnTrustGuide,pressId==kBtnTrustGuide,true,false);
        }

        if(isAdmin){
            const float ty = trustInput.top - 22.0f;
            surf.Fill(RectF(padX, ty - 7.0f, cw, 1.0f), col::divider);
            surf.Text(L"Trusted IPs (allowed viewers)",RectF(padX,ty,cw*0.65f,16),ctx.label.Get(),col::ink);
            surf.Text(L"Stop sharing to edit",RectF(padX+cw*0.65f,ty,cw*0.35f,16),ctx.smallText.Get(),col::muted,DWRITE_TEXT_ALIGNMENT_TRAILING);
            surf.InputFrame(trustInput,hoverTrust,GetFocus()==editTrust,!isSharing);
            surf.Button(trustSave,editingTrust<0?L"Save":L"Update",L"",0,ctx.buttonSm.Get(),true,false,hoverId==kBtnTrustSave,pressId==kBtnTrustSave,!isSharing,false);
            surf.FillRoundBorder(trustBox,8,col::surface,col::border,1);
            trustScroll=std::clamp(trustScroll,0,std::max(0,int(trustedIps.size())-2));
            if(trustedIps.empty())surf.Text(L"No saved viewer IPs. Add your viewer's LAN or Tailscale address.",trustBox,ctx.smallText.Get(),col::muted,DWRITE_TEXT_ALIGNMENT_CENTER,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const float tRowH = TrustRowH();
            for(int i=trustScroll;i<int(trustedIps.size())&&i<trustScroll+2;++i){
                const float ry=trustBox.top+1.0f+tRowH*(i-trustScroll);
                if(i>trustScroll)surf.Fill(RectF(trustBox.left+1,ry,trustBox.right-trustBox.left-2,1),col::divider);
                surf.Text(trustedIps[i],RectF(trustBox.left+12,ry,trustBox.right-trustBox.left-190,tRowH),ctx.mono.Get(),col::ink,DWRITE_TEXT_ALIGNMENT_LEADING,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                auto e=TrustEditRect(i),d=TrustDeleteRect(i);
                surf.Button(e,L"Edit",L"",0,ctx.buttonSm.Get(),false,false,hoverId==kBtnTrustEdit+i,pressId==kBtnTrustEdit+i,!isSharing,false);
                surf.Button(d,L"Delete",L"",0,ctx.buttonSm.Get(),false,false,hoverId==kBtnTrustDelete+i,pressId==kBtnTrustDelete+i,!isSharing,false);
            }
            surf.Text(L"Saved IPs filter connections, not identity. Scroll list for more.",RectF(padX,trustBox.bottom+3,cw,16),ctx.smallText.Get(),col::muted);
        }

        // Monitor section
        const float div2Y = monitorBox.top - 27.0f;
        surf.Fill(RectF(padX, div2Y, cw, 1.0f), col::divider);
        surf.Text(L"Monitor to share", RectF(padX, div2Y + 7.0f, cw, 16.0f), ctx.label.Get(), col::ink);
        const std::wstring mText = (monitorIdx >= 0 && monitorIdx < static_cast<int>(monitors.size())) ? monitors[monitorIdx] : L"No displays detected";
        surf.ComboBox(monitorBox, mText, hoverId == kComboMonitor, false, !isSharing && !monitors.empty(), false);

        const HRESULT paintResult=surf.rt->EndDraw();
        if(paintResult==D2DERR_RECREATE_TARGET)surf.Reset();
        if(SUCCEEDED(paintResult)&&!initialPaint){initialPaint=true;rc::startup::trace.mark("Host first full paint");rc::startup::trace.flush();}
    }

    D2D1_RECT_F TrustEditRect(int i) const { const float rh = TrustRowH(); return RectF(trustBox.right-146,trustBox.top+1.0f+rh*(i-trustScroll)+(rh-28.0f)*0.5f,62,28); }
    D2D1_RECT_F TrustDeleteRect(int i) const { const float rh = TrustRowH(); return RectF(trustBox.right-76,trustBox.top+1.0f+rh*(i-trustScroll)+(rh-28.0f)*0.5f,68,28); }
    int HitButton(float x, float y) const {
        if (isAdmin) {
            if (Hit(tabLive, x, y)) return kTabLive;
            if (Hit(tabUnattended, x, y)) return kTabUnattended;
            if (unattendedTab) {
                if (Hit(svcQualityBox, x, y)) return kSvcComboScale;
                if (Hit(svcFpsBox, x, y)) return kSvcComboFps;
                if (Hit(svcChkEnroll, x, y)) return kSvcChkRequireEnroll;
                if (Hit(svcChkFirewall, x, y)) return kSvcChkFirewall;
                if (Hit(svcBtnSaveStart, x, y)) return kSvcBtnSaveStart;
                if (unattendedInstalled && !unattendedRunning && Hit(svcBtnStart, x, y)) return kSvcBtnStart;
                if (unattendedRunning && Hit(svcBtnStop, x, y)) return kSvcBtnStop;
                if (unattendedRunning && !svcEnrolling && Hit(svcBtnEnroll, x, y)) return kSvcBtnEnroll;
                if (unattendedConfigured && unattendedEnrolledCount > 0 && Hit(svcBtnRevoke, x, y)) return kSvcBtnRevoke;
                if (Hit(svcBtnOpenLog, x, y)) return kSvcBtnOpenLog;
                if (unattendedInstalled && Hit(svcBtnUninstall, x, y)) return kSvcBtnUninstall;
                if (!addresses.empty() && Hit(btnCopy, x, y)) return kBtnCopy;
                if (!addressesLoading && Hit(btnRefresh, x, y)) return kBtnRefresh;
                return 0;
            }
        } else {
            if(Hit(btnUnattended,x,y))return kBtnUnattended;
            if(!isSharing&&Hit(btnAdminMode,x,y))return kBtnAdminMode;
            if(Hit(btnTrustGuide,x,y))return kBtnTrustGuide;
        }
        if(isAdmin&&!isSharing){
            if(Hit(trustSave,x,y))return kBtnTrustSave;
            for(int i=trustScroll;i<int(trustedIps.size())&&i<trustScroll+2;++i){
                if(Hit(TrustEditRect(i),x,y))return kBtnTrustEdit+i;
                if(Hit(TrustDeleteRect(i),x,y))return kBtnTrustDelete+i;
            }
        }
        if (!isStopping && Hit(btnStart, x, y)) return kBtnStart;
        if (!isAdmin && Hit(btnChat, x, y)) return kBtnChat;
        if (isSharing && !isStopping && Hit(btnDisc, x, y)) return kBtnDisc;
        if (!addresses.empty() && Hit(btnCopy, x, y)) return kBtnCopy;
        if (!addressesLoading && Hit(btnRefresh, x, y)) return kBtnRefresh;
        if (!isAdmin && Hit(btnFiles, x, y)) return kBtnFiles;
        if (!isSharing && Hit(qualityBox, x, y)) return kComboQuality;
        if (!isSharing && !monitors.empty() && Hit(monitorBox, x, y)) return kComboMonitor;
        return 0;
    }

    int HitAddress(float x, float y) const {
        if (addresses.empty() || !Hit(addrBox, x, y)) return -1;
        const int idx = addrScroll + static_cast<int>((y - addrBox.top - 1.0f) / AddrRowH());
        return (idx >= addrScroll && idx < addrScroll+AddressRows() && idx < static_cast<int>(addresses.size())) ? idx : -1;
    }

    void FireButton(int id) {
        if (isAdmin && id == kTabLive) {
            if (unattendedTab) {
                unattendedTab = false;
                LayoutEdits();
                if (cb.onTabChanged) cb.onTabChanged(false);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return;
        }
        if (isAdmin && id == kTabUnattended) {
            if (!unattendedTab) {
                unattendedTab = true;
                LayoutEdits();
                if (cb.onTabChanged) cb.onTabChanged(true);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return;
        }
        if (id == kSvcComboScale) {
            ShowComboPopup(hwnd, svcQualityBox, qualities, svcQualityIdx, [this](int picked) {
                svcQualityIdx = picked;
                InvalidateRect(hwnd, nullptr, FALSE);
            });
            return;
        }
        if (id == kSvcComboFps) {
            ShowComboPopup(hwnd, svcFpsBox, svcFpsOptions, svcFpsIdx, [this](int picked) {
                svcFpsIdx = picked;
                InvalidateRect(hwnd, nullptr, FALSE);
            });
            return;
        }
        if (id == kSvcChkRequireEnroll) { svcRequireEnroll = !svcRequireEnroll; InvalidateRect(hwnd, nullptr, FALSE); return; }
        if (id == kSvcChkFirewall) { svcFirewall = !svcFirewall; InvalidateRect(hwnd, nullptr, FALSE); return; }
        if (id == kSvcBtnSaveStart && cb.onSvcSaveStart) { cb.onSvcSaveStart(); return; }
        if (id == kSvcBtnStart && cb.onSvcStart) { cb.onSvcStart(); return; }
        if (id == kSvcBtnStop && cb.onSvcStop) { cb.onSvcStop(); return; }
        if (id == kSvcBtnEnroll && cb.onSvcEnroll) { cb.onSvcEnroll(); return; }
        if (id == kSvcBtnRevoke && cb.onSvcRevoke) { cb.onSvcRevoke(); return; }
        if (id == kSvcBtnOpenLog && cb.onSvcOpenLog) { cb.onSvcOpenLog(); return; }
        if (id == kSvcBtnUninstall && cb.onSvcUninstall) { cb.onSvcUninstall(); return; }
        if(id==kBtnUnattended&&cb.onUnattended){cb.onUnattended();return;}
        if(id==kBtnAdminMode&&!isAdmin&&!isSharing&&cb.onAdminMode){cb.onAdminMode();return;}
        if(id==kBtnTrustGuide&&!isAdmin&&cb.onTrustedGuide){cb.onTrustedGuide();return;}
        if(isAdmin && !isSharing && cb.onTrustChange){
            if(id==kBtnTrustSave){cb.onTrustChange(0,editingTrust);return;}
            if(id>=kBtnTrustEdit&&id<kBtnTrustEdit+32){cb.onTrustChange(1,id-kBtnTrustEdit);return;}
            if(id>=kBtnTrustDelete&&id<kBtnTrustDelete+32){cb.onTrustChange(2,id-kBtnTrustDelete);return;}
        }
        if (id == kBtnStart && cb.onStartStop) {
            wchar_t pBuf[32]{}, pwBuf[128]{};
            if (editPort) GetWindowTextW(editPort, pBuf, 32);
            if (editPass) GetWindowTextW(editPass, pwBuf, 128);
            cb.onStartStop(pBuf, pwBuf, qualityIdx, monitorIdx);
            SecureZeroMemory(pwBuf, sizeof(pwBuf));
        } else if (id == kBtnChat && cb.onOpenChat) {
            cb.onOpenChat();
        } else if (id == kBtnDisc && cb.onDisconnect) {
            cb.onDisconnect();
        } else if (id == kBtnCopy && cb.onCopyIp) {
            if (selectedAddr >= 0 && selectedAddr < static_cast<int>(addresses.size())) {
                cb.onCopyIp(addresses[selectedAddr].ip);
                copied = true;
                SetTimer(hwnd, kCopiedTimer, 1400, nullptr);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (id == kBtnRefresh && cb.onRefresh) {
            copied = false;
            cb.onRefresh();
        } else if (id == kBtnFiles && cb.onOpenFiles) {
            cb.onOpenFiles();
        } else if (id == kComboQuality) {
            ShowComboPopup(hwnd, qualityBox, qualities, qualityIdx, [this](int picked) {
                qualityIdx = picked;
                InvalidateRect(hwnd, nullptr, FALSE);
            });
        } else if (id == kComboMonitor) {
            ShowComboPopup(hwnd, monitorBox, monitors, monitorIdx, [this](int picked) {
                monitorIdx = picked;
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

// Shared standalone Direct2D Session Chat window state (used by rc_agent.exe).
struct ChatWindowUi {
    static constexpr int kCmdSend = 3101;
    static constexpr float kHeaderH = 54.0f;
    static constexpr float kComposerH = 58.0f;

    Surface surf;
    ChatList list;
    HWND hwnd = nullptr;
    HWND edit = nullptr;
    HFONT fontBody = nullptr;
    std::wstring peerName = L"Viewer";
    D2D1_RECT_F sendRect{}, inputBox{}, listArea{};
    bool hoverSend = false, pressSend = false, trackingLeave = false;
    std::function<void(const std::string&)> onSend;

    void ComputeRects(float w, float h) {
        listArea = RectF(0, kHeaderH, w, std::max(10.0f, h - kHeaderH - kComposerH));
        const float compTop = h - kComposerH;
        const float sendSize = 36.0f, padL = 12.0f, padR = 12.0f, gap = 8.0f;
        inputBox = RectF(padL, compTop + 11.0f, std::max(40.0f, w - padL - padR - sendSize - gap), 36.0f);
        sendRect = RectF(w - padR - sendSize, compTop + 11.0f, sendSize, sendSize);
    }

    void Layout() {
        if (!hwnd) return;
        const float s = WindowScale(hwnd);
        RECT cr{}; GetClientRect(hwnd, &cr);
        ComputeRects((cr.right - cr.left) / s, (cr.bottom - cr.top) / s);
        if (fontBody) DeleteObject(fontBody);
        fontBody = Context::Get().MakeGdiFont(static_cast<int>(14.0f * s), false);
        if (edit) {
            SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(fontBody), TRUE);
            MoveWindow(edit,
                       static_cast<int>((inputBox.left + 12.0f) * s),
                       static_cast<int>((inputBox.top + 9.0f) * s),
                       static_cast<int>((inputBox.right - inputBox.left - 24.0f) * s),
                       static_cast<int>(19.0f * s), TRUE);
        }
    }

    void Paint() {
        if (!surf.Ensure(hwnd)) return;
        surf.SyncDpi();
        const float s = WindowScale(hwnd);
        RECT cr{}; GetClientRect(hwnd, &cr);
        const float w = (cr.right - cr.left) / s;
        const float h = (cr.bottom - cr.top) / s;
        ComputeRects(w, h);
        auto& ctx = Context::Get();

        surf.rt->BeginDraw();
        surf.rt->Clear(col::surface);

        // Header
        surf.FillRound(RectF(14.0f, 13.0f, 28.0f, 28.0f), 6.0f, col::accentSoft);
        surf.Icon(rc::iconfonts::glyph::chatBubbleOutline, RectF(14.0f, 13.0f, 28.0f, 28.0f), 14.0f, col::accent);
        surf.Text(L"Session chat", RectF(52.0f, 8.0f, w - 66.0f, 20.0f), ctx.heading.Get(), col::ink);
        surf.Circle(55.5f, 36.0f, 3.5f, col::live);
        surf.Text(peerName + L" \u00B7 Encrypted", RectF(64.0f, 27.0f, w - 76.0f, 18.0f), ctx.smallText.Get(), col::muted);
        surf.Fill(RectF(0, kHeaderH - 1.0f, w, 1.0f), col::divider);

        // Bubbles
        list.Draw(surf, listArea);

        // Composer
        const float compTop = h - kComposerH;
        surf.Fill(RectF(0, compTop, w, 1.0f), col::divider);
        surf.InputFrame(inputBox, false, GetFocus() == edit, true);

        wchar_t cur[4]{};
        const bool canSend = edit && GetWindowTextW(edit, cur, 4) > 0;
        surf.FillRoundBorder(sendRect, 8.0f,
                             !canSend ? col::surfaceLow : pressSend ? col::accentPressed : hoverSend ? col::accentHover : col::accent,
                             canSend ? col::accent : col::divider, canSend ? 0.0f : 1.0f);
        surf.Icon(rc::iconfonts::glyph::send, sendRect, 15.0f, canSend ? col::white : col::muted);

        if (surf.rt->EndDraw() == D2DERR_RECREATE_TARGET) surf.Reset();
    }

    void SendCurrent() {
        if (!edit) return;
        wchar_t buf[512]{};
        GetWindowTextW(edit, buf, 512);
        std::wstring ws(buf);
        while (!ws.empty() && std::iswspace(ws.front())) ws.erase(ws.begin());
        while (!ws.empty() && std::iswspace(ws.back())) ws.pop_back();
        if (ws.empty()) return;
        int n = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
        std::string utf8(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), utf8.data(), n, nullptr, nullptr);
        SetWindowTextW(edit, L"");
        list.Add(MsgKind::Outgoing, "You", utf8);
        if (onSend) onSend(utf8);
        InvalidateRect(hwnd, nullptr, FALSE);
        SetFocus(edit);
    }

    void Cleanup() {
        surf.Reset();
        if (fontBody) { DeleteObject(fontBody); fontBody = nullptr; }
    }
};

} // namespace rc::d2d
