#pragma once
#include "AudioInput.h"
#include "../Settings/CalibrationPage.h"

class Pins final : public IEnumPins {
    LONG refs=1;
    ComPtr<IPin> input;
    bool consumed;
public:
    Pins(IPin* pin,bool atEnd=false):input(pin),consumed(atEnd){InterlockedIncrement(&liveLocks);}
    ~Pins(){input.Reset();InterlockedDecrement(&liveLocks);}
    STDMETHODIMP QueryInterface(REFIID id,void** out) override{
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id!=IID_IUnknown&&id!=IID_IEnumPins)return E_NOINTERFACE;
        *out=static_cast<IEnumPins*>(this);AddRef();return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
    STDMETHODIMP_(ULONG) Release() override{auto n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
    STDMETHODIMP Next(ULONG count,IPin** p,ULONG* got) override{
        if(!p||(!got&&count>1))return E_POINTER;
        if(got)*got=0;
        if(!count)return S_OK;
        if(consumed)return S_FALSE;
        input.CopyTo(p);consumed=true;
        if(got)*got=1;
        return count==1?S_OK:S_FALSE;
    }
    STDMETHODIMP Skip(ULONG n) override{
        if(!n)return S_OK;
        const bool ok=n==1&&!consumed;
        consumed=true;
        return ok?S_OK:S_FALSE;
    }
    STDMETHODIMP Reset() override{consumed=false;return S_OK;}
    STDMETHODIMP Clone(IEnumPins** out) override{
        if(!out)return E_POINTER;
        *out=new(std::nothrow) Pins(input.Get(),consumed);
        return *out?S_OK:E_OUTOFMEMORY;
    }
};

class Renderer final : public IBaseFilter, public IAMFilterMiscFlags, public ISpecifyPropertyPages, public ICalibration {
    LONG refs=1;
    ComPtr<IBaseFilter> native;
    Input input{this};
    Renderer(){InterlockedIncrement(&liveLocks);}
public:
    static HRESULT create(REFIID id,void** result){
        auto f=new(std::nothrow) Renderer;
        if(!f)return E_OUTOFMEMORY;
        HRESULT hr=CoCreateInstance(CLSID_DSoundRender,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&f->native));
        if(SUCCEEDED(hr))hr=f->input.init(f->native.Get());
        if(SUCCEEDED(hr))hr=f->QueryInterface(id,result);
        f->Release();
        return hr;
    }
    STDMETHODIMP QueryInterface(REFIID id,void** out) override{
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id==IID_IUnknown||id==IID_IPersist||id==IID_IMediaFilter||id==IID_IBaseFilter)
            *out=static_cast<IBaseFilter*>(this);
        else if(id==IID_IAMFilterMiscFlags)*out=static_cast<IAMFilterMiscFlags*>(this);
        else if(id==IID_ISpecifyPropertyPages)*out=static_cast<ISpecifyPropertyPages*>(this);
        else if(id==__uuidof(ICalibration))*out=static_cast<ICalibration*>(this);
        else if(id==IID_IBasicAudio||id==IID_IReferenceClock||id==IID_IMediaSeeking||
                id==IID_IMediaPosition||id==IID_IQualityControl||id==IID_IAMAudioRendererStats||
                id==IID_IAMClockSlave||id==IID_IDispatch)
            return native->QueryInterface(id,out);
        else return E_NOINTERFACE;
        AddRef();return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
    STDMETHODIMP_(ULONG) Release() override{
        auto n=InterlockedDecrement(&refs);
        if(!n){delete this;InterlockedDecrement(&liveLocks);}
        return n;
    }
    STDMETHODIMP_(ULONG) GetMiscFlags() override{return AM_FILTER_MISC_FLAGS_IS_RENDERER;}
    STDMETHODIMP GetPages(CAUUID* pages) override{
        if(!pages)return E_POINTER;
        pages->cElems=0;
        pages->pElems=static_cast<GUID*>(CoTaskMemAlloc(sizeof(GUID)));
        if(!pages->pElems)return E_OUTOFMEMORY;
        *pages->pElems=PageId;
        pages->cElems=1;
        return S_OK;
    }
    STDMETHODIMP SeparationStatus(StemStatus* status) override{
        if(!status)return E_POINTER;
        *status={}; // Retain the original property page COM slot.
        return S_OK;
    }
    STDMETHODIMP Snapshot(PlaybackSettings* p,double* rate) override{
        if(!p || !rate)return E_POINTER;
        input.snapshot(*p,*rate);
        return S_OK;
    }
    STDMETHODIMP UpdateLayout(const PlaybackSettings* p) override{
        if(!p || !p->valid())return E_INVALIDARG;
        input.calibrate(*p);
        return S_OK;
    }
    // PassId selects our COM factory. MPC-BE 1.9.1 checks the playback
    // renderer identity before its Audio Switcher connects (IsAudioWaveRenderer).
    // Preserve the backend class while keeping our own PCM input pin.
    STDMETHODIMP GetClassID(CLSID* id) override{
        if(!id)return E_POINTER;
        return native->GetClassID(id);
    }
    STDMETHODIMP Stop() override{auto hr=native->Stop();input.reset();return hr;}
    STDMETHODIMP Pause() override{return native->Pause();}
    STDMETHODIMP Run(REFERENCE_TIME t) override{return native->Run(t);}
    STDMETHODIMP GetState(DWORD ms,FILTER_STATE* s) override{return native->GetState(ms,s);}
    STDMETHODIMP SetSyncSource(IReferenceClock* c) override{return native->SetSyncSource(c);}
    STDMETHODIMP GetSyncSource(IReferenceClock** c) override{return native->GetSyncSource(c);}
    STDMETHODIMP EnumPins(IEnumPins** p) override{
        if(!p)return E_POINTER;
        *p=new(std::nothrow) Pins(&input);
        return *p?S_OK:E_OUTOFMEMORY;
    }
    STDMETHODIMP FindPin(LPCWSTR id,IPin** p) override{
        if(!p)return E_POINTER;
        *p=nullptr;
        ComPtr<IPin> original;
        HRESULT hr=native->FindPin(id,&original);
        if(hr==S_OK){*p=&input;input.AddRef();}
        return hr;
    }
    STDMETHODIMP QueryFilterInfo(FILTER_INFO* i) override{return native->QueryFilterInfo(i);}
    STDMETHODIMP JoinFilterGraph(IFilterGraph* g,LPCWSTR name) override{return native->JoinFilterGraph(g,name);}
    STDMETHODIMP QueryVendorInfo(LPWSTR* v) override{return native->QueryVendorInfo(v);}
};
