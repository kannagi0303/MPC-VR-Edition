#pragma once
#include "../Spatial/StereoSpeaker.h"
#include <memory>
#include <mutex>

#include "Payload.h"
#include "../Spatial/SurroundBed.h"
#include "../Calibration/AudioControlSettings.h"
#include "../../../LivePreview.h"
#include "../../../ControlLive.h"
#include "../../../AudioStatus.h"
#include "AudioStatusProbe.h"

class Input final : public IPin, public IMemInputPin {
    IBaseFilter* owner;
    ComPtr<IPin> pin;
    ComPtr<IMemInputPin> sink;
    std::mutex guard;
    ULONGLONG revision=CalibrationStore::revision(),nextCheck=0;
    StereoSpeaker dsp;
    SurroundBed bed;
    AudioControl::Settings committed{dsp.settings(),0,0};
    bool calibrationEnabled=CalibrationStore::enabled();
    DWORD stereoRoom=0,surround=0;
    bool editing=false;
    EditionControl::Reader control{1};
    EditionControl::Frame frame{},draft{};
    EditionAudio::Writer badge;
    EditionStatus::Writer status{1};
    EditionStatus::AudioLink audioLink;
    bool usingCalibration=true;
    DWORD rejected=0;
    EditionLive::Reader reader{1};
    EditionLive::Frame preview{};
    void applyPreview(){
        if(preview.mode==1){
            const auto level=[this](int i)->EffectLevel{
                return {static_cast<DWORD>(preview.values[i*2]),static_cast<DWORD>(preview.values[i*2+1])};
            };
            // Wire order: separation, cinema, virtual bass, harmonics, transient.
            dsp.previewLevels(level(0),{level(1),level(2),level(4)},level(3));
        }else{
            const auto& saved=dsp.settings();
            dsp.previewLevels(saved.separation,saved.effects,saved.fullBand());
        }
    }
    using Media=std::unique_ptr<AM_MEDIA_TYPE,decltype(&Payload::freeType)>;
    Media upstream{nullptr,Payload::freeType};
    static HRESULT retain(const AM_MEDIA_TYPE& t,Media& saved){
        AM_MEDIA_TYPE* copy=nullptr;
        HRESULT hr=Payload::duplicate(&t,&copy);
        saved.reset(copy);
        return hr;
    }
    void configure(const SurroundFormat& fmt,Media saved){
        clearHistory();
        upstream=std::move(saved);
        const auto oldRate=dsp.sampleBytes()?dsp.rate():0.;
        dsp.configure(fmt.out,fmt.channels!=0);
        if(!dsp.sampleBytes() || dsp.rate()!=oldRate)status.clear();
        if(dsp.sampleBytes() && status.due()){
            EditionStatus::Report format{};
            format.setAudioRate(static_cast<DWORD>(dsp.rate()),audioLink.token());
            status.publish(format);
        }
        committed.surround=CalibrationStore::surroundMode();
        committed.stereoRoom=CalibrationStore::stereoRoom();
        if(!editing){
            stereoRoom=committed.stereoRoom;
            surround=committed.surround;
            if(preview.mode==1)applyPreview();
        }
        bed.configure(fmt,dsp.settings().layout,surround);
        dsp.selectField(surround,bed.channels!=0,stereoRoom);
        dsp.resetField();
    }
    void clearHistory(){
        badge.publish(0);
        dsp.reset();
        bed.reset();
    }
public:
    explicit Input(IBaseFilter* f):owner(f){
        if(!calibrationEnabled)activate(committed,false);
    }
    HRESULT init(IBaseFilter* native){
        ComPtr<IEnumPins> pins;
        HRESULT hr=native->EnumPins(&pins);
        if(FAILED(hr))return hr;
        if(pins->Next(1,&pin,nullptr)!=S_OK)return VFW_E_NOT_FOUND;
        return pin.As(&sink);
    }
    void reset(){
        std::lock_guard lock(guard);
        clearHistory();
    }
    void snapshot(PlaybackSettings& layout,double& rate){
        std::lock_guard lock(guard);
        // The native page must never capture an uncommitted CC preview.
        layout=committed.playback;
        rate=dsp.rate();
    }
    void calibrate(const PlaybackSettings& layout){
        std::lock_guard lock(guard);
        revision=CalibrationStore::revision();
        // UpdateLayout follows publication. A newer CC transaction may have
        // completed before this callback acquired the input guard.
        readCommitted(revision?CalibrationStore::load():layout);
        applyCurrent();
    }
private:
    void readCommitted(const PlaybackSettings& layout){
        committed={layout,CalibrationStore::stereoRoom(),CalibrationStore::surroundMode()};
        calibrationEnabled=CalibrationStore::enabled();
    }
    // Rebase only the edited controls on every new committed snapshot.
    bool applyDraft(const EditionControl::Frame& edit){
        double values[AudioControl::count];
        AudioControl::encode(committed,values);
        const auto tag=edit.values[85];
        const bool toggle=(edit.changed & (1u<<31)) && (tag==1 || tag==2);
        if(toggle && edit.values[84]!=0 && edit.values[84]!=1)return false;
        // Driver11..63 share bit 31. Slot 86 encodes exactly 53 bits as
        // an integer double. Clients predating this field send -1 or 0.
        const double mask=edit.values[86];
        if(!(mask==-1 || (mask>=0 && mask<0x1p53 && mask==std::trunc(mask))))return false;
        const auto drivers=mask>0?static_cast<ULONGLONG>(mask):0;
        for(unsigned i=0;i<AudioControl::count;++i){
            if(!(edit.changed & (1u<<std::min(i,31u))))continue;
            if(i>=31){
                if(toggle && tag==1)break;
                if(drivers && !(drivers & (1ull<<(i-31))))continue;
            }
            values[i]=edit.values[i];
        }
        AudioControl::Settings next;
        if(!AudioControl::decode(values,committed,next))return false;
        activate(next,toggle?edit.values[84]!=0:calibrationEnabled);
        return true;
    }
    void applyCurrent(){
        rejected=0;
        if(editing){
            if(applyDraft(draft))return;
            // A new base can invalidate a partial triangle. Never keep
            // playing a stale base or publish an invalid layout to the DSP.
            rejected=draft.changed;
        }
        activate(committed,calibrationEnabled);
        if(preview.mode==1)applyPreview();
    }
    void activate(const AudioControl::Settings& next,bool calibrated){
        // Only the working copy gets reference geometry. Keep saved placement
        // for snapshots, the next preview, and toggling calibration back on.
        auto p=next.playback;
        if(!calibrated)p.layout=SpeakerLayout::uncalibrated();
        const bool moved=memcmp(&p.layout,&dsp.settings().layout,sizeof(SpeakerLayout))!=0;
        const bool route=moved || p.source!=dsp.settings().source ||
            stereoRoom!=next.stereoRoom || surround!=next.surround;
        dsp.calibrate(p);
        usingCalibration=calibrated;
        if(!route)return;
        stereoRoom=next.stereoRoom;
        surround=next.surround;
        if(bed.channels)bed.selectMode(surround);
        dsp.selectField(surround,bed.channels!=0,stereoRoom);
        if(bed.channels && moved)bed.tune(dsp.rate(),p.layout);
    }
    unsigned badgeCode() const {
        if(bed.channels){
            if(surround==17)return 7;
            if(bed.hasLfe() && bed.channels==6)return 3;
            if(bed.hasLfe() && bed.channels==8)return 4;
            return 8;
        }
        const auto& p=dsp.settings();
        if(p.source==AudioSource::Binaural)return 5;
        if(stereoRoom!=4)return stereoRoom==5 || (!stereoRoom && surround!=4)?1:2;
        const auto& e=p.effects;
        return e.cinema.gain()>0 || e.virtualBass.gain()>0 || e.transient.gain()>0 || p.fullBand().gain()>0?6:0;
    }
    void pollControls(){
        // Read both slots to consume the legacy mirror, but never overlay it on
        // a coherent v2 snapshot. No registry read per slider or route change.
        EditionLive::Frame update{};
        const bool legacy=reader.poll(update);
        const bool incoming=control.poll(frame);
        if(incoming){
            preview={};
            if(frame.mode!=1)nextCheck=0;
        }else if(legacy && !editing){
            preview=update;
            if(preview.mode!=1)nextCheck=0;
            applyPreview();
        }
        bool refresh=false;
        const auto now=GetTickCount64();
        if(now>=nextCheck){
            nextCheck=now+250;
            const auto saved=CalibrationStore::revision();
            if(saved && saved!=revision){
                readCommitted(CalibrationStore::load());
                revision=saved;
                refresh=true;
            }
        }
        // Apply once after both readers, including commit/cancel on the
        // first block following a pause. No extra reads on ordinary blocks.
        if(incoming && frame.mode==1){
            if(!applyDraft(frame)){
                // Partial numeric input can temporarily break the listening
                // triangle. Keep the last valid draft until corrected.
                if(refresh)applyCurrent();
                rejected=frame.changed;
                control.ack(frame,2);
                return;
            }
            draft=frame;
            editing=true;
            rejected=0;
        }else if(incoming || refresh){
            if(incoming)editing=false;
            applyCurrent();
        }
        if(incoming){
            const bool inactiveOnly=frame.changed==(bed.channels?1u:2u);
            control.ack(frame,!rejected && dsp.sampleBytes() && !inactiveOnly?1:2);
        }
    }
public:
    STDMETHODIMP QueryInterface(REFIID id,void** out) override{
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id==IID_IUnknown||id==IID_IPin)*out=static_cast<IPin*>(this);
        else if(id==IID_IMemInputPin)*out=static_cast<IMemInputPin*>(this);
        else if(id==IID_IQualityControl)return pin->QueryInterface(id,out);
        else return E_NOINTERFACE;
        AddRef();return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override{return owner->AddRef();}
    STDMETHODIMP_(ULONG) Release() override{return owner->Release();}
    STDMETHODIMP Connect(IPin*,const AM_MEDIA_TYPE*) override{return E_UNEXPECTED;}
    STDMETHODIMP ReceiveConnection(IPin* p,const AM_MEDIA_TYPE* t) override{
        if(!p||!t)return E_POINTER;
        SurroundFormat fmt(*t);
        Media saved(nullptr,Payload::freeType);
        if(fmt.channels && FAILED(retain(*t,saved)))return E_OUTOFMEMORY;
        HRESULT hr=pin->ReceiveConnection(p,&fmt.out);
        if(hr==S_OK){
            std::lock_guard lock(guard);
            audioLink.connect();
            status.clear();
            configure(fmt,std::move(saved));
        }
        return hr;
    }
    STDMETHODIMP Disconnect() override{auto hr=pin->Disconnect();
        std::lock_guard lock(guard);
        clearHistory();
        if(SUCCEEDED(hr)){upstream.reset();bed.channels=0;status.clear();audioLink.close();}
        return hr;}
    STDMETHODIMP ConnectedTo(IPin** p) override{return pin->ConnectedTo(p);}
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* t) override{
        if(!t)return E_POINTER;
        {
            std::lock_guard lock(guard);
            if(upstream){
                AM_MEDIA_TYPE* copy=nullptr;
                HRESULT hr=Payload::duplicate(upstream.get(),&copy);
                if(FAILED(hr))return hr;
                *t=*copy;
                CoTaskMemFree(copy);
                return S_OK;
            }
        }
        return pin->ConnectionMediaType(t);}
    STDMETHODIMP QueryPinInfo(PIN_INFO* p) override{
        HRESULT hr=pin->QueryPinInfo(p);
        if(hr==S_OK){if(p->pFilter)p->pFilter->Release();p->pFilter=owner;owner->AddRef();}
        return hr;
    }
    STDMETHODIMP QueryDirection(PIN_DIRECTION* d) override{return pin->QueryDirection(d);}
    STDMETHODIMP QueryId(LPWSTR* id) override{return pin->QueryId(id);}
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* t) override{
        if(!t)return E_POINTER;
        SurroundFormat fmt(*t);
        return pin->QueryAccept(&fmt.out);}
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes** e) override{return pin->EnumMediaTypes(e);}
    STDMETHODIMP QueryInternalConnections(IPin** p,ULONG* n) override{return pin->QueryInternalConnections(p,n);}
    // Audio may still be queued at EOS. Like pause, let the normal status
    // timeout expire without waiting for the mixer or adding a timer.
    STDMETHODIMP EndOfStream() override{return pin->EndOfStream();}
    STDMETHODIMP BeginFlush() override{return pin->BeginFlush();}
    STDMETHODIMP EndFlush() override{reset();return pin->EndFlush();}
    STDMETHODIMP NewSegment(REFERENCE_TIME a,REFERENCE_TIME b,double speed) override{reset();return pin->NewSegment(a,b,speed);}
    STDMETHODIMP GetAllocator(IMemAllocator** a) override{return sink->GetAllocator(a);}
    STDMETHODIMP NotifyAllocator(IMemAllocator* a,BOOL ro) override{return sink->NotifyAllocator(a,ro);}
    STDMETHODIMP GetAllocatorRequirements(ALLOCATOR_PROPERTIES* p) override{return sink->GetAllocatorRequirements(p);}
    STDMETHODIMP ReceiveCanBlock() override{return sink->ReceiveCanBlock();}
    STDMETHODIMP ReceiveMultiple(IMediaSample** samples,long count,long* done) override{
        if(!samples||!done)return E_POINTER;
        for(*done=0;*done<count;++*done){
            HRESULT hr=Receive(samples[*done]);
            if(hr!=S_OK)return hr;
        }
        return S_OK;
    }
    STDMETHODIMP Receive(IMediaSample* s) override try{
        if(!s)return E_POINTER;
        const long n=s->GetActualDataLength();
        if(n<0||n>s->GetSize())return E_INVALIDARG;
        AM_MEDIA_TYPE* raw=nullptr;
        HRESULT hr=s->GetMediaType(&raw);
        std::unique_ptr<AM_MEDIA_TYPE,decltype(&Payload::freeType)> mt(raw,Payload::freeType);
        if(FAILED(hr))return hr;
        ComPtr<Payload> output;
        bool pass=false;
        {
            std::lock_guard lock(guard);
            if(mt || s->IsDiscontinuity()==S_OK){
                clearHistory();
                if(mt){
                    SurroundFormat fmt(*mt);
                    Media saved(nullptr,Payload::freeType);
                    if(fmt.channels){
                        if(FAILED(retain(*mt,saved)))return E_OUTOFMEMORY;
                        memcpy(mt->pbFormat,fmt.out.pbFormat,fmt.out.cbFormat);
                        mt->cbFormat=fmt.out.cbFormat;
                        mt->lSampleSize=fmt.out.lSampleSize;
                    }
                    configure(fmt,std::move(saved));
                }
            }
            pollControls();
            pass=!bed.channels && !dsp.active(n);
            if(bed.channels){
                const auto stride=bed.channels*dsp.sampleBytes();
                if(!stride || n%stride)return E_INVALIDARG;
                BYTE* ptr=nullptr;
                if(n && (FAILED(s->GetPointer(&ptr)) || !ptr))return E_POINTER;
                const long frames=n/stride;
                const long size=frames*2*dsp.sampleBytes();
                auto data=std::make_unique<BYTE[]>(size);
                bed.process(dsp,ptr,data.get(),frames);
                ComPtr<Payload> sample;
                sample.Attach(new Payload(s,data.get(),size,mt.get()));
                data.release();mt.release();
                output=std::move(sample);
            }else if(!pass){
                BYTE* p=nullptr;
                hr=s->GetPointer(&p);
                if(FAILED(hr)||!p)return FAILED(hr)?hr:E_POINTER;
                auto data=std::make_unique<BYTE[]>(n);
                memcpy(data.get(),p,n);
                ComPtr<Payload> sample;
                sample.Attach(new Payload(s,data.get(),n,mt.get()));
                data.release();mt.release();
                dsp.process(sample->pcm(),n);
                output=std::move(sample);
            }
            if(n)badge.publish(pass?0:badgeCode());
            if(n && status.due())status.publish(AudioStatusProbe::read(dsp,bed,pass,usingCalibration,rejected,audioLink.token()));
        }
        // DirectSound may block until Run or Flush. Keep the guard released.
        return sink->Receive(pass?s:static_cast<IMediaSample*>(output.Get()));
    }catch(...){reset();return E_OUTOFMEMORY;}
};
