// SPDX-License-Identifier: GPL-3.0-or-later
// Actual DX11 corner notice methods, with CPU-only renderer stand-ins.
#include "../../../Source/Edition/FeatureOsd.h"
#include "../../../Source/Mfg/AutoCadence.h"
#include "../../../Source/Mfg/DisplayCadence.h"
#undef NDEBUG
#include <cassert>
#include <atomic>
#include <mutex>
#include <vector>
#include <iostream>
namespace mfg { inline constexpr unsigned MaxMultiplier=6; }
namespace {
using LONG=long;using D3DCOLOR=uint32_t;using HRESULT=long;using UINT=unsigned;using ULONGLONG=uint64_t;
constexpr HRESULT S_OK=0,S_FALSE=1,E_FAIL=-1;
constexpr bool SUCCEEDED(HRESULT h){return h>=0;} constexpr bool FAILED(HRESULT h){return h<0;}
constexpr int State_Running=1,State_Paused=2,SUPERRES_Disable=0,SUPERRES_DLSS_SR=6,PCIV_NVIDIA=0x10de;
constexpr int DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709=0;
constexpr int64_t INVALID_TIME=-1,UNITS=10000000;
uint64_t tick=0; uint64_t GetTickCount64(){return tick;}
struct SIZE {LONG cx=0,cy=0;};
struct Rect { LONG w=1280,h=720; LONG Width()const{return w;} LONG Height()const{return h;} };
struct ID3D11Texture2D {};
struct Filter {
    int m_filterState=State_Running;bool m_bFlushing=false;
    std::atomic<unsigned> m_featureOsdRun{1},m_featureStatusPlaybackRun{1};
    std::atomic<int> m_videoEnhancement{0},m_adaptiveTone{0},m_memoryColor{0},m_skinTone{0};
};
struct Mfg {bool flow=false;bool FlowOnly()const{return flow;}bool fail=false;unsigned cap=4;bool Failed()const{return fail;}unsigned MaxAvailableMultiplier()const{return cap;}};
struct CDX11VideoProcessor {
    bool m_pDevice=true;
    Filter filter;Filter* m_pFilter=&filter;
    std::atomic<unsigned> m_badgePosition{1},m_mfgMultiplier{7};
    std::mutex m_featureStatusMutex;
    edition::osd::Sequence m_badgeSequence;
    struct Audio { unsigned mode=0; unsigned poll() const { return mode; } } m_audioBadgeReader;
    unsigned m_featureStatusOsdRun=~0u,m_markPlaybackRun=0;
    unsigned m_osdReplay=0,m_startupMarkRun=~0u,request=0;
    unsigned ReadOsdReplay(){unsigned r=request;request=0;return r;}
    uint64_t m_markTick=0,m_markTime=0;
    struct Backdrop{unsigned width=0;}m_badgeBackdrop;
    int m_iVPSuperRes=SUPERRES_DLSS_SR,m_VendorId=PCIV_NVIDIA,m_currentSwapChainColorSpace=0;
    bool m_bVPUseRTXVideoHDR=false,m_pPSHalfOUtoInterlace=false,m_jvrFlatView=false,m_bVPUseSuperRes=false;
    Rect m_srcRect,dst{3840,2160};
    Rect ProcessingSourceRect(bool){return m_srcRect;}
    Rect ProcessingRect(){return dst;}
    bool CanDlssSRUpscale(Rect,Rect,bool){return m_iVPSuperRes==SUPERRES_DLSS_SR && !hdr;}
    Mfg m_mfg;int64_t m_rtAvgTimePerFrame=333667;double m_dRefreshPeriodMs=1000.0/60;
    bool hdr=false,bypass=false;bool SourceIsHDR(){return hdr;}bool CanProjectJvr(){return m_jvrFlatView;}bool MfgSourceMeetsDisplayRate(){return bypass;}
    edition::osd::Page page;
    LONG DrawStartupMark(ID3D11Texture2D*,unsigned,uint64_t now){return now<5000?80:0;}
    LONG DrawMark(ID3D11Texture2D*,uint64_t,const edition::osd::Page* p){page=*p;return 100;}
    void PlanPlaybackBadges();LONG DrawFeatureStatus(ID3D11Texture2D*);
};
#include "FeatureOsdDraw.generated.inc"
void Exercise() {
    using namespace edition::osd;
    CDX11VideoProcessor p;ID3D11Texture2D target;
    auto at=[&](uint64_t now){tick=now;return p.DrawFeatureStatus(&target);};
    p.filter.m_memoryColor=50;p.filter.m_adaptiveTone=50;
    p.filter.m_videoEnhancement=50;p.filter.m_skinTone=50;
    p.m_mfg.cap=1; // runtime hasn't reported a limit yet
    assert(at(100)==80 && at(4999)==80);
    assert(at(5000)==100 && p.page.first.kind==Kind::Sr && p.page.second.kind==Kind::Mfg);
    assert(p.page.second.sourceFps==30 && p.page.second.target==60 && p.page.third.kind==Kind::Tone);
    p.m_dRefreshPeriodMs=1000./144;
    p.m_mfg.flow=true;
    p.m_badgePosition=4;
    assert(at(8699)==100 && p.page.second.target==60 && p.page.corner==4);
    assert(at(8700)==100 && p.page.first.kind==Kind::Memory && p.page.second.kind==Kind::Color &&
        p.page.third.kind==Kind::Skin);
    p.filter.m_filterState=State_Paused;
    assert(at(8800)==100 && p.page.start==8700);
    ++p.filter.m_featureStatusPlaybackRun;
    p.filter.m_filterState=State_Running;
    assert(at(8900)==100 && p.page.start==8700);
    assert(!at(12600));
    p.m_jvrFlatView=true;
    assert(!at(13000)); // no late activation
    ++p.filter.m_featureOsdRun;
    assert(at(14000)==100 && p.page.second.kind==Kind::Flow && p.page.second.target==144);
    p.m_badgePosition=0;
    assert(!at(14200));
    p.m_badgePosition=1;
    assert(!at(14300));
    ++p.filter.m_featureOsdRun;
    p.bypass=true;p.hdr=true;
    assert(at(15000)==100 && p.page.first.kind==Kind::Flat && p.page.Count()==1);
    p.m_jvrFlatView=false;p.hdr=false;p.dst=p.m_srcRect;
    ++p.filter.m_featureOsdRun;
    assert(at(20000)==100 && p.page.first.kind==Kind::Dlaa);
    p.m_iVPSuperRes=1;p.m_bVPUseSuperRes=true;p.dst={1920,1080};
    ++p.filter.m_featureOsdRun;
    assert(at(25000)==100 && p.page.first.kind==Kind::Vsr);
    ++p.filter.m_featureOsdRun;p.m_badgePosition=0;
    assert(!at(30000));p.m_badgePosition=2;assert(!at(30001));
    p.request=16|3;assert(at(31000)==100 && p.page.corner==3);// VSR + four color badges span two pages.
    assert(at(35000)==100 && p.page.corner==3 && p.page.start==34700);
    assert(!at(38400) && !at(38500));
    p.request=16|2;assert(at(38600)==100 && p.page.corner==2);
    // No video effects. One audio card per run, even if the route changes.
    p.m_bVPUseSuperRes=false;p.hdr=true;p.m_audioBadgeReader.mode=4;
    ++p.filter.m_featureOsdRun;
    assert(at(40000)==100 && p.page.Count()==1 && p.page.first.kind==Kind::Audio && p.page.first.audioMode==4);
    p.m_audioBadgeReader.mode=1;
    assert(at(40500)==100 && p.page.first.audioMode==4 && !at(43700));
    // No AR: do not resurrect a completed cycle.
    p.m_audioBadgeReader.mode=0;
    ++p.filter.m_featureOsdRun;
    assert(!at(45000) && !at(48700));
    p.m_audioBadgeReader.mode=2;
    assert(!at(48900));
    // Late audio can join only the next page, never resize an active card.
    p.m_audioBadgeReader.mode=0;p.m_jvrFlatView=true;
    ++p.filter.m_featureOsdRun;
    assert(at(50000)==100 && p.page.Count()==1 && p.page.first.kind==Kind::Flat);
    p.m_audioBadgeReader.mode=3;
    assert(at(50500)==100 && p.page.Count()==1 && p.page.first.kind==Kind::Flat);
    assert(at(53700)==100 && p.page.Count()==1 && p.page.first.kind==Kind::Audio && p.page.first.audioMode==3);
    assert(!at(57400));
    std::cout<<"PASS FeatureOsdDraw: prediction, timing, corners, logo, pause, off and no replay\n";
}
}
void TestFeatureOsdDraw(){Exercise();}
#ifdef FEATURE_OSD_DRAW_STANDALONE
int main(){TestFeatureOsdDraw();}
#endif
