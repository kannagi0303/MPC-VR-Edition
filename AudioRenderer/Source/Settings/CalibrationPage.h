#pragma once
#include "CalibrationDialog.h"

constexpr CLSID PageId={0xe564c26a,0xd419,0x4773,{0x93,0xb7,0x8d,0x6d,0x16,0x51,0xd1,0xe6}};

class CalibrationPage final : public IPropertyPage {
    LONG refs=1;
    CalibrationDialog ui;
public:
    CalibrationPage(){InterlockedIncrement(&liveLocks);}
    ~CalibrationPage(){Deactivate();}
    STDMETHODIMP QueryInterface(REFIID iid,void** out) override{
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid!=IID_IUnknown && iid!=IID_IPropertyPage)return E_NOINTERFACE;
        *out=static_cast<IPropertyPage*>(this);
        AddRef();return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
    STDMETHODIMP_(ULONG) Release() override{
        const auto n=InterlockedDecrement(&refs);
        if(!n){delete this;InterlockedDecrement(&liveLocks);}
        return n;
    }
    STDMETHODIMP SetPageSite(IPropertyPageSite* site) override{
        if(site && ui.site)return E_UNEXPECTED;
        ui.site=site;return S_OK;
    }
    STDMETHODIMP SetObjects(ULONG count,IUnknown** objects) override{
        if(!count){ui.target.Reset();return S_OK;}
        if(count!=1 || !objects || !objects[0])return E_INVALIDARG;
        ui.target.Reset();
        const HRESULT hr=objects[0]->QueryInterface(IID_PPV_ARGS(&ui.target));
        if(SUCCEEDED(hr))ui.load();
        return hr;
    }
    STDMETHODIMP GetPageInfo(PROPPAGEINFO* info) override{
        if(!info)return E_POINTER;
        if(!initAudioControls())return E_FAIL;
        *info={};
        info->cb=sizeof(*info);
        constexpr wchar_t title[]=L"Audio settings";
        info->pszTitle=static_cast<LPWSTR>(CoTaskMemAlloc(sizeof(title)));
        if(!info->pszTitle)return E_OUTOFMEMORY;
        memcpy(info->pszTitle,title,sizeof(title));
        // Size the resource using the actual dialog font at the host DPI.
        auto temp=CreateDialogParamW(calibrationModule(),MAKEINTRESOURCEW(ID_PAGE),GetDesktopWindow(),nullptr,0);
        if(!temp){
            CoTaskMemFree(info->pszTitle);info->pszTitle=nullptr;
            return E_FAIL;
        }
        RECT r{};
        GetWindowRect(temp,&r);
        DestroyWindow(temp);
        info->size={r.right-r.left,r.bottom-r.top};
        return S_OK;
    }
    STDMETHODIMP Activate(HWND parent,LPCRECT rect,BOOL) override{
        if(!rect || !parent)return E_INVALIDARG;
        if(ui.host)return E_UNEXPECTED;
        if(!initAudioControls())return E_FAIL;
        if(!CreateDialogParamW(calibrationModule(),MAKEINTRESOURCEW(ID_PAGE),parent,
             CalibrationDialog::hostProc,reinterpret_cast<LPARAM>(&ui)))return E_FAIL;
        Move(rect);
        return Show(SW_SHOW);
    }
    STDMETHODIMP Deactivate() override{
        if(ui.host)DestroyWindow(ui.host);
        return S_OK;
    }
    STDMETHODIMP Show(UINT cmd) override{
        if(!ui.host)return E_UNEXPECTED;
        ShowWindow(ui.host,cmd);
        if(cmd!=SW_HIDE)ui.requestRepaint();
        return S_OK;
    }
    STDMETHODIMP Move(LPCRECT r) override{
        if(!r || !ui.host)return E_INVALIDARG;
        return MoveWindow(ui.host,r->left,r->top,r->right-r->left,r->bottom-r->top,TRUE)?S_OK:E_FAIL;
    }
    STDMETHODIMP IsPageDirty() override{return ui.dirty?S_OK:S_FALSE;}
    STDMETHODIMP Apply() override{
        const HRESULT hr=ui.dirty?ui.apply():S_OK;
        ui.requestRepaint();
        return hr;
    }
    STDMETHODIMP Help(LPCOLESTR) override{return E_NOTIMPL;}
    STDMETHODIMP TranslateAccelerator(MSG* msg) override{
        return ui.host && msg && msg->message>=WM_KEYFIRST && msg->message<=WM_KEYLAST &&
            IsDialogMessageW(ui.host,msg)?S_OK:S_FALSE;
    }
};
