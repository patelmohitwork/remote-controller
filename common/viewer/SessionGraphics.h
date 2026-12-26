#pragma once

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace rcui {

inline void fill(HDC dc, RECT box, COLORREF color) {
    if (box.right <= box.left || box.bottom <= box.top) return;
    const auto brush = CreateSolidBrush(color);
    if (brush) { FillRect(dc, &box, brush); DeleteObject(brush); }
}

inline void text(HDC dc, RECT box, const char* label, COLORREF color, UINT flags = DT_LEFT) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextA(dc, label, -1, &box, flags | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

inline void status(HDC dc, RECT box, const std::string& left, const char* right, bool active) {
    const auto old = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    fill(dc, box, RGB(16,22,32));
    fill(dc, {box.left,box.top,box.right,box.top+1}, RGB(46,61,80));
    fill(dc, {box.left+16,box.top+12,box.left+22,box.top+18},
         active ? RGB(87,236,185) : RGB(234,180,94));
    const long rightWidth = right[0] && (box.right-box.left)>580 ? 170 : 0;
    text(dc, {box.left+33,box.top,box.right-rightWidth-12,box.bottom}, left.c_str(), RGB(224,237,247));
    if (rightWidth) text(dc, {box.right-rightWidth,box.top,box.right-14,box.bottom}, right, RGB(148,177,199), DT_RIGHT);
    SelectObject(dc, old);
}

inline void demo(HDC dc, RECT area, std::uint64_t tick) {
    const int width = area.right-area.left, height = area.bottom-area.top;
    fill(dc, area, RGB(10,17,26));
    if (width < 80 || height < 100) return;
    const int pad = std::clamp(width / 25, 16, 52);
    for (int x=pad; x<width; x+=28) fill(dc,{x,44,x+1,height},RGB(17,29,42));
    for (int y=44; y<height; y+=28) fill(dc,{pad,y,width-pad,y+1},RGB(17,29,42));

    fill(dc, {0,0,width,44}, RGB(21,32,46));
    fill(dc, {pad,20,pad+7,27}, RGB(87,236,185));
    const auto small = GetStockObject(DEFAULT_GUI_FONT);
    const auto old = SelectObject(dc, small);
    text(dc, {pad+17,0,width-pad,44}, "R E M O T E   E X P E R T   /   V I E W E R   L A B", RGB(226,239,248));
    const auto hero = CreateFontA(-std::clamp(width/19,22,56),0,0,0,FW_BOLD,FALSE,FALSE,FALSE,
        DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,"Segoe UI");
    if (hero) SelectObject(dc, hero);
    const int heading = std::clamp(height / 9, 47, 90);
    const int intro = std::clamp(height / 7, 32, 74);
    text(dc, {pad,heading,width-pad,heading+intro}, "Session cockpit", RGB(238,248,255));
    SelectObject(dc,small);
    text(dc, {pad,heading+intro,width-pad,heading+intro+27}, "Synthetic workstation  /  No host, network, or remote input", RGB(156,183,205));

    const int chartTop=heading+intro+45, chartBottom=height-26;
    if (chartBottom-chartTop>66 && width>240) {
        fill(dc,{pad,chartTop,width-pad,chartBottom},RGB(18,29,43));
        fill(dc,{pad,chartTop,width-pad,chartTop+2},RGB(81,216,178));
        text(dc,{pad+15,chartTop+6,width-pad-15,chartTop+34}, "SIGNAL TRACE   /   Simulated display animation", RGB(171,202,220));
        const auto pen = CreatePen(PS_SOLID, 2, RGB(87,236,185));
        if (pen) {
            const auto previous = SelectObject(dc,pen);
            const int start=pad+17, end=width-pad-18, plotTop=chartTop+42, plotBottom=chartBottom-16;
            if (plotBottom>plotTop+5) {
                for (int x=start;x<=end;++x) {
                    const double u=(x-start)*.028, t=(tick%100000)*.003;
                    const int y=(plotTop+plotBottom)/2+int((plotBottom-plotTop)*.42
                        *(std::sin(u+t)*.63+std::sin(u*.27-t*.54)*.37));
                    if (x==start) MoveToEx(dc,x,y,nullptr); else LineTo(dc,x,y);
                }
            }
            SelectObject(dc,previous);
            DeleteObject(pen);
        }
    }
    SelectObject(dc,old);
    if (hero) DeleteObject(hero);
}

} // namespace rcui
