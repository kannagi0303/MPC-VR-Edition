#pragma once
#include "CalibrationIds.h"
#include "CalibrationPlot.h"
#include "EnhancementPanel.h"
#include "CalibrationCommit.h"
#include "../Calibration/PlacementLimits.h"
#include <ocidl.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;
inline HINSTANCE calibrationModule(){return reinterpret_cast<HINSTANCE>(&__ImageBase);}

struct __declspec(uuid("6B35DE7A-A247-46CF-A826-E830787C651A")) ICalibration : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SeparationStatus(StemStatus*)=0;
    virtual HRESULT STDMETHODCALLTYPE Snapshot(PlaybackSettings*,double*)=0;
    virtual HRESULT STDMETHODCALLTYPE UpdateLayout(const PlaybackSettings*)=0;
};

class CalibrationDialog {
    static constexpr UINT repaintPage=WM_APP+1;
    SpeakerLayout values;
    SpeakerLayout lastValid;
    int lastMeasurement=-1;
    EnhancementPanel effects;
    int section=0;
    int index=0,mode=0;
    bool filling=false,valid=true;
    bool calibrationEnabled=CalibrationStore::defaultEnabled,loaded=false;
    CalibrationPageSync::Snapshot baseline;
    HWND item(int id) const {return GetDlgItem(window,id);}
    SpeakerLayout original;
    static void format(int id,double value,wchar_t (&buf)[48]){
        if(id==ID_LDIST || id==ID_RDIST)swprintf_s(buf,L"%.4f",value);
        else swprintf_s(buf,L"%.10g",value);
    }
    void showValue(int id,double value){
        wchar_t buf[48];
        format(id,value,buf);
        SetDlgItemTextW(window,id,buf);
    }
    bool read(int id,double& value){
        wchar_t buf[48];
        GetDlgItemTextW(window,id,buf,48);
        for(auto& c:buf)if(c==L',')c=L'.';
        wchar_t* end=nullptr;
        double number=wcstod(buf,&end);
        if(end==buf || *end || !std::isfinite(number))return false;
        value=number;
        return true;
    }
    bool readField(int id,double initial,double& out){
        wchar_t text[48],shown[48];
        GetDlgItemTextW(window,id,text,48);
        format(id,initial,shown);
        if(lstrcmpW(text,shown)==0){out=initial;return true;}
        return read(id,out);
    }
    bool checked(int id) const {return IsDlgButtonChecked(window,id)==BST_CHECKED;}
    void advanced(){
        const bool show=checked(ID_ADVANCED);
        for(int id:{ID_HEIGHT_LABEL,ID_HEIGHT,ID_EAR_LABEL,ID_EAR})
            ShowWindow(item(id),show?SW_SHOWNA:SW_HIDE);
        ShowWindow(item(ID_ADV_HINT),show?SW_HIDE:SW_SHOWNA);
    }
    void mirror(){
        const bool link=checked(ID_LINK);
        filling=true;
        for(int id:{ID_RDIST,ID_RIGHT}){
            EnableWindow(item(id),!link);
            if(link){
                wchar_t buf[48];
                GetDlgItemTextW(window,id-1,buf,48);
                SetDlgItemTextW(window,id,buf);
            }
        }
        filling=false;
    }
    void list(){
        auto box=item(ID_DRIVERS);
        const auto top=SendMessageW(box,LB_GETTOPINDEX,0,0);
        SendMessageW(box,WM_SETREDRAW,FALSE,0);
        SendMessageW(box,LB_RESETCONTENT,0,0);
        for(DWORD i=0;i<values.count;++i){
            wchar_t buf[64];
            swprintf_s(buf,L"  #%lu      %.8g cm",i+1,values.diameter[i]);
            SendMessageW(box,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(buf));
        }
        SendMessageW(box,LB_SETTOPINDEX,top,0);
        SendMessageW(box,LB_SETCURSEL,index,0);
        SendMessageW(box,WM_SETREDRAW,TRUE,0);
        InvalidateRect(box,nullptr,TRUE);
    }
    void select(int i){
        index=i;
        filling=true;
        showValue(ID_DIAMETER,values.diameter[index]);
        filling=false;
    }
    bool measurements(PlacementLimits::Measurements& t){
        using namespace PlacementLimits;
        if(!readField(ID_SPACING,2*original.lateral(),t[Spacing]) ||
           !readField(ID_LDIST,original.earDistance(0),t[Left]) ||
           !readField(ID_EAR,original.earHeight,t[Ear]))return false;
        if(checked(ID_LINK))t[Right]=t[Left];
        else if(!readField(ID_RDIST,original.earDistance(1),t[Right]))return false;
        return true;
    }
    void refresh(){
        PlacementLimits::Labels hints{};
        if(valid)lastValid=values;
        else {
            PlacementLimits::Measurements t{};
            if(measurements(t))hints=PlacementLimits::suggest(original,t,checked(ID_LINK),lastMeasurement);
        }
        for(int i=0;i<3;++i)SetDlgItemTextW(window,ID_SPACING_HINT+i,hints.text[i]);
        EnableWindow(item(ID_REMOVE),values.count>1);
        EnableWindow(item(ID_ADD),valid && values.count<SpeakerLayout::capacity);
        if(auto save=GetDlgItem(host,IDOK))EnableWindow(save,valid);
        wchar_t msg[200];
        swprintf_s(msg,L"Cabinet %.1f cm\r\nEar offset %+.1f cm",values.height,values.earHeight);
        SetDlgItemTextW(window,ID_ADV_HINT,msg);
        if(valid && !calibrationEnabled)wcscpy_s(msg,L"Calibration off. The placement and response are shown for reference only.");
        else if(valid)swprintf_s(msg,L"%.0f Hz    /    Front %.2f cm    /    Seat %+.2f cm (right +)    /    Model estimate",
            rate,values.forward(),values.offset);
        else wcscpy_s(msg,L"Showing the last valid layout. Check distances, ear offset, height, toe-in and driver sizes.");
        SetDlgItemTextW(window,ID_STATUS,msg);
        InvalidateRect(item(ID_LAYOUT),nullptr,FALSE);
        InvalidateRect(item(ID_GRAPH),nullptr,FALSE);
    }
    void populate(){
        filling=true;
        lastMeasurement=-1;
        original=values;
        const auto& p=original;
        CheckDlgButton(window,ID_CALIBRATION_ENABLED,calibrationEnabled?BST_CHECKED:BST_UNCHECKED);
        showValue(ID_SPACING,2*p.lateral());
        showValue(ID_LDIST,p.earDistance(0));
        showValue(ID_RDIST,p.earDistance(1));
        showValue(ID_HEIGHT,p.height);
        showValue(ID_EAR,p.earHeight);
        showValue(ID_LEFT,p.toe[0]);
        showValue(ID_RIGHT,p.toe[1]);
        CheckDlgButton(window,ID_LINK,p.offset==0 && p.toe[0]==p.toe[1]?BST_CHECKED:BST_UNCHECKED);
        CheckDlgButton(window,ID_ADVANCED,p.height!=66 || p.earHeight!=0?BST_CHECKED:BST_UNCHECKED);
        advanced();
        mirror();
        index=0;
        list();
        select(0);
        valid=values.valid();
        refresh();
    }
    bool checkFields(){
        PlacementLimits::Measurements t{};
        double height,yawL,yawR;
        if(!measurements(t) ||
           !readField(ID_LEFT,original.toe[0],yawL) ||
           !readField(ID_HEIGHT,original.height,height))return false;
        if(checked(ID_LINK))yawR=yawL;
        else if(!readField(ID_RIGHT,original.toe[1],yawR))return false;
        auto next=original;
        next.count=values.count;
        std::copy_n(values.diameter,SpeakerLayout::capacity,next.diameter);
        next.height=height;
        next.toe[0]=yawL;
        next.toe[1]=yawR;
        if(!next.setTriangle(t[0],t[1],t[2],t[3]) || !next.valid())return false;
        values=next;
        return true;
    }
    void change(bool updateList){
        bool ok=checkFields();
        auto& p=values;
        double d=0;
        if(readField(ID_DIAMETER,p.diameter[index],d) && d>=0.1 && d<=150){
            p.diameter[index]=d;
            if(updateList)list();
        }else ok=false;
        valid=ok && p.valid();
        dirty=true;
        refresh();
        if(site)site->OnStatusChange(PROPPAGESTATUS_DIRTY);
    }
    void command(int id,int event){
        if(filling)return;
        if(event==EN_CHANGE && ((id>=ID_SPACING && id<=ID_RIGHT)||id==ID_DIAMETER)){
            // mirror() also sends EN_CHANGE. Only user edits reach here.
            if(id>=ID_SPACING && id<=ID_RDIST)lastMeasurement=id-ID_SPACING;
            else if(id==ID_EAR)lastMeasurement=PlacementLimits::Ear;
            if((id==ID_LDIST || id==ID_LEFT) && checked(ID_LINK))mirror();
            change(id==ID_DIAMETER);
        }else if(id==ID_CALIBRATION_ENABLED && event==BN_CLICKED){
            calibrationEnabled=checked(id);
            dirty=true;
            refresh();
            if(site)site->OnStatusChange(PROPPAGESTATUS_DIRTY);
        }else if(id==ID_LINK && event==BN_CLICKED){
            lastMeasurement=-1;
            mirror();change(false);
        }else if(id==ID_ADVANCED && event==BN_CLICKED){
            if(!checked(ID_ADVANCED) && !checkFields())CheckDlgButton(window,ID_ADVANCED,BST_CHECKED);
            advanced();requestRepaint();
        }else if(id==ID_DRIVERS && event==LBN_SELCHANGE){
            const int i=int(SendMessageW(item(id),LB_GETCURSEL,0,0));
            if(i>=0 && i<int(values.count)){select(i);valid=checkFields();refresh();}
        }else if(id==ID_MODE && event==CBN_SELCHANGE){
            mode=std::clamp(int(SendMessageW(item(id),CB_GETCURSEL,0,0)),0,2);
            refresh();
        }else if(id==ID_DEFAULT){
            calibrationEnabled=CalibrationStore::defaultEnabled;
            values={};populate();change(false);
        }else if(id==ID_ADD && valid && values.count<SpeakerLayout::capacity){
            const int next=int(values.count++);
            values.diameter[next]=values.diameter[index];
            select(next);change(true);
            SetFocus(item(ID_DIAMETER));SendMessageW(item(ID_DIAMETER),EM_SETSEL,0,-1);
        }else if(id==ID_REMOVE && values.count>1){
            for(int i=index;i+1<int(values.count);++i)values.diameter[i]=values.diameter[i+1];
            values.diameter[--values.count]=0;
            select(std::min(index,int(values.count)-1));change(true);
        }
    }
    void init(){
        filling=true;
        for(int id=ID_SPACING;id<=ID_RIGHT;++id)SendMessageW(item(id),EM_SETLIMITTEXT,12,0);
        SendMessageW(item(ID_DIAMETER),EM_SETLIMITTEXT,12,0);
        for(auto text:{L"EQ compensation    /    L + R",L"Model + EQ    /    Left",L"Model + EQ    /    Right"})
            SendMessageW(item(ID_MODE),CB_ADDSTRING,0,reinterpret_cast<LPARAM>(text));
        SendMessageW(item(ID_MODE),CB_SETCURSEL,mode,0);
        populate();
    }
public:
    void requestRepaint() const {
        // Let the property sheet finish processing Apply before painting children.
        if(host)PostMessageW(host,repaintPage,0,0);
    }
    HWND host=nullptr;
    HWND window=nullptr;
    double rate=48000;
    bool dirty=false;
    ComPtr<ICalibration> target;
    ComPtr<IPropertyPageSite> site;
    CalibrationPageSync::Snapshot draft() const {
        auto edit=baseline;
        auto& data=edit.settings.playback;
        data.layout=values;
        data.source=effects.source;
        data.effects=effects.values;
        data.setFullBand(effects.fullBand);
        data.separation=effects.separation;
        edit.enabled=calibrationEnabled;
        edit.settings.stereoRoom=effects.stereoRoom;
        edit.settings.surround=effects.surroundMode;
        return edit;
    }
    void display(const CalibrationPageSync::Snapshot& saved,const CalibrationPageSync::Snapshot& edit){
        baseline=saved;
        loaded=true;
        const auto& data=edit.settings.playback;
        const bool geometryChanged=memcmp(&values,&data.layout,sizeof(values))!=0;
        values=data.layout;
        calibrationEnabled=edit.enabled;
        effects.source=data.source;
        effects.values=data.effects;
        effects.fullBand=data.fullBand();
        effects.separation=data.separation;
        effects.surroundMode=edit.settings.surround;
        effects.stereoRoom=edit.settings.stereoRoom;
        effects.populate();
        if(!window)return;
        if(geometryChanged){
            const int selected=std::min(index,int(values.count)-1);
            populate();
            SendMessageW(item(ID_DRIVERS),LB_SETCURSEL,selected,0);
            select(selected);
        }else{
            CheckDlgButton(window,ID_CALIBRATION_ENABLED,calibrationEnabled?BST_CHECKED:BST_UNCHECKED);
            refresh();
        }
    }
    void load(){
        PlaybackSettings unused;
        if(target)target->Snapshot(&unused,&rate);
        CalibrationPageSync::Snapshot saved;
        loaded=CalibrationPageSync::read(saved);
        if(loaded)display(saved,saved);
        dirty=false;
    }
    void sync(){
        if(!IsWindowVisible(host) || !valid || filling || GetCapture())return;
        if(loaded && baseline.revision==CalibrationStore::revision())return;
        if(HWND focus=GetFocus(); focus && IsChild(host,focus)){
            const auto id=GetDlgCtrlID(focus);
            if(dirty && (id==ID_DIAMETER || (id>=ID_SPACING && id<=ID_RIGHT)))return;
            if((id==ID_STEREO_ROOM || id==ID_SURROUND_MODE) &&
                SendMessageW(focus,CB_GETDROPPEDSTATE,0,0))return;
        }
        CalibrationPageSync::Snapshot saved,merged;
        if(!CalibrationPageSync::read(saved))return;
        if(!dirty)display(saved,saved);
        else if(loaded && CalibrationPageSync::merge(baseline,draft(),saved,merged)==CalibrationPageSync::Result::Merged)
            display(saved,merged);
    }
    HRESULT apply(){
        if(!valid)return E_INVALIDARG;
        if(!dirty)return S_OK;
        CalibrationPageSync::Snapshot saved,next;
        if(!loaded || !CalibrationPageSync::read(saved)){
            MessageBoxW(host,L"Audio settings are changing. Reopen this page.",L"Audio settings",MB_ICONWARNING);
            return E_FAIL;
        }
        const auto edit=draft();
        auto result=CalibrationPageSync::merge(baseline,edit,saved,next);
        if(result==CalibrationPageSync::Result::Conflict){
            if(MessageBoxW(host,L"Some settings also changed in another window. Use this page's edits for the conflicting settings?",
                L"Audio settings",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES)return E_ABORT;
            result=CalibrationPageSync::merge(baseline,edit,saved,next,true);
        }
        if(result!=CalibrationPageSync::Result::Merged){
            MessageBoxW(host,L"These changes do not fit the new speaker layout. Check the distances or reopen the page.",
                        L"Audio settings",MB_ICONWARNING);
            return E_INVALIDARG;
        }
        HRESULT hr=CalibrationPageSync::commit(saved,next);
        if(SUCCEEDED(hr) && target)hr=target->UpdateLayout(&next.settings.playback);
        if(FAILED(hr)){
            MessageBoxW(host,L"Could not save audio settings.",L"Audio settings",MB_ICONERROR);
            return hr;
        }
        display(next,next);
        dirty=false;
        return S_OK;
    }
    void selectTab(){
        HWND active=section==1?window:effects.window;
        HWND previous=section==1?effects.window:window;
        ShowWindow(previous,SW_HIDE);
        ShowWindow(active,SW_SHOWNA);
        RedrawWindow(active,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN|RDW_UPDATENOW);
        requestRepaint();
    }
    bool createPages(){
        HWND tabs=GetDlgItem(host,ID_TABS);
        wchar_t calibration[]=L"Speaker Calibration",enhancement[]=L"Audio Settings";
        TCITEMW tab{};
        tab.mask=TCIF_TEXT;
        tab.pszText=enhancement;
        if(TabCtrl_InsertItem(tabs,0,&tab)<0)return false;
        tab.pszText=calibration;
        if(TabCtrl_InsertItem(tabs,1,&tab)<0)return false;
        TabCtrl_SetCurSel(tabs,section);
        RECT pos{0,22,450,328};
        MapDialogRect(host,&pos);
        for(int id:{ID_CALIBRATION,ID_ENHANCEMENT}){
            HWND child=CreateDialogParamW(calibrationModule(),MAKEINTRESOURCEW(id),host,
                id==ID_CALIBRATION?proc:effectProc,reinterpret_cast<LPARAM>(this));
            if(!child)return false;
            MoveWindow(child,0,pos.top,pos.right,pos.bottom-pos.top,FALSE);
        }
        selectTab();
        return true;
    }
    static INT_PTR CALLBACK hostProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<CalibrationDialog*>(GetWindowLongPtrW(hwnd,DWLP_USER));
        if(msg==WM_INITDIALOG){
            self=reinterpret_cast<CalibrationDialog*>(lp);
            SetWindowLongPtrW(hwnd,DWLP_USER,lp);
            self->host=hwnd;
            if(!self->createPages()){
                if(GetDlgItem(hwnd,IDOK))EndDialog(hwnd,-1);
                else DestroyWindow(hwnd);
                return FALSE;
            }
            SetTimer(hwnd,78,500,nullptr);
            return TRUE;
        }
        if(!self)return FALSE;
        if(msg==WM_NOTIFY && wp==ID_TABS){
            const auto& h=*reinterpret_cast<NMHDR*>(lp);
            if(h.code==TCN_SELCHANGING && !self->valid){
                SetWindowLongPtrW(hwnd,DWLP_MSGRESULT,TRUE);
                return TRUE;
            }
            if(h.code==TCN_SELCHANGE){
                self->section=TabCtrl_GetCurSel(h.hwndFrom);
                self->selectTab();
                return TRUE;
            }
        }
        if(msg==WM_COMMAND && GetDlgItem(hwnd,IDOK)){
            if(LOWORD(wp)==IDOK){
                if(SUCCEEDED(self->apply()))EndDialog(hwnd,IDOK);
                return TRUE;
            }
            if(LOWORD(wp)==IDCANCEL){EndDialog(hwnd,IDCANCEL);return TRUE;}
        }
        if(msg==WM_TIMER && wp==78){self->sync();return TRUE;}
        if(msg==WM_NCDESTROY){KillTimer(hwnd,78);self->host=nullptr;}
        // Some property hosts repaint their background again after Apply returns.
        if(msg==repaintPage)SetTimer(hwnd,77,80,nullptr);
        else if(msg==WM_TIMER && wp==77)KillTimer(hwnd,77);
        else return FALSE;
        if(IsWindowVisible(hwnd))
            RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|
                         RDW_FRAME|RDW_ALLCHILDREN|RDW_UPDATENOW);
        return TRUE;
    }
    static INT_PTR CALLBACK effectProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<CalibrationDialog*>(GetWindowLongPtrW(hwnd,DWLP_USER));
        if(msg==WM_INITDIALOG){
            self=reinterpret_cast<CalibrationDialog*>(lp);
            SetWindowLongPtrW(hwnd,DWLP_USER,lp);
            self->effects.window=hwnd;
            self->effects.populate();
            return TRUE;
        }
        if(!self)return FALSE;
        if(msg==WM_NCDESTROY){self->effects.window=nullptr;return FALSE;}
        if(msg==WM_DRAWITEM && wp==ID_ROUTING){
            drawAudioRoutes(*reinterpret_cast<DRAWITEMSTRUCT*>(lp),self->effects.stereoIndex(),self->effects.multiIndex());
            return TRUE;
        }
        if(!self->effects.edit(msg,wp,lp))return FALSE;
        self->dirty=true;
        if(self->site)self->site->OnStatusChange(PROPPAGESTATUS_DIRTY);
        return TRUE;
    }
    static INT_PTR CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<CalibrationDialog*>(GetWindowLongPtrW(hwnd,DWLP_USER));
        if(msg==WM_INITDIALOG){
            self=reinterpret_cast<CalibrationDialog*>(lp);
            SetWindowLongPtrW(hwnd,DWLP_USER,lp);
            self->window=hwnd;
            self->init();
            return TRUE;
        }
        if(!self)return FALSE;
        if(msg==WM_COMMAND){self->command(LOWORD(wp),HIWORD(wp));return TRUE;}
        if(msg==WM_CTLCOLORSTATIC){
            const int id=GetDlgCtrlID(reinterpret_cast<HWND>(lp));
            if(id>=ID_SPACING_HINT && id<=ID_RDIST_HINT){
                const auto dc=reinterpret_cast<HDC>(wp);
                const auto brush=DefWindowProcW(hwnd,msg,wp,lp);
                const auto bg=GetBkColor(dc);
                const bool dark=GetRValue(bg)+2*GetGValue(bg)+GetBValue(bg)<512;
                SetTextColor(dc,dark?RGB(255,130,120):RGB(170,45,35));
                return brush;
            }
        }
        if(msg==WM_DRAWITEM && (wp==ID_GRAPH || wp==ID_LAYOUT)){
            CalibrationPlot{}.draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lp),self->lastValid,
                self->rate,self->mode,self->valid);
            return TRUE;
        }
        if(msg==WM_NCDESTROY)self->window=nullptr;
        return FALSE;
    }
};
