// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>

namespace edition::osd {
// Owned by the video window thread. No timer callback may outlive the filter.
inline constexpr UINT_PTR StartupTimer = 0x3A5;
inline constexpr wchar_t FadeStart[] = L"MPCVR.StartupFade";
inline constexpr DWORD FadeMs = 144;

inline HWND CreateStartupCard(HWND parent, HINSTANCE instance)
{
    const auto create = [&](DWORD style) {
        return CreateWindowExW(style, L"STATIC", L"", WS_CHILD | SS_OWNERDRAW | SS_NOPREFIX,
            0, 0, 0, 0, parent, nullptr, instance, nullptr);
    };
    // Hosts without layered-child support still get the animated native card.
    HWND card = create(WS_EX_LAYERED);
    if (card && SetLayeredWindowAttributes(card, 0, 255, LWA_COLORKEY | LWA_ALPHA)) return card;
    if (card) DestroyWindow(card);
    return create(0);
}

inline void HideStartupCard(HWND parent, HWND card)
{
    KillTimer(parent, StartupTimer);
    RemovePropW(card, FadeStart);
    ShowWindow(card, SW_HIDE);
}

inline void ShowStartupCard(HWND parent, HWND card)
{
    RemovePropW(card, FadeStart);
    if (GetWindowLongPtrW(card, GWL_EXSTYLE) & WS_EX_LAYERED)
        SetLayeredWindowAttributes(card, 0, 255, LWA_COLORKEY | LWA_ALPHA);
    ShowWindow(card, SW_SHOWNOACTIVATE);
    SetTimer(parent, StartupTimer, 15, nullptr);
}

inline void FinishStartupCard(HWND parent, HWND card, DWORD presented)
{
    if (presented && GetTickCount() - presented < FadeMs && IsWindowVisible(card) &&
        (GetWindowLongPtrW(card, GWL_EXSTYLE) & WS_EX_LAYERED) &&
        SetTimer(parent, StartupTimer, 16, nullptr) &&
        SetPropW(card, FadeStart, reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(presented)))) return;
    HideStartupCard(parent, card);
}

inline void TickStartupCard(HWND parent, HWND card, bool pending)
{
    const auto start = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(GetPropW(card, FadeStart)));
    if (pending) {
        if (!start && IsWindowVisible(card))
            RedrawWindow(card, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        return;
    }
    const DWORD age = GetTickCount() - start;
    if (start && age < FadeMs) {
        const float t = float(age) / FadeMs;
        const BYTE alpha = static_cast<BYTE>(255.f * (1.f - t*t*(3.f - 2.f*t)));
        if (SetLayeredWindowAttributes(card, 0, alpha, LWA_COLORKEY | LWA_ALPHA)) return;
    }
    HideStartupCard(parent, card);
}

// Same 280 x 100 slot as DrawMark. Before Present there is only a black
// backdrop. Paint the rim locally, without a swap-chain read or GPU lock.
inline void PaintStartupCard(const DRAWITEMSTRUCT& item)
{
    const int w = item.rcItem.right - item.rcItem.left;
    const int h = item.rcItem.bottom - item.rcItem.top;
    if (w <= 0 || h <= 0) return;
    constexpr int W = 560, H = 200;
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB};
    void* bits = nullptr;
    const HDC dc = CreateCompatibleDC(item.hDC);
    const auto bitmap = CreateDIBSection(item.hDC, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bitmap) {
        if (dc) DeleteDC(dc);
        if (bitmap) DeleteObject(bitmap);
        FillRect(item.hDC, &item.rcItem, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return;
    }
    const auto oldBitmap = SelectObject(dc, bitmap);
    const auto tick = GetTickCount64();
    const float sweep = 2.1f * float(tick % 3200) / 3200.f - .35f;
    const auto clamp = [](float t) { return (std::min)(1.f, (std::max)(0.f, t)); };
    for (int y = 0; y < H; ++y) {
        const float v = (y + .5f) / H;
        for (int x = 0; x < W; ++x) {
            const float u = (x + .5f) / W;
            const float dx = std::abs(x + .5f - W/2) - 224.f;
            const float dy = std::abs(y + .5f - H/2) - 44.f;
            const float edge = 40.f - (dx > 0 && dy > 0 ? std::sqrt(dx*dx + dy*dy) : (std::max)(dx, dy));
            const float glint = std::abs(u + v - 1.f);
            const float rim = clamp(2.3f - edge) * (55.f + 112.f * glint);
            const float gloss = clamp(1.f - edge/10.f);
            const float light = rim + gloss*gloss*30.f + 30.f*(1.f-v)*(1.f-v) +
                13.f*clamp(1.f-std::abs(u + .38f*v - .31f)*5.f) +
                18.f*clamp(1.f-std::abs(u + .36f*v - sweep)*4.f);
            const float coverage = clamp(edge + .5f);
            const auto channel = [&](float base) { return DWORD((std::min)(255.f, (base + light)*coverage)); };
            static_cast<DWORD*>(bits)[y*W+x] = (channel(13)<<16) | (channel(23)<<8) | channel(38);
        }
    }
    auto rect = [&](int l, int t, int r, int b, COLORREF c) {
        RECT area{l,t,r,b};
        SetDCBrushColor(dc,c);
        FillRect(dc,&area,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    constexpr auto gold = RGB(255,213,145), white = RGB(255,248,229);
    rect(160,48,162,152,RGB(102,111,121));
    // A partial ring around the play glyph, independent of timer progress.
    const auto pen = CreatePen(PS_SOLID, 7, white);
    const auto oldPen = SelectObject(dc,pen);
    constexpr double tau = 6.283185307179586;
    const double a = tau * double(tick % 1600) / 1600.;
    Arc(dc,44,53,138,147,91+int(60*std::cos(a)),100+int(60*std::sin(a)),
        91+int(60*std::cos(a+1.12)),100+int(60*std::sin(a+1.12)));
    SelectObject(dc,oldPen);
    DeleteObject(pen);
    POINT play[]{{80,76},{80,124},{116,100}};
    const auto oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc,GetStockObject(NULL_PEN));
    SetDCBrushColor(dc,gold);
    Polygon(dc,play,3);
    SelectObject(dc,oldBrush);
    SelectObject(dc,oldPen);
    SetBkMode(dc,TRANSPARENT);
    auto label = [&](LPCWSTR value, int top, int bottom, int height, COLORREF color) {
        const auto font = CreateFontW(-height,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        const auto oldFont = SelectObject(dc,font);
        RECT area{190,top,529,bottom};
        SetTextColor(dc,color);
        SIZE extent{};
        GetTextExtentPoint32W(dc,value,lstrlenW(value),&extent);
        DrawTextW(dc,value,-1,&area,DT_LEFT|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX);
        SelectObject(dc,oldFont);
        DeleteObject(font);
        return area.left + extent.cx;
    };
    label(L"MPC VIDEO RENDERER",34,82,29,white);
    const int dots = (std::min)(480L, label(L"Initializing",79,160,54,gold) + 6);
    SelectObject(dc,GetStockObject(NULL_PEN));
    SelectObject(dc,GetStockObject(DC_BRUSH));
    for (int i = 0; i < 3; ++i) {
        const double pulse = .5 + .5*std::cos(tau * double(tick % 1440) / 1440. - i*.9);
        SetDCBrushColor(dc,RGB(int(107+148*pulse),int(96+117*pulse),int(79+66*pulse)));
        const int x = dots + 17*i;
        Ellipse(dc,x,129,x+11,140);
    }
    SelectObject(dc,oldPen);
    SelectObject(dc,oldBrush);
    const int saved = SaveDC(item.hDC);
    SetStretchBltMode(item.hDC,HALFTONE);
    SetBrushOrgEx(item.hDC,0,0,nullptr);
    StretchBlt(item.hDC,0,0,w,h,dc,0,0,W,H,SRCCOPY);
    if (saved) RestoreDC(item.hDC,saved);
    SelectObject(dc,oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}
}
