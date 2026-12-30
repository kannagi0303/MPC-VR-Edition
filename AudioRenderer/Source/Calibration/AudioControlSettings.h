#pragma once
#include "SpeakerLayout.h"

// CC audio v1 descriptor order. Keep unexposed PlaybackV5 bytes, legacy routes
// and inactive driver slots intact when converting back from a UI snapshot.
namespace AudioControl {
    struct Settings {
        PlaybackSettings playback;
        DWORD stereoRoom=0,surround=0;
    };
    constexpr unsigned count=20+SpeakerLayout::capacity;
    static_assert(count==84);

    inline int stereoIndex(const Settings& s) noexcept {
        if(s.playback.source==AudioSource::Binaural)return 3;
        if(s.stereoRoom==4)return 0;
        if(s.stereoRoom==5 || (!s.stereoRoom && s.surround!=4))return 1;
        return s.stereoRoom==2?2:-1;
    }
    inline int multiIndex(const Settings& s) noexcept {
        return s.surround==17?0:s.surround==14?1:-1;
    }
    inline void encode(const Settings& s,double* v) noexcept {
        const auto& p=s.playback;
        v[0]=stereoIndex(s);
        v[1]=multiIndex(s);
        const auto level=[v](unsigned i,EffectLevel e){v[i]=e.enabled;v[i+1]=e.strength;};
        level(2,p.separation);
        level(4,p.effects.cinema);
        level(6,p.effects.virtualBass);
        level(8,p.fullBand());
        level(10,p.effects.transient);
        const auto& l=p.layout;
        v[12]=2*l.lateral();
        const auto distance=[&l](int channel){
            const double x=l.across(channel),y=l.forward(),z=l.earHeight;
            return std::sqrt(x*x+y*y+z*z);
        };
        v[13]=distance(0);
        v[14]=distance(1);
        v[15]=l.earHeight;
        v[16]=l.toe[0];
        v[17]=l.toe[1];
        v[18]=l.height;
        v[19]=l.count;
        for(unsigned i=0;i<SpeakerLayout::capacity;++i)
            v[20+i]=i<l.count?l.diameter[i]:(i==1?11.:i==2?24.:4.);
    }

    inline bool decode(const double* v,const Settings& saved,Settings& result) noexcept {
        const auto integer=[](double x,double lo,double hi){
            return x>=lo && x<=hi && x==std::trunc(x);
        };
        if(!integer(v[0],-1,3) || !integer(v[1],-1,1) ||
           !integer(v[19],1,SpeakerLayout::capacity))return false;
        for(unsigned i=2;i<12;++i)
            if(!integer(v[i],0,i%2?100:1))return false;
        Settings next=saved;
        auto& p=next.playback;
        if(v[0]>=0 && v[0]!=stereoIndex(saved)){
            p.source=v[0]==3?AudioSource::Binaural:AudioSource::Stereo;
            next.stereoRoom=v[0]==0?4:v[0]==2?2:5;
        }
        if(v[1]>=0 && v[1]!=multiIndex(saved)){
            if(!next.stereoRoom && next.surround==4)next.stereoRoom=6;
            next.surround=v[1]==0?17:14;
        }
        const auto level=[v](unsigned i){
            return EffectLevel{static_cast<DWORD>(v[i]),static_cast<DWORD>(v[i+1])};
        };
        p.separation=level(2);
        p.effects={level(4),level(6),level(10)};
        const auto full=p.fullBand();
        if(full.enabled!=v[8] || full.strength!=v[9])p.setFullBand(level(8));
        auto& l=p.layout;
        // A client using nested hypot may differ by a few ulps. Avoid
        // retuning spatial filters when the user only edited an effect.
        if(v[12]!=2*l.lateral() || v[15]!=l.earHeight ||
           !(std::abs(v[13]-l.earDistance(0))<1e-9 && std::abs(v[14]-l.earDistance(1))<1e-9)){
            if(!l.setTriangle(v[12],v[13],v[14],v[15]))return false;
        }
        l.toe[0]=v[16];
        l.toe[1]=v[17];
        l.height=v[18];
        l.count=static_cast<DWORD>(v[19]);
        for(DWORD i=0;i<l.count;++i)l.diameter[i]=v[20+i];
        if(!p.valid())return false;
        result=next;
        return true;
    }
}
