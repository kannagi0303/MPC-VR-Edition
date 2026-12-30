#pragma once

// Deep-copy timestamps and dynamic type as well as PCM. Retaining decoder
// samples during lookahead can exhaust the upstream allocator before Run.
class Payload final : public IMediaSample {
    LONG refs=1;
    BYTE* data;
    long size,used;
    REFERENCE_TIME begin=0,end=0,mediaBegin=0,mediaEnd=0;
    HRESULT timeStatus,mediaStatus,sync,preroll,gap;
    AM_MEDIA_TYPE* type=nullptr;
public:
    static HRESULT duplicate(const AM_MEDIA_TYPE* src,AM_MEDIA_TYPE** dest){
        *dest=nullptr;
        if(!src)return S_FALSE;
        auto p=static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
        if(!p)return E_OUTOFMEMORY;
        *p=*src;
        p->pbFormat=nullptr;
        if(src->cbFormat){
            p->pbFormat=static_cast<BYTE*>(CoTaskMemAlloc(src->cbFormat));
            if(!p->pbFormat){CoTaskMemFree(p);return E_OUTOFMEMORY;}
            memcpy(p->pbFormat,src->pbFormat,src->cbFormat);
        }
        if(p->pUnk)p->pUnk->AddRef();
        *dest=p;
        return S_OK;
    }
    static void freeType(AM_MEDIA_TYPE* p){
        if(!p)return;
        if(p->pUnk)p->pUnk->Release();
        CoTaskMemFree(p->pbFormat);CoTaskMemFree(p);
    }
    Payload(IMediaSample* s,BYTE* p,long n,AM_MEDIA_TYPE* mt):data(p),size(n),used(n),type(mt){
        InterlockedIncrement(&liveLocks);
        timeStatus=s->GetTime(&begin,&end);
        mediaStatus=s->GetMediaTime(&mediaBegin,&mediaEnd);
        sync=s->IsSyncPoint();preroll=s->IsPreroll();gap=s->IsDiscontinuity();
    }
    ~Payload(){freeType(type);delete[] data;InterlockedDecrement(&liveLocks);}
    BYTE* pcm(){return data;}
    STDMETHODIMP QueryInterface(REFIID id,void** out) override{
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id!=IID_IUnknown&&id!=IID_IMediaSample)return E_NOINTERFACE;
        *out=static_cast<IMediaSample*>(this);AddRef();return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
    STDMETHODIMP_(ULONG) Release() override{auto n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
    STDMETHODIMP GetPointer(BYTE** p) override{if(!p)return E_POINTER;*p=data;return S_OK;}
    STDMETHODIMP_(long) GetSize() override{return size;}
    STDMETHODIMP_(long) GetActualDataLength() override{return used;}
    STDMETHODIMP SetActualDataLength(long n) override{if(n<0||n>size)return E_INVALIDARG;used=n;return S_OK;}
    STDMETHODIMP GetTime(REFERENCE_TIME* a,REFERENCE_TIME* b) override{
        if(a)*a=begin;
        if(b)*b=end;
        return timeStatus;
    }
    STDMETHODIMP SetTime(REFERENCE_TIME* a,REFERENCE_TIME* b) override{
        if(a)begin=*a;
        if(b)end=*b;
        timeStatus=!a?VFW_E_SAMPLE_TIME_NOT_SET:b?S_OK:VFW_S_NO_STOP_TIME;
        return S_OK;
    }
    STDMETHODIMP IsSyncPoint() override{return sync;}
    STDMETHODIMP SetSyncPoint(BOOL b) override{sync=b?S_OK:S_FALSE;return S_OK;}
    STDMETHODIMP IsPreroll() override{return preroll;}
    STDMETHODIMP SetPreroll(BOOL b) override{preroll=b?S_OK:S_FALSE;return S_OK;}
    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE** t) override{return t?duplicate(type,t):E_POINTER;}
    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE* t) override{
        AM_MEDIA_TYPE* next=nullptr;
        HRESULT hr=duplicate(t,&next);
        if(FAILED(hr))return hr;
        freeType(type);type=next;return S_OK;
    }
    STDMETHODIMP IsDiscontinuity() override{return gap;}
    STDMETHODIMP SetDiscontinuity(BOOL b) override{gap=b?S_OK:S_FALSE;return S_OK;}
    STDMETHODIMP GetMediaTime(LONGLONG* a,LONGLONG* b) override{
        if(a)*a=mediaBegin;
        if(b)*b=mediaEnd;
        return mediaStatus;
    }
    STDMETHODIMP SetMediaTime(LONGLONG* a,LONGLONG* b) override{
        if(a)mediaBegin=*a;
        if(b)mediaEnd=*b;
        mediaStatus=a&&b?S_OK:VFW_E_MEDIA_TIME_NOT_SET;
        return S_OK;
    }
};
