#pragma once
#include <windows.h>
#include <algorithm>
#include <string>
namespace rcui {
inline HFONT font(int height=16,int weight=FW_NORMAL) {
    return CreateFontW(-height,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
}
inline constexpr COLORREF pageColor=RGB(245,247,250), inkColor=RGB(26,42,57);
inline void panel(HDC dc, RECT r, COLORREF color, COLORREF border) {
    if(r.right<=r.left || r.bottom<=r.top)return;
    HBRUSH brush=CreateSolidBrush(color);
    HPEN pen=CreatePen(PS_SOLID,1,border);
    if(brush && pen) {
        HGDIOBJ oldBrush=SelectObject(dc,brush),oldPen=SelectObject(dc,pen);
        RoundRect(dc,r.left,r.top,r.right,r.bottom,12,12);
        SelectObject(dc,oldBrush);SelectObject(dc,oldPen);
    }
    if(brush)DeleteObject(brush);if(pen)DeleteObject(pen);
}
// Owner draw changes presentation, not the native BUTTON's focus/click behavior.
inline void styleButton(HWND button) {
    if(!button)return;
    const LONG_PTR style=GetWindowLongPtr(button,GWL_STYLE);
    SetWindowLongPtr(button,GWL_STYLE,(style&~BS_TYPEMASK)|BS_OWNERDRAW);
    InvalidateRect(button,nullptr,TRUE);
}
inline bool drawButton(const DRAWITEMSTRUCT* item,bool primary=false,bool danger=false,bool dark=false) {
    if(!item || item->CtlType!=ODT_BUTTON)return false;
    RECT r=item->rcItem;
    const bool disabled=(item->itemState&ODS_DISABLED)!=0;
    const bool pressed=(item->itemState&ODS_SELECTED)!=0;
    COLORREF base=dark?RGB(36,49,64):RGB(255,255,255);
    COLORREF stroke=dark?RGB(58,77,94):RGB(205,216,226);
    COLORREF fg=dark?RGB(235,243,250):inkColor;
    if(primary){base=pressed?RGB(14,89,100):RGB(17,114,124);stroke=base;fg=RGB(255,255,255);}
    else if(danger){base=pressed?RGB(145,38,44):RGB(176,54,60);stroke=base;fg=RGB(255,255,255);}
    else if(pressed)base=dark?RGB(52,71,91):RGB(229,236,243);
    if(disabled){base=dark?RGB(37,44,53):RGB(235,239,243);stroke=base;fg=RGB(129,143,155);}
    HBRUSH background=CreateSolidBrush(dark?RGB(19,29,41):pageColor);
    if(background){FillRect(item->hDC,&r,background);DeleteObject(background);}
    panel(item->hDC,r,base,stroke);
    std::wstring title(256,L'\0');
    int len=GetWindowTextW(item->hwndItem,title.data(),static_cast<int>(title.size()));
    title.resize(std::max(0,len));
    HFONT controlFont=reinterpret_cast<HFONT>(SendMessage(item->hwndItem,WM_GETFONT,0,0));
    HGDIOBJ old=SelectObject(item->hDC,controlFont?controlFont:GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(item->hDC,TRANSPARENT);SetTextColor(item->hDC,fg);
    RECT t=r;InflateRect(&t,-5,0);
    DrawTextW(item->hDC,title.c_str(),-1,&t,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    SelectObject(item->hDC,old);
    if(item->itemState&ODS_FOCUS){RECT focus=r;InflateRect(&focus,-4,-4);DrawFocusRect(item->hDC,&focus);}
    return true;
}
}
