#pragma once
#include <windows.h>

// Fixed input lanes show both saved routes, independent of the active stream.
inline void drawAudioRoutes(const DRAWITEMSTRUCT& item,int stereo,int multi){
    const auto dc=item.hDC;
    const int saved=SaveDC(dc);
    const int w=item.rcItem.right-item.rcItem.left,h=item.rcItem.bottom-item.rcItem.top;
    if(!saved || w<=0 || h<=0){if(saved)RestoreDC(dc,saved);return;}
    SetViewportOrgEx(dc,item.rcItem.left,item.rcItem.top,nullptr);
    auto x=[&](int v){return MulDiv(v,w,297);};
    auto y=[&](int v){return MulDiv(v,h,74);};
    const COLORREF gold=RGB(255,205,120),cyan=RGB(91,218,235),dim=RGB(82,104,125);
    const COLORREF ink=RGB(236,244,252),bg=RGB(15,28,42);
    SelectObject(dc,GetStockObject(DC_BRUSH));
    SelectObject(dc,GetStockObject(DC_PEN));
    SetDCBrushColor(dc,bg);SetDCPenColor(dc,bg);
    Rectangle(dc,0,0,w,h);
    SetBkMode(dc,TRANSPARENT);
    auto font=CreateFontW(-y(9),0,0,0,FW_MEDIUM,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    if(font)SelectObject(dc,font);
    auto line=[&](int a,int b,int c,int d,COLORREF col){
        SetDCPenColor(dc,col);MoveToEx(dc,x(a),y(b),nullptr);LineTo(dc,x(c),y(d));
    };
    auto dot=[&](int a,int b,COLORREF col){
        SetDCBrushColor(dc,col);SetDCPenColor(dc,col);
        Ellipse(dc,x(a-2),y(b-2),x(a+2),y(b+2));
    };
    auto node=[&](int a,int b,int c,LPCWSTR label,COLORREF col){
        SetDCBrushColor(dc,RGB(23,43,61));SetDCPenColor(dc,col);
        RoundRect(dc,x(a),y(b-8),x(c),y(b+8),x(5),y(4));
        SetTextColor(dc,col==dim?RGB(139,157,174):col);
        RECT rect{x(a),y(b-8),x(c),y(b+8)};
        DrawTextW(dc,label,-1,&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    };
    const auto branch=stereo==2?gold:dim;
    const auto surround=multi==1?cyan:dim;
    line(6,14,241,14,gold);line(241,14,241,35,gold);
    line(241,35,253,35,gold);
    line(19,14,19,36,branch);line(19,36,120,36,branch);
    line(120,36,120,43,branch);line(120,43,241,43,branch);
    line(241,43,241,35,branch);
    line(6,62,120,62,cyan);line(120,62,120,53,surround);
    line(120,53,229,53,surround);line(229,53,229,44,surround);
    line(229,44,253,44,surround);
    const auto direct=multi==1?dim:cyan;
    line(120,62,120,68,direct);line(120,68,248,68,direct);
    line(248,68,248,44,direct);line(248,44,253,44,direct);
    node(30,14,106,stereo==0?L"Bypass":stereo==3?L"Binaural":stereo<0?L"Legacy":L"Natural",gold);
    node(30,36,106,L"Positioning",branch);
    node(30,62,106,multi==0?L"Downmix":multi<0?L"Legacy":L"Channels",cyan);
    node(135,48,213,L"Surround",multi==1 && stereo==2?ink:multi==1?cyan:branch);
    node(253,39,292,L"Output",ink);
    dot(6,14,gold);dot(6,62,cyan);
    if(stereo==2){dot(19,14,gold);dot(241,35,gold);}
    RestoreDC(dc,saved);
    if(font)DeleteObject(font);
}
