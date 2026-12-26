#pragma once
#include <windows.h>
#include <string>
#include <algorithm>
#include "NativeTheme.h"
#include "HostLayout.h"
namespace rc::hosttheme {
inline constexpr COLORREF bg=RGB(247,250,250), white=RGB(255,255,255), ink=RGB(24,28,29),
  muted=RGB(63,73,74), line=RGB(190,200,202), accent=RGB(0,85,93), light=RGB(199,229,233), subtle=RGB(241,244,244);
inline RECT bounds(int x,int y,int w,int h,double s){return {rc::hostlayout::px(x,s),rc::hostlayout::px(y,s),rc::hostlayout::px(x+w,s),rc::hostlayout::px(y+h,s)};}
inline void fill(HDC dc,RECT r,COLORREF color){HBRUSH b=CreateSolidBrush(color);if(b){FillRect(dc,&r,b);DeleteObject(b);}}
inline void text(HDC dc,RECT r,const std::wstring& label,COLORREF color,UINT align=DT_LEFT){
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,color);DrawTextW(dc,label.c_str(),-1,&r,align|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
}
// Tiny native line icons, drawn without a font or additional runtime.
enum class Icon { none,screen,chat,disconnect,copy,refresh,folder,network,wifi,vpn,check };
inline void icon(HDC dc,Icon kind,int x,int y,int size,COLORREF color){
    if(kind==Icon::none)return;
    auto p=[&](int v){return MulDiv(v,size,16);};
    auto move=[&](int a,int b){MoveToEx(dc,x+p(a),y+p(b),nullptr);};
    auto lineTo=[&](int a,int b){LineTo(dc,x+p(a),y+p(b));};
    auto rect=[&](int l,int t,int r,int b){Rectangle(dc,x+p(l),y+p(t),x+p(r),y+p(b));};
    auto ellipse=[&](int l,int t,int r,int b){Ellipse(dc,x+p(l),y+p(t),x+p(r),y+p(b));};
    HPEN pen=CreatePen(PS_SOLID,1,color);
    if(!pen)return;
    auto oldPen=SelectObject(dc,pen),oldBrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
    switch(kind){
    case Icon::screen:rect(2,2,14,11);move(6,11);lineTo(6,14);move(10,11);lineTo(10,14);move(3,14);lineTo(13,14);break;
    case Icon::chat:move(2,2);lineTo(14,2);lineTo(14,11);lineTo(6,11);lineTo(2,14);lineTo(2,2);break;
    case Icon::disconnect:ellipse(5,1,11,7);move(1,15);lineTo(1,12);lineTo(5,9);lineTo(11,9);lineTo(15,12);lineTo(15,15);move(1,1);lineTo(15,15);break;
    case Icon::copy:rect(2,4,11,15);rect(5,1,14,12);break;
    case Icon::refresh:
        Arc(dc,x+p(2),y+p(2),x+p(14),y+p(14),x+p(13),y+p(5),x+p(5),y+p(2));
        move(13,1);lineTo(13,6);lineTo(8,6);break;
    case Icon::folder:move(1,4);lineTo(6,4);lineTo(8,6);lineTo(15,6);lineTo(13,13);lineTo(1,13);lineTo(1,4);move(1,6);lineTo(8,6);break;
    case Icon::network:rect(6,1,10,5);rect(1,11,5,15);rect(11,11,15,15);move(8,5);lineTo(8,8);move(3,11);lineTo(3,8);lineTo(13,8);lineTo(13,11);break;
    case Icon::wifi:move(1,5);lineTo(5,2);lineTo(11,2);lineTo(15,5);move(4,8);lineTo(6,6);lineTo(10,6);lineTo(12,8);move(7,11);lineTo(8,10);lineTo(9,11);ellipse(7,13,9,15);break;
    case Icon::vpn:ellipse(1,1,15,15);move(4,4);lineTo(12,12);move(12,4);lineTo(4,12);break;
    case Icon::check:ellipse(1,1,15,15);move(4,8);lineTo(7,11);lineTo(12,5);break;
    default:break;
    }
    SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(pen);
}
inline bool button(const DRAWITEMSTRUCT* item,double scale,bool primary,bool danger,Icon glyph){
    if(!item||item->CtlType!=ODT_BUTTON)return false;
    RECT r=item->rcItem;
    bool disabled=(item->itemState&ODS_DISABLED)!=0,pressed=(item->itemState&ODS_SELECTED)!=0;
    COLORREF base=white,stroke=line,fg=ink;
    if(primary){base=pressed?RGB(14,111,120):accent;stroke=base;fg=white;}
    if(danger){base=pressed?RGB(128,12,12):RGB(186,26,26);stroke=base;fg=white;}
    if(!primary&&!danger&&pressed)base=subtle;
    if(disabled){base=subtle;stroke=RGB(216,222,223);fg=RGB(142,151,152);}
    fill(item->hDC,r,white);rcui::panel(item->hDC,r,base,stroke);
    wchar_t caption[128]{};GetWindowTextW(item->hwndItem,caption,128);
    auto font=reinterpret_cast<HFONT>(SendMessage(item->hwndItem,WM_GETFONT,0,0));
    auto old=SelectObject(item->hDC,font?font:GetStockObject(DEFAULT_GUI_FONT));
    SIZE extent{};GetTextExtentPoint32W(item->hDC,caption,lstrlenW(caption),&extent);
    int size=rc::hostlayout::px(15,scale), gap=rc::hostlayout::px(7,scale);
    int total=extent.cx+(glyph==Icon::none?0:size+gap);
    int start=std::max(static_cast<int>(r.left)+5,(static_cast<int>(r.left+r.right)-total)/2);
    if(glyph!=Icon::none){icon(item->hDC,glyph,start,(r.top+r.bottom-size)/2,size,fg);start+=size+gap;}
    text(item->hDC,{start,r.top,r.right-3,r.bottom},caption,fg);
    SelectObject(item->hDC,old);
    if(item->itemState&ODS_FOCUS){RECT f=r;InflateRect(&f,-4,-4);DrawFocusRect(item->hDC,&f);}
    return true;
}
}
