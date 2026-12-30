#pragma once
#include "../Spatial/SurroundBed.h"
#include "../Calibration/AudioControlSettings.h"
#include "../../../ControlStatus.h"

// Called under the existing input guard after a PCM block. Read actual mixer
// ramps without adding any work to the per-sample DSP or consulting the store.
struct AudioStatusProbe {
    static EditionStatus::Report read(const StereoSpeaker& dsp,const SurroundBed& bed,
                                      bool pass,bool calibrated,DWORD rejected,DWORD link){
        using namespace EditionStatus;
        Report r{};
        const auto put=[&](unsigned slot,State state){
            const bool invalid=(rejected & (1u<<std::min(slot,31u)))!=0;
            r.set(slot,pass?Inapplicable:invalid?Failed:state);
        };
        const bool multi=bed.channels!=0;
        const bool headphones=dsp.binaural();
        bool changing=dsp.blend!=(headphones?1.:0.) ||
            (!headphones && dsp.bypass!=dsp.bypassTarget);
        if(multi)changing|=bed.changingDownmix();
        else for(DWORD i=0;i<3;++i)
            changing|=dsp.room.mix[i]!=(dsp.room.target==i+1?1.:0.);
        const bool direct=!headphones && dsp.bypassTarget==1.;
        put(0,multi?Inapplicable:changing?Preparing:direct?Off:Active);
        put(1,!multi?Inapplicable:changing?Preparing:Active);
        const auto pair=[&](unsigned slot,State state){put(slot,state);put(slot+1,state);};
        pair(2,direct || headphones?Inapplicable:changing || dsp.separation!=dsp.separationTarget?
            Preparing:dsp.separation>0?Active:Off);
        const auto level=[&](unsigned slot,const AudioEnhancement::Mix& mix){
            pair(slot,mix.remaining?Preparing:mix.value>0?Active:Off);
        };
        level(4,dsp.effects.cinemaMix);
        level(6,dsp.effects.bassMix);
        level(8,dsp.effects.fullMix);
        level(10,dsp.effects.attackMix);
        for(unsigned i=12;i<AudioControl::count;++i)
            put(i,!calibrated?Off:i<20+dsp.current.layout.count?Active:Inapplicable);
        put(AudioControl::count,calibrated?Active:Off);
        // rate() has a 48 kHz fallback for the property page. Publish only
        // the actual PCM rate used by the filters processing this block.
        if(!pass && dsp.sampleBytes())r.setAudioRate(static_cast<DWORD>(dsp.sampleRate),link);
        return r;
    }
};
