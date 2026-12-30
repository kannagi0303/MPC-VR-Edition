#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include "../Enhancement/AudioEnhancement.h"
#include "../Calibration/SpeakerGeometry.h"
#include "SpatialCues.h"
#include "../Calibration/OffAxisEq.h"
#include "BinauralXtc.h"
#include "HolographicField.h"
#include "StereoRoom.h"

// Mix EQ, width and bass without peak-dependent gain changes.
class StereoSpeaker {
    friend struct AudioStatusProbe;
    friend class SurroundBed;
    PlaybackSettings current=CalibrationStore::load();
    double sampleRate=0;
    OffAxisEq eq,transauralEq;
    StereoRoom room;
    HolographicField field;
    bool fieldReady=false;
    BinauralXtc xtc;
    bool multiInput=false;
    double bypass=0,bypassTarget=0;
    double blend=0,blendStep=0;
    double separation=1,separationTarget=1;
    SpeakerGeometry geometry;
    SpatialCues cues;
    AudioEnhancement effects;
    double pcmScale=1;
    int bytes=0, shift=0;
    bool fp=false;

    double read(const BYTE* p) const {
        if(fp){
            float x;
            std::memcpy(&x,p,4);
            return x;
        }
        int x=0;
        std::memcpy(reinterpret_cast<BYTE*>(&x)+4-bytes,p,bytes);
        return x/2147483648.0;
    }
    void write(BYTE* p,double value) const {
        if(fp){
            const float x=static_cast<float>(value);
            std::memcpy(p,&x,4);
        }else{
            // Round once at the valid bit depth, saturating only integer PCM.
            const auto units=std::llround(std::clamp(value*pcmScale,-pcmScale,pcmScale-1));
            const auto x=static_cast<unsigned>(units)<<shift;
            std::memcpy(p,reinterpret_cast<const BYTE*>(&x)+4-bytes,bytes);
        }
    }

    bool binaural() const {return !multiInput && current.source==AudioSource::Binaural;}
    void tune(){
        const auto& layout=current.layout;
        room.invalidate();
        fieldReady=false;
        eq.configure(sampleRate,layout);
        geometry.configure(sampleRate,layout);
        cues.configure(sampleRate,layout);
        transauralEq.configure(sampleRate,layout);
        xtc.configure(sampleRate,layout);
        blend=binaural()?1.:0.;
        blendStep=1./(0.020*sampleRate);
        separation=separationTarget=2.*current.separation.gain();
    }
    void render(double& l,double& r){
        // Run both independent paths only during the 20 ms source change.
        blend=binaural()?std::min(1.,blend+blendStep):std::max(0.,blend-blendStep);
        // 50% is unity. Ramp changes without resetting the spatial delay lines.
        if(separation!=separationTarget)
            separation=std::clamp(separationTarget,separation-2*blendStep,separation+2*blendStep);
        double bl=l,br=r;
        if(blend<1){
            l+=eq.delta(l,0);
            r+=eq.delta(r,1);
            bypass=std::clamp(bypassTarget,bypass-blendStep,bypass+blendStep);
            const double directL=l,directR=r;
            const auto mix=geometry.step((l+r)*0.5,(l-r)*0.5,separation);
            cues.apply(mix,l,r,separation);
            if(bypass==1){l=directL;r=directR;}
            else if(bypass>0){l+=bypass*(directL-l);r+=bypass*(directR-r);}
        }
        if(blend>0){
            xtc.apply(bl,br);
            bl+=transauralEq.delta(bl,0);
            br+=transauralEq.delta(br,1);
            if(blend==1){l=bl;r=br;}
            else {l+=blend*(bl-l);r+=blend*(br-r);}
        }
    }
public:
    const PlaybackSettings& settings() const {return current;}
    // Keep current authoritative for property-page snapshots and persistence.
    void previewLevels(EffectLevel width,const EnhancementSettings& levels,EffectLevel harmonics){
        if(!bytes)return;
        separationTarget=2.*width.gain();
        effects.setLevels(levels,harmonics);
    }
    void selectField(DWORD mode,bool multi,DWORD stereoRoom){
        multiInput=multi;
        const DWORD stereo=(!multi && bytes && !binaural())?stereoRoom:0;
        bypassTarget=(multi?mode==17:stereo==4)?1.:0.;
        room.select(stereo<=3?stereo:0,sampleRate,current.layout);
        const bool on=bytes && (multi ? mode==4 : !binaural() && (stereo==6 || (!stereo && mode==4)));
        if(on && !fieldReady){
            field.configure(sampleRate,current.layout);
            fieldReady=true;
        }
        field.select(on);
    }
    void selectField(DWORD mode,bool multi){
        selectField(mode,multi,(!multi && bytes && current.source!=AudioSource::Binaural)?CalibrationStore::stereoRoom():0);
    }
    void resetField(){field.reset();bypass=bypassTarget;}
    double rate() const {return sampleRate>0?sampleRate:48000;}
    void calibrate(const PlaybackSettings& next){
        const bool moved=std::memcmp(&current.layout,&next.layout,sizeof(SpeakerLayout))!=0;
        const bool switching=current.source!=next.source;
        current=next;
        separationTarget=2.*current.separation.gain();
        if(sampleRate<=0)return;
        if(moved)effects.set(next);
        else effects.setLevels(next.effects,next.fullBand());
        if(moved)tune();
        else if(switching){
            // Discard stale history only when the incoming path was idle.
            if(blend==0){xtc.reset();transauralEq.reset();}
            if(blend==1){eq.reset();geometry.reset();cues.reset();}
        }
    }
    void reset(){
        eq.reset();
        geometry.reset();
        cues.reset();
        xtc.reset();
        transauralEq.reset();
        blend=binaural()?1.:0.;
        effects.reset();
        room.reset();
        field.reset();
    }
    void configure(const AM_MEDIA_TYPE& mt,bool multi=false){
        multiInput=multi;
        bytes=0;
        sampleRate=0;
        reset();
        if(mt.majortype!=MEDIATYPE_Audio || mt.formattype!=FORMAT_WaveFormatEx ||
           !mt.pbFormat || mt.cbFormat<sizeof(WAVEFORMATEX)) return;
        const auto& w=*reinterpret_cast<const WAVEFORMATEX*>(mt.pbFormat);
        if(w.nChannels!=2 || w.nSamplesPerSec<32000 || w.nSamplesPerSec>192000) return;
        WORD tag=w.wFormatTag;
        int bits=w.wBitsPerSample;
        if(tag==WAVE_FORMAT_EXTENSIBLE){
            if(w.cbSize<22 || mt.cbFormat<sizeof(WAVEFORMATEXTENSIBLE))return;
            const auto& e=*reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(&w);
            if(e.dwChannelMask && e.dwChannelMask!=3)return;
            if(e.SubFormat==MEDIASUBTYPE_PCM)tag=WAVE_FORMAT_PCM;
            else if(e.SubFormat==MEDIASUBTYPE_IEEE_FLOAT)tag=WAVE_FORMAT_IEEE_FLOAT;
            else return;
            if(e.Samples.wValidBitsPerSample)bits=e.Samples.wValidBitsPerSample;
        }
        fp=tag==WAVE_FORMAT_IEEE_FLOAT && mt.subtype==MEDIASUBTYPE_IEEE_FLOAT;
        if(fp ? w.wBitsPerSample!=32 : (tag!=WAVE_FORMAT_PCM || mt.subtype!=MEDIASUBTYPE_PCM))return;
        if(w.wBitsPerSample!=16 && w.wBitsPerSample!=24 && w.wBitsPerSample!=32)return;
        if(bits<16 || bits>w.wBitsPerSample || w.nBlockAlign*4!=w.wBitsPerSample)return;
        if(fp && bits!=32)return;
        bytes=w.wBitsPerSample/8;
        shift=32-bits;
        const double rate=w.nSamplesPerSec;
        sampleRate=rate;
        tune();
        effects.configure(rate,current);
        pcmScale=std::ldexp(1.,bits-1);
    }
    int sampleBytes() const {return bytes;}
    bool active(long size) const {
        return bytes && size>0 && size%(2*bytes)==0;
    }
    void process(BYTE* data,long size){
        if(!active(size))return;
        for(long i=0;i<size;i+=2*bytes){
            auto p=data+i;
            double left=read(p), right=read(p+bytes);
            if(fp && (!std::isfinite(left)||!std::isfinite(right))){
                reset();
                std::memset(p,0,2*bytes);
                continue;
            }
            const double dryL=std::clamp(left,-1.,1.), dryR=std::clamp(right,-1.,1.);
            double l=dryL,r=dryR;
            const double bass=effects.process(l,r);
            render(l,r);
            room.add(dryL,dryR,l,r);
            field.add(l,r,dryL,dryR,0,0,0,0,1.,false);
            if(fp && (std::abs(left)>1 || std::abs(right)>1))continue;
            if(bass==0 && l==left && r==right)continue;
            write(p,l+bass);
            write(p+bytes,r+bass);
        }
    }
};
