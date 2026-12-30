#pragma once
#include <commctrl.h>
#include "CalibrationIds.h"
#include "AudioRoutes.h"
#include "../Calibration/SpeakerLayout.h"
#pragma comment(lib,"comctl32.lib")

inline bool initAudioControls(){
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_BAR_CLASSES|ICC_TAB_CLASSES};
    return InitCommonControlsEx(&controls)!=FALSE;
}

class EnhancementPanel {
    EffectLevel& level(int id){
        if(id==ID_CINEMA)return values.cinema;
        if(id==ID_VIRTUAL)return values.virtualBass;
        if(id==ID_FULLBAND)return fullBand;
        if(id==ID_SEPARATION)return separation;
        return values.transient;
    }
    void showLevel(int id){
        const auto& effect=level(id);
        wchar_t text[16];
        swprintf_s(text,L"%lu%%",effect.strength);
        SetDlgItemTextW(window,id+2,text);
        EnableWindow(GetDlgItem(window,id+1),effect.enabled!=0);
    }
public:
    EnhancementSettings values;
    EffectLevel fullBand{0,40},separation{1,50};
    DWORD surroundMode=0,stereoRoom=0;
    AudioSource source=AudioSource::Stereo;
    HWND window=nullptr;
    int stereoIndex() const {
        if(source==AudioSource::Binaural)return 3;
        if(stereoRoom==4)return 0;
        if(stereoRoom==5 || (!stereoRoom && surroundMode!=4))return 1;
        return stereoRoom==2?2:-1;
    }
    int multiIndex() const {return surroundMode==17?0:surroundMode==14?1:-1;}
    void redraw(){InvalidateRect(GetDlgItem(window,ID_ROUTING),nullptr,FALSE);}
    void populate(){
        if(!window)return;
        auto box=GetDlgItem(window,ID_SURROUND_MODE);
        if(SendMessageW(box,CB_GETCOUNT,0,0)==0){
            for(auto name:{L"Stereo Downmix",L"Surround"})
                SendMessageW(box,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
        }
        SendMessageW(box,CB_SETCUEBANNER,0,reinterpret_cast<LPARAM>(L"Legacy mode"));
        SendMessageW(box,CB_SETCURSEL,multiIndex(),0);
        const auto stereo=GetDlgItem(window,ID_STEREO_ROOM);
        if(!SendMessageW(stereo,CB_GETCOUNT,0,0)){
            for(auto name:{L"Off",L"Natural",L"Surround",L"Binaural to Speakers"})
                SendMessageW(stereo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
        }
        SendMessageW(stereo,CB_SETCUEBANNER,0,reinterpret_cast<LPARAM>(L"Legacy mode"));
        SendMessageW(stereo,CB_SETCURSEL,stereoIndex(),0);
        redraw();
        for(int id:{ID_CINEMA,ID_VIRTUAL,ID_TRANSIENT,ID_FULLBAND,ID_SEPARATION}){
            const auto& effect=level(id);
            CheckDlgButton(window,id,effect.enabled?BST_CHECKED:BST_UNCHECKED);
            SendDlgItemMessageW(window,id+1,TBM_SETRANGE,TRUE,MAKELPARAM(0,100));
            SendDlgItemMessageW(window,id+1,TBM_SETPOS,TRUE,effect.strength);
            showLevel(id);
        }
    }
    bool edit(UINT msg,WPARAM wp,LPARAM lp){
        if(msg==WM_COMMAND && LOWORD(wp)==ID_STEREO_ROOM && HIWORD(wp)==CBN_SELCHANGE){
            const auto index=SendDlgItemMessageW(window,ID_STEREO_ROOM,CB_GETCURSEL,0,0);
            if(index<0 || index>3)return false;
            source=index==3?AudioSource::Binaural:AudioSource::Stereo;
            stereoRoom=index==0?4:index==2?2:5;
            redraw();
            return true;
        }
        if(msg==WM_COMMAND && LOWORD(wp)==ID_SURROUND_MODE && HIWORD(wp)==CBN_SELCHANGE){
            const auto index=SendDlgItemMessageW(window,ID_SURROUND_MODE,CB_GETCURSEL,0,0);
            if(index<0 || index>1)return false;
            if(!stereoRoom && surroundMode==4)stereoRoom=6;
            surroundMode=index==0?17:14;
            redraw();
            return true;
        }
        if(msg==WM_COMMAND && HIWORD(wp)==BN_CLICKED){
            const int id=LOWORD(wp);
            if(id==ID_DEFAULT){surroundMode=14;stereoRoom=2;source=AudioSource::Stereo;values={};fullBand={0,40};separation={1,50};populate();return true;}
            if(id!=ID_CINEMA && id!=ID_VIRTUAL && id!=ID_TRANSIENT && id!=ID_FULLBAND && id!=ID_SEPARATION)return false;
            level(id).enabled=IsDlgButtonChecked(window,id)==BST_CHECKED?1u:0u;
            showLevel(id);
            return true;
        }
        if(msg==WM_HSCROLL && lp){
            const auto slider=reinterpret_cast<HWND>(lp);
            const int id=GetDlgCtrlID(slider)-1;
            if(id!=ID_CINEMA && id!=ID_VIRTUAL && id!=ID_TRANSIENT && id!=ID_FULLBAND && id!=ID_SEPARATION)return false;
            auto& effect=level(id);
            const DWORD next=static_cast<DWORD>(SendMessageW(slider,TBM_GETPOS,0,0));
            if(effect.strength==next || next>100)return false;
            effect.strength=next;
            showLevel(id);
            return true;
        }
        return false;
    }
};
