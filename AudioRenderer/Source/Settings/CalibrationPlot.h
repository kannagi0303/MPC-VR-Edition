#pragma once
#include "CalibrationIds.h"
#include "../Calibration/OffAxisEq.h"

// Draw in normalized coordinates, retaining the host's font and DPI.
class CalibrationPlot {
    HDC dc;
    int w,h;
    static constexpr COLORREF gold=RGB(255,205,125), aqua=RGB(102,223,233);
    static constexpr COLORREF muted=RGB(166,185,204), grid=RGB(52,73,94);
    void label(int x,int y,const wchar_t* text,COLORREF color,UINT align=TA_CENTER){
        SetTextAlign(dc,align|TA_TOP);
        SetTextColor(dc,color);
        TextOutW(dc,x,y,text,lstrlenW(text));
    }
    void stroke(POINT* pts,int n,COLORREF color,int thickness=1){
        auto pen=CreatePen(PS_SOLID,thickness,color);
        auto old=SelectObject(dc,pen);
        Polyline(dc,pts,n);
        SelectObject(dc,old);
        DeleteObject(pen);
    }
    void line(int x,int y,int xx,int yy,COLORREF color,int thickness=1){
        POINT pts[]={{x,y},{xx,yy}};
        stroke(pts,2,color,thickness);
    }
    void plan(const SpeakerLayout& p,bool valid){
        label(w/2,h/30,valid?L"LISTENING POSITION":L"LAST VALID LAYOUT",valid?muted:gold);
        // Cabinet symbols are schematic. Scale the three measured points.
        const double extent=std::max(p.lateral(),std::abs(p.offset));
        const double scale=std::min(w*0.38/extent,h*0.42/p.forward());
        const int cx=w/2, front=h*28/100;
        const int earX=cx+int(p.offset*scale), earY=front+int(p.forward()*scale);
        line(cx,front,cx,earY,grid);
        for(int ch=0;ch<2;++ch){
            const int sign=ch?-1:1;
            const int x=cx-sign*int(p.lateral()*scale);
            const double yaw=sign*p.toe[ch]*3.141592653589793/180;
            const double a=std::cos(yaw),b=std::sin(yaw);
            const auto point=[&](double dx,double dy)->POINT{
                return {x+int(scale*(a*dx+b*dy)),front+int(scale*(-b*dx+a*dy))};
            };
            const double d=std::min(p.lateral()*0.4,w*0.049/scale);
            POINT box[]={point(-d,0),point(-d,-2*d),point(d,-2*d),point(d,0),point(-d,0)};
            const auto color=ch?aqua:gold;
            line(x,front,earX,earY,grid);
            stroke(box,5,color,std::max(1,w/145));
            auto end=point(0,p.forward()*0.36);
            line(x,front,end.x,end.y,color,std::max(1,w/110));
            wchar_t buf[50];
            swprintf_s(buf,L"%s  %.1f\u00b0",ch?L"R":L"L",std::abs(p.angle(ch)*180/3.141592653589793-p.toe[ch]));
            label((ch?3:1)*w/4,h*79/100,buf,color);
        }
        int r=std::max(3,w/42);
        Ellipse(dc,earX-r,earY-r,earX+r,earY+r);
        label(cx,h*89/100,L"Horizontal off-axis",muted);
    }
    void graph(const SpeakerLayout& p,double rate,int mode,bool valid){
        OffAxisEq eq;
        eq.configure(rate,p);
        DriverResponse model(p);
        const int x0=w/19,x1=w-w/30,y0=h/5,y1=h*81/100;
        const double ceiling=mode?4:3, floor=mode?-16:0;
        const double maxHz=std::min(20000.,rate*0.5);
        const double range=std::log(maxHz/20);
        const auto y=[&](double db){return y0+int((y1-y0)*(ceiling-db)/(ceiling-floor));};
        for(int db=int(floor);db<=int(ceiling);db+=mode?4:1){
            int row=y(db);
            line(x0,row,x1,row,db==0?muted:grid);
            wchar_t text[16];
            swprintf_s(text,L"%d",db);
            label(x0-w/90,row-h/21,text,muted,TA_RIGHT);
        }
        for(int f:{20,50,100,200,500,1000,2000,5000,10000,20000}){
            if(f>maxHz)break;
            int x=x0+int((x1-x0)*std::log(f/20.)/range);
            line(x,y0,x,y1,grid);
            wchar_t text[16];
            if(f>=1000)swprintf_s(text,L"%dk",f/1000);
            else swprintf_s(text,L"%d",f);
            label(x,y1+h/25,text,muted);
        }
        label(x0,h/40,mode?L"Estimated":L"Left",mode?muted:gold,TA_LEFT);
        label(x0+w/6,h/40,mode?L"EQ":L"Right",mode?gold:aqua,TA_LEFT);
        if(mode)label(x0+w/4,h/40,L"Estimated + EQ",aqua,TA_LEFT);
        if(!valid)label(x1,h/40,L"Last valid layout",gold,TA_RIGHT);
        else if(!mode)label(x1,h/40,L"Matching curves overlap",muted,TA_RIGHT);
        const int saved=SaveDC(dc);
        IntersectClipRect(dc,x0,y0-1,x1+1,y1+2);
        for(int curve=0;curve<(mode?3:2);++curve){
            POINT pts[513];
            const int ch=mode?mode-1:curve;
            for(int i=0;i<=512;++i){
                const double f=20*std::exp(range*i/512.);
                double gain=eq.gainDb(f,ch);
                if(mode && curve!=1)
                    gain=model.relativeDb(f,ch)+(curve==2?gain:0);
                pts[i]={x0+(x1-x0)*i/512,y(gain)};
            }
            stroke(pts,513,mode && !curve?muted:curve==(mode?1:0)?gold:aqua,std::max(2,w/420));
        }
        RestoreDC(dc,saved);
    }
public:
    void draw(const DRAWITEMSTRUCT& item,const SpeakerLayout& p,double rate,int mode,bool valid){
        w=item.rcItem.right;h=item.rcItem.bottom;
        if(w<=0||h<=0)return;
        dc=CreateCompatibleDC(item.hDC);
        if(!dc)return;
        auto bmp=CreateCompatibleBitmap(item.hDC,w,h);
        if(!bmp){DeleteDC(dc);return;}
        auto prev=SelectObject(dc,bmp);
        auto font=SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(item.hwndItem,WM_GETFONT,0,0)));
        SetBkMode(dc,TRANSPARENT);
        SetDCBrushColor(dc,RGB(15,29,44));
        FillRect(dc,&item.rcItem,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        if(item.CtlID==ID_LAYOUT)plan(p,valid);
        else graph(p,rate,mode,valid);
        BitBlt(item.hDC,0,0,w,h,dc,0,0,SRCCOPY);
        SelectObject(dc,font);
        SelectObject(dc,prev);
        DeleteObject(bmp);
        DeleteDC(dc);
    }
};
