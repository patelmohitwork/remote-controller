#pragma once
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>
#include "HostFontBytes.h"

namespace rc::chatui {

// Shared Remote Expert white/teal palette (matches supplied Stitch theme).
namespace col {
inline constexpr COLORREF bg            = RGB(247, 250, 250); // #F7FAFA
inline constexpr COLORREF surface       = RGB(255, 255, 255); // #FFFFFF
inline constexpr COLORREF surfaceLow    = RGB(241, 244, 244); // #F1F4F4
inline constexpr COLORREF divider       = RGB(235, 238, 239); // #EBEEEF
inline constexpr COLORREF surfaceHigh   = RGB(230, 233, 233); // #E6E9E9
inline constexpr COLORREF border        = RGB(190, 200, 202); // #BEC8CA
inline constexpr COLORREF borderSoft    = RGB(200, 211, 213); // #C8D3D5
inline constexpr COLORREF borderStrong  = RGB(111, 121, 122); // #6F797A
inline constexpr COLORREF ink           = RGB(24, 28, 29);    // #181C1D
inline constexpr COLORREF muted         = RGB(63, 73, 74);    // #3F494A
inline constexpr COLORREF accent        = RGB(0, 85, 93);     // #00555D
inline constexpr COLORREF accentHover   = RGB(14, 111, 120);  // #0E6F78
inline constexpr COLORREF accentPressed = RGB(0, 64, 70);     // #004046
inline constexpr COLORREF accentSoft    = RGB(199, 229, 233); // #C7E5E9
inline constexpr COLORREF danger        = RGB(186, 26, 26);   // #BA1A1A
inline constexpr COLORREF dangerHover   = RGB(164, 20, 20);   // #A41414
inline constexpr COLORREF dangerPressed = RGB(134, 14, 14);   // #860E0E
inline constexpr COLORREF live          = RGB(22, 163, 74);   // #16A34A
inline constexpr COLORREF liveSoft      = RGB(220, 252, 231); // #DCFCE7
inline constexpr COLORREF liveInk       = RGB(21, 128, 61);   // #15803D
inline constexpr COLORREF warn          = RGB(180, 83, 9);    // #B45309
inline constexpr COLORREF warnSoft      = RGB(254, 243, 199); // #FEF3C7
inline constexpr COLORREF canvasBg      = RGB(16, 23, 27);    // #10171B
inline constexpr COLORREF canvasCard    = RGB(23, 33, 39);    // #172127
inline constexpr COLORREF canvasBorder  = RGB(37, 52, 60);    // #25343C
inline constexpr COLORREF canvasText    = RGB(226, 234, 236); // #E2EAEC
inline constexpr COLORREF canvasMuted   = RGB(138, 160, 167); // #8AA0A7
inline constexpr COLORREF white         = RGB(255, 255, 255);
} // namespace col

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) {
        len = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (len <= 0) return {};
        std::wstring out(len, L'\0');
        MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
        return out;
    }
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

inline std::wstring CurrentTimeText() {
    std::time_t now = std::time(nullptr);
    std::tm tmLocal{};
    localtime_s(&tmLocal, &now);
    wchar_t buf[16]{};
    std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%02d:%02d", tmLocal.tm_hour, tmLocal.tm_min);
    return buf;
}

inline void FillRectColor(HDC dc, RECT r, COLORREF color) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    HBRUSH b = CreateSolidBrush(color);
    if (b) {
        FillRect(dc, &r, b);
        DeleteObject(b);
    }
}

inline void FillRoundRect(HDC dc, RECT r, int radius, COLORREF fill, COLORREF stroke, int strokeWidth = 1) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = strokeWidth > 0 ? CreatePen(PS_SOLID, strokeWidth, stroke) : static_cast<HPEN>(GetStockObject(NULL_PEN));
    if (b && p) {
        HGDIOBJ oldB = SelectObject(dc, b);
        HGDIOBJ oldP = SelectObject(dc, p);
        const int d = std::max(0, std::min(radius * 2, std::min(static_cast<int>(r.right - r.left), static_cast<int>(r.bottom - r.top))));
        RoundRect(dc, r.left, r.top, r.right, r.bottom, d, d);
        SelectObject(dc, oldB);
        SelectObject(dc, oldP);
    }
    if (b) DeleteObject(b);
    if (strokeWidth > 0 && p) DeleteObject(p);
}

inline void FillCircle(HDC dc, int cx, int cy, int radius, COLORREF color) {
    HBRUSH b = CreateSolidBrush(color);
    HPEN p = static_cast<HPEN>(GetStockObject(NULL_PEN));
    if (b) {
        HGDIOBJ oldB = SelectObject(dc, b);
        HGDIOBJ oldP = SelectObject(dc, p);
        Ellipse(dc, cx - radius, cy - radius, cx + radius + 1, cy + radius + 1);
        SelectObject(dc, oldB);
        SelectObject(dc, oldP);
        DeleteObject(b);
    }
}

inline void DrawTextBox(HDC dc, RECT r, const std::wstring& s, HFONT f, COLORREF color, UINT flags) {
    HGDIOBJ oldF = f ? SelectObject(dc, f) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, s.c_str(), -1, &r, flags | DT_NOPREFIX);
    if (oldF) SelectObject(dc, oldF);
}

inline int MeasureTextWidth(HDC dc, const std::wstring& s, HFONT f) {
    HGDIOBJ oldF = f ? SelectObject(dc, f) : nullptr;
    SIZE sz{};
    GetTextExtentPoint32W(dc, s.c_str(), static_cast<int>(s.size()), &sz);
    if (oldF) SelectObject(dc, oldF);
    return sz.cx;
}

// Compact crisp vector icons drawn with GDI (matches Material Symbols Outlined feel).
enum class Icon { none, monitor, fit, actualSize, fullScreen, exitFullScreen, files, chat, stats, disconnect, chevronDown, chevronUp, send, close };

inline void DrawIcon(HDC dc, Icon kind, int x, int y, int size, COLORREF color) {
    if (kind == Icon::none || size <= 0) return;
    HPEN pen = CreatePen(PS_SOLID, std::max(1, size >= 18 ? 2 : 1), color);
    if (!pen) return;
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    auto p = [&](int v) { return MulDiv(v, size, 16); };
    auto mv = [&](int a, int b) { MoveToEx(dc, x + p(a), y + p(b), nullptr); };
    auto ln = [&](int a, int b) { LineTo(dc, x + p(a), y + p(b)); };
    auto rc = [&](int l, int t, int r, int b) { Rectangle(dc, x + p(l), y + p(t), x + p(r), y + p(b)); };
    switch (kind) {
    case Icon::monitor:
        rc(2, 2, 14, 11); mv(6, 11); ln(6, 14); mv(10, 11); ln(10, 14); mv(4, 14); ln(12, 14); break;
    case Icon::fit:
        mv(2, 6); ln(2, 3); ln(5, 3); mv(11, 3); ln(14, 3); ln(14, 6);
        mv(14, 10); ln(14, 13); ln(11, 13); mv(5, 13); ln(2, 13); ln(2, 10); rc(5, 6, 11, 10); break;
    case Icon::actualSize:
        rc(2, 3, 14, 13); mv(5, 6); ln(7, 6); mv(7, 6); ln(7, 10); mv(10, 6); ln(12, 6); break;
    case Icon::fullScreen:
        mv(2, 6); ln(2, 2); ln(6, 2); mv(10, 2); ln(14, 2); ln(14, 6);
        mv(14, 10); ln(14, 14); ln(10, 14); mv(6, 14); ln(2, 14); ln(2, 10); break;
    case Icon::exitFullScreen:
        mv(2, 6); ln(6, 6); ln(6, 2); mv(10, 2); ln(10, 6); ln(14, 6);
        mv(14, 10); ln(10, 10); ln(10, 14); mv(6, 14); ln(6, 10); ln(2, 10); break;
    case Icon::files:
        mv(2, 4); ln(6, 4); ln(8, 6); ln(14, 6); ln(14, 13); ln(2, 13); ln(2, 4); break;
    case Icon::chat:
        mv(2, 3); ln(14, 3); ln(14, 11); ln(6, 11); ln(2, 14); ln(2, 3); break;
    case Icon::stats:
        mv(2, 13); ln(14, 13); mv(4, 13); ln(4, 9); mv(8, 13); ln(8, 5); mv(12, 13); ln(12, 7); break;
    case Icon::disconnect:
        mv(3, 10); ln(5, 7); ln(11, 7); ln(13, 10); mv(3, 10); ln(6, 10); mv(10, 10); ln(13, 10); break;
    case Icon::chevronDown:
        mv(4, 6); ln(8, 10); ln(12, 6); break;
    case Icon::chevronUp:
        mv(4, 10); ln(8, 6); ln(12, 10); break;
    case Icon::send:
        mv(2, 3); ln(14, 8); ln(2, 13); ln(5, 8); ln(2, 3); mv(5, 8); ln(13, 8); break;
    case Icon::close:
        mv(4, 4); ln(12, 12); mv(12, 4); ln(4, 12); break;
    default: break;
    }
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
}

// Loads the embedded Stitch white-theme fonts into the process (idempotent).
struct FontPack {
    std::vector<HANDLE> memHandles;
    HFONT title = nullptr;
    HFONT heading = nullptr;
    HFONT body = nullptr;
    HFONT label = nullptr;
    HFONT labelBold = nullptr;
    HFONT caption = nullptr;
    HFONT mono = nullptr;
    bool loadedCustom = false;

    static HFONT Make(const wchar_t* fam, int px, int weight) {
        return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, fam);
    }

    void Init() {
        if (body) return;
        using namespace rc::hostfonts;
        const struct Entry { const unsigned char* bytes; DWORD size; } entries[] = {
            { body_data(), body_size() }, { label_data(), label_size() },
            { button_data(), button_size() }, { title_data(), title_size() },
            { mono_data(), mono_size() }
        };
        bool ok = true;
        for (const auto& e : entries) {
            DWORD count = 0;
            HANDLE h = AddFontMemResourceEx(const_cast<unsigned char*>(e.bytes), e.size, nullptr, &count);
            if (h && count) memHandles.push_back(h);
            else ok = false;
        }
        loadedCustom = ok;
        const wchar_t* sans = ok ? L"Instrument Sans" : L"Segoe UI";
        const wchar_t* disp = ok ? L"Red Hat Display" : L"Segoe UI";
        const wchar_t* monofam = ok ? L"Source Code Pro" : L"Consolas";
        title = Make(disp, 19, FW_BOLD);
        heading = Make(sans, 14, FW_SEMIBOLD);
        body = Make(sans, 14, FW_NORMAL);
        label = Make(sans, 13, FW_MEDIUM);
        labelBold = Make(sans, 13, FW_SEMIBOLD);
        caption = Make(sans, 12, FW_MEDIUM);
        mono = Make(monofam, 12, FW_MEDIUM);
    }

    void Destroy() {
        for (HFONT* f : { &title, &heading, &body, &label, &labelBold, &caption, &mono }) {
            if (*f) { DeleteObject(*f); *f = nullptr; }
        }
        for (HANDLE h : memHandles) RemoveFontMemResourceEx(h);
        memHandles.clear();
    }

    ~FontPack() { Destroy(); }

private:
    static const unsigned char* body_data() { return rc::hostfonts::body; }
    static DWORD body_size() { return static_cast<DWORD>(sizeof(rc::hostfonts::body)); }
    static const unsigned char* label_data() { return rc::hostfonts::label; }
    static DWORD label_size() { return static_cast<DWORD>(sizeof(rc::hostfonts::label)); }
    static const unsigned char* button_data() { return rc::hostfonts::button; }
    static DWORD button_size() { return static_cast<DWORD>(sizeof(rc::hostfonts::button)); }
    static const unsigned char* title_data() { return rc::hostfonts::title; }
    static DWORD title_size() { return static_cast<DWORD>(sizeof(rc::hostfonts::title)); }
    static const unsigned char* mono_data() { return rc::hostfonts::mono; }
    static DWORD mono_size() { return static_cast<DWORD>(sizeof(rc::hostfonts::mono)); }
};

enum class MsgKind { System, Incoming, Outgoing };

struct Message {
    MsgKind kind = MsgKind::Incoming;
    std::wstring sender;
    std::wstring text;
    std::wstring time;
};

struct BubbleViewState {
    std::vector<Message> messages;
    const FontPack* fonts = nullptr;
    int scrollY = 0;
    int contentH = 0;
    bool stickToBottom = true;
    static constexpr size_t kMaxMessages = 200;

    int Measure(HDC dc, int width, std::vector<int>& heights) const {
        heights.clear();
        if (width <= 24) return 0;
        const int padX = 14;
        const int padY = 14;
        const int gap = 12;
        int y = padY;
        const int maxBubbleW = std::max(80, static_cast<int>((width - padX * 2) * 0.82));
        for (const auto& m : messages) {
            int h = 0;
            if (m.kind == MsgKind::System) {
                RECT tr{ 0, 0, std::max(60, width - padX * 2 - 28), 0 };
                HGDIOBJ old = SelectObject(dc, fonts && fonts->caption ? fonts->caption : GetStockObject(DEFAULT_GUI_FONT));
                DrawTextW(dc, m.text.c_str(), -1, &tr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
                SelectObject(dc, old);
                h = (tr.bottom - tr.top) + 12;
            } else {
                RECT tr{ 0, 0, std::max(40, maxBubbleW - 24), 0 };
                HGDIOBJ old = SelectObject(dc, fonts && fonts->body ? fonts->body : GetStockObject(DEFAULT_GUI_FONT));
                DrawTextW(dc, m.text.c_str(), -1, &tr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
                SelectObject(dc, old);
                h = 18 + (tr.bottom - tr.top) + 16; // meta row + text + vertical padding
            }
            heights.push_back(h);
            y += h + gap;
        }
        return y - gap + padY;
    }

    void Paint(HWND hwnd, HDC screen) {
        RECT client{};
        GetClientRect(hwnd, &client);
        const int w = client.right - client.left;
        const int h = client.bottom - client.top;
        if (w <= 0 || h <= 0) return;

        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
        if (!dc || !bmp) {
            if (bmp) DeleteObject(bmp);
            if (dc) DeleteDC(dc);
            return;
        }
        HGDIOBJ oldBmp = SelectObject(dc, bmp);
        FillRectColor(dc, client, col::surface);

        std::vector<int> heights;
        contentH = Measure(dc, w, heights);
        const int maxScroll = std::max(0, contentH - h);
        if (stickToBottom) scrollY = maxScroll;
        scrollY = std::clamp(scrollY, 0, maxScroll);

        const int padX = 14;
        const int gap = 12;
        const int maxBubbleW = std::max(80, static_cast<int>((w - padX * 2) * 0.82));
        int y = 14 - scrollY;

        for (size_t i = 0; i < messages.size(); ++i) {
            const auto& m = messages[i];
            const int mh = heights[i];
            if (y + mh >= -20 && y <= h + 20) {
                if (m.kind == MsgKind::System) {
                    RECT tr{ 0, 0, std::max(60, w - padX * 2 - 28), 0 };
                    HGDIOBJ old = SelectObject(dc, fonts && fonts->caption ? fonts->caption : GetStockObject(DEFAULT_GUI_FONT));
                    DrawTextW(dc, m.text.c_str(), -1, &tr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
                    SelectObject(dc, old);
                    const int pw = std::min(w - padX * 2, static_cast<int>(tr.right - tr.left) + 24);
                    const int px = (w - pw) / 2;
                    RECT pill{ px, y, px + pw, y + mh };
                    FillRoundRect(dc, pill, mh / 2, col::divider, col::divider, 1);
                    RECT txt{ pill.left + 12, pill.top + 6, pill.right - 12, pill.bottom - 6 };
                    DrawTextBox(dc, txt, m.text, fonts ? fonts->caption : nullptr, col::muted, DT_CENTER | DT_WORDBREAK);
                } else {
                    const bool outgoing = m.kind == MsgKind::Outgoing;
                    RECT tr{ 0, 0, std::max(40, maxBubbleW - 24), 0 };
                    HGDIOBJ old = SelectObject(dc, fonts && fonts->body ? fonts->body : GetStockObject(DEFAULT_GUI_FONT));
                    DrawTextW(dc, m.text.c_str(), -1, &tr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
                    SelectObject(dc, old);
                    const int textW = std::max(36, static_cast<int>(tr.right - tr.left));
                    const int bw = std::min(maxBubbleW, textW + 24);
                    const int bh = (tr.bottom - tr.top) + 16;
                    const int bx = outgoing ? (w - padX - bw) : padX;
                    const int by = y + 18;

                    const std::wstring meta = outgoing ? (m.sender + L"  " + m.time) : (m.sender + L"  " + m.time);
                    RECT metaR{ padX, y, w - padX, y + 16 };
                    DrawTextBox(dc, metaR, meta, fonts ? fonts->caption : nullptr, col::muted,
                                (outgoing ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE | DT_VCENTER);

                    RECT bubble{ bx, by, bx + bw, by + bh };
                    FillRoundRect(dc, bubble, 10, outgoing ? col::accent : col::surfaceLow,
                                  outgoing ? col::accent : col::divider, 1);
                    RECT txt{ bubble.left + 12, bubble.top + 8, bubble.right - 12, bubble.bottom - 8 };
                    DrawTextBox(dc, txt, m.text, fonts ? fonts->body : nullptr,
                                outgoing ? col::white : col::ink, DT_LEFT | DT_WORDBREAK);
                }
            }
            y += mh + gap;
        }

        // Minimal scrollbar indicator when scrollable
        if (contentH > h && h > 24) {
            const int trackH = h - 12;
            const int thumbH = std::max(28, MulDiv(h, trackH, contentH));
            const int thumbY = 6 + (maxScroll > 0 ? MulDiv(scrollY, trackH - thumbH, maxScroll) : 0);
            RECT thumb{ w - 6, thumbY, w - 2, thumbY + thumbH };
            FillRoundRect(dc, thumb, 2, col::border, col::border, 0);
        }

        BitBlt(screen, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
    }
};

inline LRESULT CALLBACK BubbleViewProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<BubbleViewState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* created = new BubbleViewState();
        created->fonts = reinterpret_cast<const FontPack*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (st) st->Paint(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        if (!st) return 0;
        RECT r{}; GetClientRect(hwnd, &r);
        const int maxScroll = std::max(0, st->contentH - static_cast<int>(r.bottom - r.top));
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        st->scrollY = std::clamp(st->scrollY - (delta > 0 ? 48 : -48), 0, maxScroll);
        st->stickToBottom = (st->scrollY >= maxScroll - 4);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_NCDESTROY:
        delete st;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

inline HWND CreateBubbleView(HWND parent, const FontPack* fonts, int id) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = BubbleViewProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"RCChatBubbleView";
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        RegisterClassW(&wc);
        registered = true;
    }
    return CreateWindowExW(0, L"RCChatBubbleView", L"", WS_CHILD | WS_CLIPCHILDREN,
                           0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                           GetModuleHandleW(nullptr), const_cast<FontPack*>(fonts));
}

inline void AddMessage(HWND view, MsgKind kind, const std::string& sender, const std::string& text) {
    if (!view) return;
    auto* st = reinterpret_cast<BubbleViewState*>(GetWindowLongPtrW(view, GWLP_USERDATA));
    if (!st) return;
    std::string clean = text.substr(0, 2048);
    for (char& c : clean) {
        if (c == '\0') c = ' ';
        else if (c == '\r') c = ' ';
    }
    if (st->messages.size() >= BubbleViewState::kMaxMessages) {
        st->messages.erase(st->messages.begin());
    }
    st->messages.push_back({ kind, Utf8ToWide(sender), Utf8ToWide(clean), CurrentTimeText() });
    st->stickToBottom = true;
    InvalidateRect(view, nullptr, FALSE);
}

inline void ClearMessages(HWND view) {
    if (!view) return;
    auto* st = reinterpret_cast<BubbleViewState*>(GetWindowLongPtrW(view, GWLP_USERDATA));
    if (!st) return;
    st->messages.clear();
    st->scrollY = 0;
    st->stickToBottom = true;
    InvalidateRect(view, nullptr, FALSE);
}

// Styled rounded button for Chat "Send" / Close.
inline bool DrawSendButton(const DRAWITEMSTRUCT* item, const FontPack* fonts, bool isPrimary = true) {
    if (!item || item->CtlType != ODT_BUTTON) return false;
    RECT r = item->rcItem;
    const bool disabled = (item->itemState & ODS_DISABLED) != 0;
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const COLORREF fill = isPrimary
        ? (disabled ? col::surfaceLow : pressed ? col::accentPressed : col::accent)
        : (pressed ? col::surfaceHigh : col::surface);
    const COLORREF stroke = isPrimary ? (disabled ? col::divider : fill) : col::border;
    const COLORREF fg = isPrimary ? (disabled ? col::muted : col::white) : col::ink;
    FillRectColor(item->hDC, r, col::surface);
    FillRoundRect(item->hDC, r, 8, fill, stroke, 1);
    wchar_t label[64]{};
    GetWindowTextW(item->hwndItem, label, 64);
    DrawTextBox(item->hDC, r, label, fonts ? fonts->labelBold : nullptr, fg,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (item->itemState & ODS_FOCUS) {
        RECT f = r; InflateRect(&f, -3, -3); DrawFocusRect(item->hDC, &f);
    }
    return true;
}

// Subclass EDIT control so pressing Enter triggers the associated send button ID.
inline LRESULT CALLBACK EnterSendSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                               UINT_PTR subclassId, DWORD_PTR refData) {
    if (msg == WM_KEYDOWN && wParam == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) {
        SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(static_cast<WORD>(refData), BN_CLICKED), 0);
        return 0;
    }
    if (msg == WM_CHAR && wParam == L'\r') return 0; // suppress beep
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, EnterSendSubclassProc, subclassId);
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

inline void HookEnterToSend(HWND edit, int sendButtonId) {
    if (edit) SetWindowSubclass(edit, EnterSendSubclassProc, 1, static_cast<DWORD_PTR>(sendButtonId));
}

} // namespace rc::chatui
