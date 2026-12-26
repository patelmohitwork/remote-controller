#pragma once
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <d2d1.h>
#include <dwrite_3.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <cwctype>
#include <functional>
#include <string>
#include <vector>
#include "HostFontBytes.h"
#include "IconFontBytes.h"
#include "StartupTrace.h"

namespace rc::d2d {

using Microsoft::WRL::ComPtr;

// Exact Remote Expert white/teal design tokens (matches Stitch HTML & QML Theme.qml).
inline D2D1_COLOR_F Hex(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f,
                        ((rgb >> 8) & 0xFF) / 255.0f,
                        (rgb & 0xFF) / 255.0f, a);
}

namespace col {
inline const D2D1_COLOR_F bg            = Hex(0xF7FAFA);
inline const D2D1_COLOR_F surface       = Hex(0xFFFFFF);
inline const D2D1_COLOR_F surfaceLow    = Hex(0xF1F4F4);
inline const D2D1_COLOR_F divider       = Hex(0xEBEEEF);
inline const D2D1_COLOR_F surfaceHigh   = Hex(0xE6E9E9);
inline const D2D1_COLOR_F border        = Hex(0xBEC8CA);
inline const D2D1_COLOR_F borderSoft    = Hex(0xC8D3D5);
inline const D2D1_COLOR_F borderStrong  = Hex(0x6F797A);
inline const D2D1_COLOR_F ink           = Hex(0x181C1D);
inline const D2D1_COLOR_F muted         = Hex(0x3F494A);
inline const D2D1_COLOR_F accent        = Hex(0x00555D);
inline const D2D1_COLOR_F accentHover   = Hex(0x0E6F78);
inline const D2D1_COLOR_F accentPressed = Hex(0x004046);
inline const D2D1_COLOR_F accentSoft    = Hex(0xC7E5E9);
inline const D2D1_COLOR_F accentSoftHov = Hex(0xB8DCE1);
inline const D2D1_COLOR_F accentSoftPrs = Hex(0xA6D0D6);
inline const D2D1_COLOR_F accentSoftInk = Hex(0x4B676B);
inline const D2D1_COLOR_F focusRing     = Hex(0x00555D, 0.35f);
inline const D2D1_COLOR_F danger        = Hex(0xBA1A1A);
inline const D2D1_COLOR_F dangerHover   = Hex(0xA41414);
inline const D2D1_COLOR_F dangerPressed = Hex(0x860E0E);
inline const D2D1_COLOR_F chevron       = Hex(0x6B7280);
inline const D2D1_COLOR_F white         = Hex(0xFFFFFF);
inline const D2D1_COLOR_F live          = Hex(0x16A34A);
inline const D2D1_COLOR_F liveSoft      = Hex(0xDCFCE7);
inline const D2D1_COLOR_F liveInk       = Hex(0x15803D);
inline const D2D1_COLOR_F warn          = Hex(0xB45309);
inline const D2D1_COLOR_F warnSoft      = Hex(0xFEF3C7);
inline const D2D1_COLOR_F glassBg       = Hex(0xFFFFFF, 0.94f);
inline const D2D1_COLOR_F shadowLight   = Hex(0x000000, 0.06f);
inline const D2D1_COLOR_F shadowMed     = Hex(0x000000, 0.14f);
inline const D2D1_COLOR_F canvasBg      = Hex(0x10171B);
inline const D2D1_COLOR_F canvasCard    = Hex(0x172127);
inline const D2D1_COLOR_F canvasBorder  = Hex(0x25343C);
inline const D2D1_COLOR_F canvasText    = Hex(0xE2EAEC);
inline const D2D1_COLOR_F canvasMuted   = Hex(0x8AA0A7);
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
    std::swprintf(buf, 16, L"%02d:%02d", tmLocal.tm_hour, tmLocal.tm_min);
    return buf;
}

inline float WindowScale(HWND hwnd) {
    UINT dpi = 96;
    using GetDpiFn = UINT(WINAPI*)(HWND);
    static auto fn = reinterpret_cast<GetDpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    using GetSysDpiFn = UINT(WINAPI*)();
    static auto sysFn = reinterpret_cast<GetSysDpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));
    if (fn && hwnd) dpi = fn(hwnd);
    else if (sysFn) dpi = sysFn();
    return dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
}

inline D2D1_RECT_F RectF(float x, float y, float w, float h) {
    return D2D1::RectF(x, y, x + w, y + h);
}

inline bool Hit(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

// Process-wide Direct2D + DirectWrite factory and in-memory font collection.
struct Context {
    ComPtr<ID2D1Factory> d2dFactory;
    ComPtr<IDWriteFactory> dwriteFactory;
    ComPtr<IDWriteFontCollection> customCollection;
    ComPtr<IDWriteInMemoryFontFileLoader> memLoader;
    std::vector<HANDLE> gdiFontHandles;
    bool customFontsOk = false;
    bool initialized = false;

    // Text formats (DIPs = CSS px)
    ComPtr<IDWriteTextFormat> title;       // Red Hat Display 24 Bold
    ComPtr<IDWriteTextFormat> heading;     // Instrument Sans SemiBold 16
    ComPtr<IDWriteTextFormat> body;        // Instrument Sans 14 Regular
    ComPtr<IDWriteTextFormat> label;       // Instrument Sans Medium 13
    ComPtr<IDWriteTextFormat> buttonLg;    // Instrument Sans SemiBold 14
    ComPtr<IDWriteTextFormat> buttonSm;    // Instrument Sans Medium 13
    ComPtr<IDWriteTextFormat> smallText;   // Instrument Sans 12 Regular
    ComPtr<IDWriteTextFormat> badge;       // Instrument Sans Medium 12
    ComPtr<IDWriteTextFormat> mono;        // Source Code Pro Medium 13
    ComPtr<IDWriteTextFormat> monoSm;      // Source Code Pro Medium 12
    ComPtr<IDWriteTextFormat> icon12;      // Material Symbols Outlined 12
    ComPtr<IDWriteTextFormat> icon14;      // Material Symbols Outlined 14
    ComPtr<IDWriteTextFormat> icon15;      // Material Symbols Outlined 15
    ComPtr<IDWriteTextFormat> icon18;      // Material Symbols Outlined 18
    ComPtr<IDWriteTextFormat> icon22;      // Material Symbols Outlined 22

    // Matching GDI fonts for borderless native EDIT child controls
    HFONT gdiBody = nullptr;
    HFONT gdiMono = nullptr;

    static Context& Get() {
        static Context instance;
        instance.Init();
        return instance;
    }

    void Init() {
        if (initialized) return;
        initialized=true;
        rc::startup::trace.mark("D2D/DirectWrite initialization begin");
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(dwriteFactory.GetAddressOf()));
        rc::startup::trace.mark("D2D/DirectWrite factories ready");
        if (!d2dFactory || !dwriteFactory) return;

        // Load private fonts into GDI too so EDIT child controls use exact Instrument Sans / Source Code Pro
        struct FontMem { const unsigned char* bytes; DWORD size; };
        const FontMem allFonts[] = {
            { rc::hostfonts::body, static_cast<DWORD>(sizeof(rc::hostfonts::body)) },
            { rc::hostfonts::label, static_cast<DWORD>(sizeof(rc::hostfonts::label)) },
            { rc::hostfonts::button, static_cast<DWORD>(sizeof(rc::hostfonts::button)) },
            { rc::hostfonts::title, static_cast<DWORD>(sizeof(rc::hostfonts::title)) },
            { rc::hostfonts::mono, static_cast<DWORD>(sizeof(rc::hostfonts::mono)) },
            { rc::iconfonts::materialSymbols, static_cast<DWORD>(sizeof(rc::iconfonts::materialSymbols)) },
        };
        // GDI is only used by body and monospace EDIT controls. Other fonts
        // already load in DirectWrite; registering them twice is unnecessary.
        for (size_t i : {size_t(0),size_t(4)}) {
            const auto& f=allFonts[i];
            DWORD cnt=0;
            HANDLE h=AddFontMemResourceEx(const_cast<unsigned char*>(f.bytes),f.size,nullptr,&cnt);
            if(h&&cnt)gdiFontHandles.push_back(h);
            else if(h)RemoveFontMemResourceEx(h);
        }
        rc::startup::trace.mark("GDI edit fonts registered");

        // Load all 6 embedded TTFs directly into DirectWrite (zero disk files, Win10 1703+ / Win11)
        ComPtr<IDWriteFactory5> dw5;
        if (SUCCEEDED(dwriteFactory.As(&dw5)) && dw5) {
            if (SUCCEEDED(dw5->CreateInMemoryFontFileLoader(&memLoader)) &&
                SUCCEEDED(dw5->RegisterFontFileLoader(memLoader.Get()))) {
                ComPtr<IDWriteFontSetBuilder1> builder;
                if (SUCCEEDED(dw5->CreateFontSetBuilder(&builder))) {
                    bool allOk = true;
                    for (const auto& f : allFonts) {
                        ComPtr<IDWriteFontFile> file;
                        if (SUCCEEDED(memLoader->CreateInMemoryFontFileReference(
                                dw5.Get(), f.bytes, f.size, nullptr, &file)) && file) {
                            if (FAILED(builder->AddFontFile(file.Get()))) allOk = false;
                        } else {
                            allOk = false;
                        }
                    }
                    ComPtr<IDWriteFontSet> fontSet;
                    if (allOk && SUCCEEDED(builder->CreateFontSet(&fontSet)) && fontSet) {
                        ComPtr<IDWriteFontCollection1> col1;
                        if (SUCCEEDED(dw5->CreateFontCollectionFromFontSet(fontSet.Get(), &col1)) && col1) {
                            customCollection = col1;
                            customFontsOk = true;
                        }
                    }
                }
            }
        }

        rc::startup::trace.mark("DirectWrite custom font collection ready");
        auto makeFmt = [&](const wchar_t* fam, float size, DWRITE_FONT_WEIGHT w,
                           ComPtr<IDWriteTextFormat>& out, bool useCustom = true) {
            IDWriteFontCollection* coll = (useCustom && customFontsOk) ? customCollection.Get() : nullptr;
            const wchar_t* chosen = (useCustom && customFontsOk) ? fam : L"Segoe UI";
            dwriteFactory->CreateTextFormat(chosen, coll, w, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &out);
            if (out) {
                out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        };

        makeFmt(L"Red Hat Display", 24.0f, DWRITE_FONT_WEIGHT_BOLD, title);
        makeFmt(L"Instrument Sans SemiBold", 16.0f, DWRITE_FONT_WEIGHT_NORMAL, heading);
        makeFmt(L"Instrument Sans", 14.0f, DWRITE_FONT_WEIGHT_NORMAL, body);
        makeFmt(L"Instrument Sans Medium", 13.0f, DWRITE_FONT_WEIGHT_NORMAL, label);
        makeFmt(L"Instrument Sans SemiBold", 14.0f, DWRITE_FONT_WEIGHT_NORMAL, buttonLg);
        makeFmt(L"Instrument Sans Medium", 13.0f, DWRITE_FONT_WEIGHT_NORMAL, buttonSm);
        makeFmt(L"Instrument Sans", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, smallText);
        makeFmt(L"Instrument Sans Medium", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, badge);
        if (customFontsOk) {
            makeFmt(L"Source Code Pro Medium", 13.0f, DWRITE_FONT_WEIGHT_NORMAL, mono);
            makeFmt(L"Source Code Pro Medium", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, monoSm);
        } else {
            makeFmt(L"Consolas", 13.0f, DWRITE_FONT_WEIGHT_NORMAL, mono, false);
            makeFmt(L"Consolas", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, monoSm, false);
        }
        makeFmt(L"Material Symbols Outlined", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, icon12);
        makeFmt(L"Material Symbols Outlined", 14.0f, DWRITE_FONT_WEIGHT_NORMAL, icon14);
        makeFmt(L"Material Symbols Outlined", 15.0f, DWRITE_FONT_WEIGHT_NORMAL, icon15);
        makeFmt(L"Material Symbols Outlined", 18.0f, DWRITE_FONT_WEIGHT_NORMAL, icon18);
        makeFmt(L"Material Symbols Outlined", 22.0f, DWRITE_FONT_WEIGHT_NORMAL, icon22);

        if (smallText) smallText->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        if (body) body->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        rc::startup::trace.mark("Text formats ready");
    }

    HFONT MakeGdiFont(int px, bool monoFont) {
        return CreateFontW(-px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                           monoFont ? (customFontsOk ? L"Source Code Pro Medium" : L"Consolas")
                                    : (customFontsOk ? L"Instrument Sans" : L"Segoe UI"));
    }

    ~Context() {
        if (gdiBody) DeleteObject(gdiBody);
        if (gdiMono) DeleteObject(gdiMono);
        if (dwriteFactory && memLoader) {
            dwriteFactory->UnregisterFontFileLoader(memLoader.Get());
        }
        for (HANDLE h : gdiFontHandles) RemoveFontMemResourceEx(h);
    }
};

// Lightweight per-HWND render helper.
struct Surface {
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    HWND hwnd = nullptr;

    bool Ensure(HWND w, bool startupDialog=false) {
        hwnd = w;
        RECT rc{};
        GetClientRect(w, &rc);
        const UINT width = std::max(1L, rc.right - rc.left);
        const UINT height = std::max(1L, rc.bottom - rc.top);
        if (rt) {
            const auto sz = rt->GetPixelSize();
            if (sz.width != width || sz.height != height) {
                rt->Resize(D2D1::SizeU(width, height));
            }
            return true;
        }
        auto& ctx = Context::Get();
        if (!ctx.d2dFactory || !ctx.dwriteFactory) return false;
        // Small, mostly static dialogs don't need to initialize the GPU path.
        // The actual live viewer still uses the default hardware-capable target.
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            startupDialog ? D2D1_RENDER_TARGET_TYPE_SOFTWARE : D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        const auto bounds=D2D1::HwndRenderTargetProperties(w,D2D1::SizeU(width,height));
        HRESULT hr=ctx.d2dFactory->CreateHwndRenderTarget(props,bounds,&rt);
        if(FAILED(hr)&&startupDialog){
            rt.Reset();props.type=D2D1_RENDER_TARGET_TYPE_DEFAULT;
            hr=ctx.d2dFactory->CreateHwndRenderTarget(props,bounds,&rt);
        }
        if(FAILED(hr)||!rt)return false;
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if(FAILED(rt->CreateSolidColorBrush(col::ink,&brush))||!brush){Reset();return false;}
        return true;
    }

    void SyncDpi() {
        if (!rt || !hwnd) return;
        const float dpi = WindowScale(hwnd) * 96.0f;
        rt->SetDpi(dpi, dpi);
    }

    void Reset() {
        brush.Reset();
        rt.Reset();
    }

    void Fill(const D2D1_RECT_F& r, const D2D1_COLOR_F& c) {
        brush->SetColor(c);
        rt->FillRectangle(r, brush.Get());
    }

    void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c) {
        brush->SetColor(c);
        rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush.Get());
    }

    void DrawRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c, float stroke = 1.0f) {
        const float inset = stroke * 0.5f;
        D2D1_RECT_F ir = D2D1::RectF(r.left + inset, r.top + inset, r.right - inset, r.bottom - inset);
        brush->SetColor(c);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(ir, std::max(0.0f, radius - inset), std::max(0.0f, radius - inset)),
                                 brush.Get(), stroke);
    }

    void FillRoundBorder(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& fill,
                         const D2D1_COLOR_F& stroke, float strokeW = 1.0f) {
        FillRound(r, radius, fill);
        if (strokeW > 0.0f) DrawRound(r, radius, stroke, strokeW);
    }

    void Shadow(const D2D1_RECT_F& r, float radius, float yOffset = 1.0f, float spread = 2.0f, bool strong = false) {
        D2D1_RECT_F s1 = D2D1::RectF(r.left - spread, r.top + yOffset - spread * 0.4f,
                                     r.right + spread, r.bottom + yOffset + spread);
        FillRound(s1, radius + spread, strong ? Hex(0x000000, 0.07f) : Hex(0x000000, 0.03f));
        D2D1_RECT_F s2 = D2D1::RectF(r.left - spread * 0.5f, r.top + yOffset,
                                     r.right + spread * 0.5f, r.bottom + yOffset + spread * 0.5f);
        FillRound(s2, radius + spread * 0.5f, strong ? Hex(0x000000, 0.10f) : Hex(0x000000, 0.04f));
    }

    void Circle(float cx, float cy, float radius, const D2D1_COLOR_F& c) {
        brush->SetColor(c);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush.Get());
    }

    void Line(float x1, float y1, float x2, float y2, const D2D1_COLOR_F& c, float width = 1.0f) {
        brush->SetColor(c);
        rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush.Get(), width);
    }

    // Exact Tailwind Forms thin chevron SVG (M6 8l4 4 4-4)
    void ChevronDown(float cx, float cy, float w = 10.0f, float h = 5.0f, const D2D1_COLOR_F& c = col::chevron) {
        ComPtr<ID2D1StrokeStyle> style;
        D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        Context::Get().d2dFactory->CreateStrokeStyle(sp, nullptr, 0, &style);
        brush->SetColor(c);
        const float lx = cx - w * 0.5f, rx = cx + w * 0.5f;
        const float ty = cy - h * 0.5f, by = cy + h * 0.5f;
        rt->DrawLine(D2D1::Point2F(lx, ty), D2D1::Point2F(cx, by), brush.Get(), 1.5f, style.Get());
        rt->DrawLine(D2D1::Point2F(cx, by), D2D1::Point2F(rx, ty), brush.Get(), 1.5f, style.Get());
    }

    float MeasureText(const std::wstring& s, IDWriteTextFormat* fmt, float maxW = 2000.0f) const {
        if (s.empty() || !fmt) return 0.0f;
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(Context::Get().dwriteFactory->CreateTextLayout(
                s.c_str(), static_cast<UINT32>(s.size()), fmt, maxW, 200.0f, &layout)) || !layout) return 0.0f;
        DWRITE_TEXT_METRICS m{};
        layout->GetMetrics(&m);
        return m.widthIncludingTrailingWhitespace;
    }

    D2D1_SIZE_F MeasureWrapped(const std::wstring& s, IDWriteTextFormat* fmt, float maxW) const {
        if (s.empty() || !fmt || maxW <= 4.0f) return D2D1::SizeF(0, 0);
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(Context::Get().dwriteFactory->CreateTextLayout(
                s.c_str(), static_cast<UINT32>(s.size()), fmt, maxW, 4000.0f, &layout)) || !layout) return D2D1::SizeF(0, 0);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        DWRITE_TEXT_METRICS m{};
        layout->GetMetrics(&m);
        return D2D1::SizeF(m.width, m.height);
    }

    void Text(const std::wstring& s, const D2D1_RECT_F& r, IDWriteTextFormat* fmt, const D2D1_COLOR_F& c,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
              bool wrap = false, bool ellipsis = false) {
        if (s.empty() || !fmt) return;
        ComPtr<IDWriteTextLayout> layout;
        const float w = std::max(1.0f, r.right - r.left);
        const float h = std::max(1.0f, r.bottom - r.top);
        if (FAILED(Context::Get().dwriteFactory->CreateTextLayout(
                s.c_str(), static_cast<UINT32>(s.size()), fmt, w, h, &layout)) || !layout) return;
        layout->SetTextAlignment(align);
        layout->SetParagraphAlignment(valign);
        layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (ellipsis) {
            ComPtr<IDWriteInlineObject> trimSign;
            if (SUCCEEDED(Context::Get().dwriteFactory->CreateEllipsisTrimmingSign(fmt, &trimSign))) {
                DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
                layout->SetTrimming(&trim, trimSign.Get());
            }
        }
        brush->SetColor(c);
        rt->DrawTextLayout(D2D1::Point2F(r.left, r.top), layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void Icon(const wchar_t* glyph, const D2D1_RECT_F& r, float px, const D2D1_COLOR_F& c) {
        if (!glyph || !glyph[0]) return;
        auto& ctx = Context::Get();
        IDWriteTextFormat* fmt = (px <= 12.5f) ? ctx.icon12.Get()
                               : (px <= 14.5f) ? ctx.icon14.Get()
                               : (px <= 16.5f) ? ctx.icon15.Get()
                               : (px <= 20.0f) ? ctx.icon18.Get()
                               : ctx.icon22.Get();
        Text(glyph, r, fmt, c, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, false);
    }

    void FocusRing(const D2D1_RECT_F& r, float radius) {
        D2D1_RECT_F fr = D2D1::RectF(r.left - 2.0f, r.top - 2.0f, r.right + 2.0f, r.bottom + 2.0f);
        DrawRound(fr, radius + 2.0f, col::focusRing, 2.0f);
    }

    void Button(const D2D1_RECT_F& r, const std::wstring& label, const wchar_t* iconGlyph,
                float iconPx, IDWriteTextFormat* textFmt,
                bool primary, bool danger, bool hovered, bool pressed, bool enabled, bool focused,
                float radius = 8.0f) {
        D2D1_COLOR_F fill = col::surface;
        D2D1_COLOR_F stroke = col::border;
        D2D1_COLOR_F ink = col::ink;
        D2D1_COLOR_F iconCol = col::muted;
        float strokeW = 1.0f;

        if (primary) {
            fill = pressed ? col::accentPressed : hovered ? col::accentHover : col::accent;
            strokeW = 0.0f;
            ink = col::white;
            iconCol = col::white;
        } else if (danger) {
            fill = pressed ? col::dangerPressed : hovered ? col::dangerHover : col::danger;
            strokeW = 0.0f;
            ink = col::white;
            iconCol = col::white;
        } else {
            fill = !enabled ? col::surfaceLow : pressed ? col::surfaceHigh : hovered ? col::surfaceLow : col::surface;
            stroke = col::border;
            ink = enabled ? col::ink : col::muted;
            iconCol = col::muted;
        }

        if (!enabled) {
            fill.a *= 0.6f;
            stroke.a *= 0.6f;
            ink.a *= 0.6f;
            iconCol.a *= 0.6f;
        }

        FillRoundBorder(r, radius, fill, stroke, strokeW);
        if (focused && enabled) FocusRing(r, radius);

        const float gap = 8.0f;
        const float textW = MeasureText(label, textFmt);
        const bool hasIcon = iconGlyph && iconGlyph[0];
        const float totalW = textW + (hasIcon ? iconPx + gap : 0.0f);
        float x = (r.left + r.right - totalW) * 0.5f;
        if (hasIcon) {
            Icon(iconGlyph, D2D1::RectF(x, r.top, x + iconPx, r.bottom), iconPx, iconCol);
            x += iconPx + gap;
        }
        Text(label, D2D1::RectF(x, r.top, x + textW + 4.0f, r.bottom), textFmt, ink,
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // Crisp right-aligned pill badge (never overlaps title — sized strictly from DirectWrite measurement!)
    void StatusBadge(float rightX, float centerY, const std::wstring& label, bool connected) {
        auto& ctx = Context::Get();
        const float textW = MeasureText(label, ctx.badge.Get());
        const float iconPx = 12.0f;
        const float padH = 9.0f;
        const float gap = 4.0f;
        const float w = padH * 2.0f + iconPx + gap + textW;
        const float h = 26.0f;
        D2D1_RECT_F r = D2D1::RectF(rightX - w, centerY - h * 0.5f, rightX, centerY + h * 0.5f);
        FillRoundBorder(r, h * 0.5f, connected ? col::liveSoft : col::surfaceLow,
                        connected ? col::live : col::border, 1.0f);
        Icon(rc::iconfonts::glyph::checkCircle,
             D2D1::RectF(r.left + padH, r.top, r.left + padH + iconPx, r.bottom),
             iconPx, connected ? col::liveInk : col::accent);
        Text(label, D2D1::RectF(r.left + padH + iconPx + gap, r.top, r.right - padH + 2.0f, r.bottom),
             ctx.badge.Get(), connected ? col::liveInk : col::muted,
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    void ComboBox(const D2D1_RECT_F& r, const std::wstring& text, bool hovered, bool open, bool enabled, bool focused) {
        auto& ctx = Context::Get();
        D2D1_COLOR_F fill = col::surface;
        D2D1_COLOR_F borderC = (open || focused) ? col::accent : hovered ? col::borderStrong : col::border;
        D2D1_COLOR_F ink = col::ink;
        if (!enabled) { fill.a *= 0.6f; borderC.a *= 0.6f; ink.a *= 0.6f; }
        FillRoundBorder(r, 8.0f, fill, borderC, 1.0f);
        if (focused && enabled) FocusRing(r, 8.0f);
        Text(text, D2D1::RectF(r.left + 13.0f, r.top, r.right - 34.0f, r.bottom),
             ctx.body.Get(), ink, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
        ChevronDown(r.right - 20.0f, (r.top + r.bottom) * 0.5f, 10.0f, 5.0f, col::chevron);
    }

    void InputFrame(const D2D1_RECT_F& r, bool hovered, bool focused, bool enabled) {
        D2D1_COLOR_F fill = col::surface;
        D2D1_COLOR_F borderC = focused ? col::accent : hovered ? col::borderStrong : col::border;
        if (!enabled) { fill = col::surfaceLow; borderC.a *= 0.6f; }
        FillRoundBorder(r, 8.0f, fill, borderC, 1.0f);
        if (focused && enabled) FocusRing(r, 8.0f);
    }

    void CheckBox(const D2D1_RECT_F& r, const std::wstring& text, bool checked, bool hovered, bool enabled = true) {
        auto& ctx = Context::Get();
        const float boxSz = 17.0f;
        const float by = (r.top + r.bottom - boxSz) * 0.5f;
        D2D1_RECT_F box = RectF(r.left, by, boxSz, boxSz);
        D2D1_COLOR_F fill = checked ? (hovered ? col::accentHover : col::accent) : col::surface;
        D2D1_COLOR_F stroke = checked ? fill : hovered ? col::borderStrong : col::border;
        D2D1_COLOR_F ink = enabled ? col::ink : col::muted;
        if (!enabled) { fill.a *= 0.55f; stroke.a *= 0.55f; ink.a *= 0.55f; }
        FillRoundBorder(box, 4.0f, fill, stroke, checked ? 0.0f : 1.25f);
        if (checked) {
            ComPtr<ID2D1StrokeStyle> style;
            D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
            Context::Get().d2dFactory->CreateStrokeStyle(sp, nullptr, 0, &style);
            D2D1_COLOR_F ck = col::white;
            if (!enabled) ck.a *= 0.7f;
            brush->SetColor(ck);
            rt->DrawLine(D2D1::Point2F(box.left + 4.0f, box.top + 8.7f),
                         D2D1::Point2F(box.left + 7.2f, box.top + 12.0f), brush.Get(), 2.0f, style.Get());
            rt->DrawLine(D2D1::Point2F(box.left + 7.2f, box.top + 12.0f),
                         D2D1::Point2F(box.left + 13.0f, box.top + 5.2f), brush.Get(), 2.0f, style.Get());
        }
        Text(text, D2D1::RectF(box.right + 10.0f, r.top, r.right, r.bottom),
             ctx.label.Get(), ink, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    }
};

// Lightweight custom rounded white Direct2D ComboBox popup window.
struct PopupState {
    Surface surf;
    std::vector<std::wstring> items;
    int selected = 0;
    int hovered = -1;
    std::function<void(int)> onPick;
    bool picked = false;
};

inline LRESULT CALLBACK PopupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PopupState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        if (st && st->surf.Ensure(hwnd)) {
            st->surf.SyncDpi();
            const float s = WindowScale(hwnd);
            RECT cr{}; GetClientRect(hwnd, &cr);
            const float w = (cr.right - cr.left) / s;
            const float h = (cr.bottom - cr.top) / s;
            auto& ctx = Context::Get();
            st->surf.rt->BeginDraw();
            st->surf.rt->Clear(col::surface);
            st->surf.DrawRound(RectF(0, 0, w, h), 8.0f, col::border, 1.0f);
            const float pad = 4.0f, rowH = 34.0f;
            for (size_t i = 0; i < st->items.size(); ++i) {
                D2D1_RECT_F rr = RectF(pad, pad + static_cast<float>(i) * rowH, w - pad * 2.0f, rowH);
                const bool isSel = (static_cast<int>(i) == st->selected);
                const bool isHov = (static_cast<int>(i) == st->hovered);
                if (isHov) st->surf.FillRound(rr, 6.0f, col::surfaceLow);
                else if (isSel) st->surf.FillRound(rr, 6.0f, col::accentSoft);
                st->surf.Text(st->items[i], D2D1::RectF(rr.left + 10.0f, rr.top, rr.right - 10.0f, rr.bottom),
                              ctx.body.Get(), isSel ? col::accent : col::ink,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
            }
            if (st->surf.rt->EndDraw() == D2DERR_RECREATE_TARGET) st->surf.Reset();
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!st) return 0;
        const float s = WindowScale(hwnd);
        const float y = GET_Y_LPARAM(lParam) / s;
        int idx = static_cast<int>((y - 4.0f) / 34.0f);
        if (idx < 0 || idx >= static_cast<int>(st->items.size())) idx = -1;
        if (idx != st->hovered) {
            st->hovered = idx;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (!st) return 0;
        const float s = WindowScale(hwnd);
        const float y = GET_Y_LPARAM(lParam) / s;
        const int idx = static_cast<int>((y - 4.0f) / 34.0f);
        if (idx >= 0 && idx < static_cast<int>(st->items.size())) {
            st->picked = true;
            if (st->onPick) st->onPick(idx);
        }
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY:
        delete st;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

inline void ShowComboPopup(HWND owner, const D2D1_RECT_F& dipRect, const std::vector<std::wstring>& items,
                           int selected, std::function<void(int)> onPick) {
    if (items.empty()) return;
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = PopupWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"RCD2DComboPopup";
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        RegisterClassW(&wc);
        reg = true;
    }
    const float s = WindowScale(owner);
    POINT pt{ static_cast<LONG>(dipRect.left * s), static_cast<LONG>((dipRect.bottom + 4.0f) * s) };
    ClientToScreen(owner, &pt);
    const int pw = static_cast<int>((dipRect.right - dipRect.left) * s);
    const int ph = static_cast<int>((8.0f + items.size() * 34.0f) * s);
    auto* st = new PopupState();
    st->items = items;
    st->selected = selected;
    st->hovered = selected;
    st->onPick = std::move(onPick);
    HWND pop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"RCD2DComboPopup", L"",
                               WS_POPUP | WS_VISIBLE, pt.x, pt.y, pw, ph, owner, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    SetWindowLongPtrW(pop, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
    InvalidateRect(pop, nullptr, FALSE);
    SetFocus(pop);
}

// Chat message model + Direct2D bubble list painter.
enum class MsgKind { System, Incoming, Outgoing };

struct ChatMsg {
    MsgKind kind = MsgKind::Incoming;
    std::wstring sender;
    std::wstring text;
    std::wstring time;
};

struct ChatList {
    std::vector<ChatMsg> items;
    float scrollY = 0.0f;
    float contentH = 0.0f;
    bool stickToBottom = true;

    void Add(MsgKind kind, const std::string& sender, const std::string& text) {
        std::string clean = text.substr(0, 2048);
        for (char& c : clean) { if (c == '\0' || c == '\r') c = ' '; }
        if (items.size() >= 200) items.erase(items.begin());
        items.push_back({ kind, Utf8ToWide(sender), Utf8ToWide(clean), CurrentTimeText() });
        stickToBottom = true;
    }

    void Wheel(float delta, float viewH) {
        const float maxS = std::max(0.0f, contentH - viewH);
        scrollY = std::clamp(scrollY - (delta > 0 ? 48.0f : -48.0f), 0.0f, maxS);
        stickToBottom = (scrollY >= maxS - 4.0f);
    }

    void Draw(Surface& surf, const D2D1_RECT_F& area) {
        auto& ctx = Context::Get();
        const float w = area.right - area.left;
        const float h = area.bottom - area.top;
        if (w <= 20.0f || h <= 20.0f) return;

        surf.Fill(area, col::surface);
        const float padX = 14.0f, padY = 14.0f, gap = 12.0f;
        const float maxBW = std::max(80.0f, (w - padX * 2.0f) * 0.82f);

        struct Layout { float totalH; float bw; float bh; };
        std::vector<Layout> layouts;
        float total = padY;
        for (const auto& m : items) {
            if (m.kind == MsgKind::System) {
                auto sz = surf.MeasureWrapped(m.text, ctx.smallText.Get(), std::max(60.0f, w - padX * 2.0f - 28.0f));
                float bh = sz.height + 12.0f;
                layouts.push_back({ bh, std::min(w - padX * 2.0f, sz.width + 24.0f), bh });
                total += bh + gap;
            } else {
                auto sz = surf.MeasureWrapped(m.text, ctx.body.Get(), std::max(40.0f, maxBW - 24.0f));
                float bw = std::min(maxBW, std::max(40.0f, sz.width + 24.0f));
                float bh = sz.height + 16.0f;
                layouts.push_back({ 18.0f + bh, bw, bh });
                total += 18.0f + bh + gap;
            }
        }
        contentH = total - (items.empty() ? 0.0f : gap) + padY;
        const float maxScroll = std::max(0.0f, contentH - h);
        if (stickToBottom) scrollY = maxScroll;
        scrollY = std::clamp(scrollY, 0.0f, maxScroll);

        surf.rt->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        float y = area.top + padY - scrollY;
        for (size_t i = 0; i < items.size(); ++i) {
            const auto& m = items[i];
            const auto& ly = layouts[i];
            if (y + ly.totalH >= area.top - 10.0f && y <= area.bottom + 10.0f) {
                if (m.kind == MsgKind::System) {
                    const float px = area.left + (w - ly.bw) * 0.5f;
                    D2D1_RECT_F pill = RectF(px, y, ly.bw, ly.bh);
                    surf.FillRound(pill, ly.bh * 0.5f, col::divider);
                    surf.Text(m.text, D2D1::RectF(pill.left + 12.0f, pill.top + 6.0f, pill.right - 12.0f, pill.bottom - 6.0f),
                              ctx.smallText.Get(), col::muted, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                } else {
                    const bool out = (m.kind == MsgKind::Outgoing);
                    const std::wstring meta = m.sender + L"  " + m.time;
                    surf.Text(meta, D2D1::RectF(area.left + padX, y, area.right - padX, y + 16.0f),
                              ctx.badge.Get(), col::muted, out ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                    const float bx = out ? (area.right - padX - ly.bw) : (area.left + padX);
                    D2D1_RECT_F br = RectF(bx, y + 18.0f, ly.bw, ly.bh);
                    surf.FillRoundBorder(br, 10.0f, out ? col::accent : col::surfaceLow,
                                         out ? col::accent : col::divider, out ? 0.0f : 1.0f);
                    surf.Text(m.text, D2D1::RectF(br.left + 12.0f, br.top + 8.0f, br.right - 12.0f, br.bottom - 8.0f),
                              ctx.body.Get(), out ? col::white : col::ink,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                }
            }
            y += ly.totalH + gap;
        }
        if (contentH > h && h > 24.0f) {
            const float trackH = h - 12.0f;
            const float thumbH = std::max(28.0f, trackH * (h / contentH));
            const float thumbY = area.top + 6.0f + (maxScroll > 0 ? (trackH - thumbH) * (scrollY / maxScroll) : 0.0f);
            surf.FillRound(RectF(area.right - 6.0f, thumbY, 4.0f, thumbH), 2.0f, Hex(0x6F797A, 0.45f));
        }
        surf.rt->PopAxisAlignedClip();
    }
};

// Subclass EDIT control so Enter triggers a callback cleanly.
inline LRESULT CALLBACK EditEnterProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                      UINT_PTR id, DWORD_PTR data) {
    if (msg == WM_KEYDOWN && wParam == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) {
        SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(static_cast<WORD>(data), BN_CLICKED), 0);
        return 0;
    }
    if (msg == WM_CHAR && wParam == L'\r') return 0;
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, EditEnterProc, id);
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

inline void HookEnter(HWND edit, int cmdId) {
    if (edit) SetWindowSubclass(edit, EditEnterProc, 2, static_cast<DWORD_PTR>(cmdId));
}

} // namespace rc::d2d
