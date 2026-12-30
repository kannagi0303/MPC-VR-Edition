#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstring>
#include <type_traits>
#include "AudioControlSettings.h"
#include "OffAxisEq.h"
#include "PlacementLimits.h"

// Linked into Control Center only. No registry access or loading of the filter.
static_assert(std::is_trivially_copyable_v<PlaybackSettings> && sizeof(PlaybackSettings)==640);
extern "C" int mpc_audio_transform(unsigned char* blob,unsigned* routes,double* values,unsigned mode) noexcept {
    if(!blob)return 1;
    AudioControl::Settings base{};
    if(!mode){
        std::memcpy(blob,&base.playback,sizeof(base.playback));
        return 0;
    }
    if(mode>2 || !routes || !values || routes[0]>6 || routes[1]>17)return 1;
    std::memcpy(&base.playback,blob,sizeof(base.playback));
    if(!base.playback.valid())return 1;
    base.stereoRoom=routes[0];
    base.surround=routes[1];
    if(mode==1){
        AudioControl::encode(base,values);
        return 0;
    }
    AudioControl::Settings next{};
    if(!AudioControl::decode(values,base,next))return 1;
    std::memcpy(blob,&next.playback,sizeof(next.playback));
    routes[0]=next.stereoRoom;
    routes[1]=next.surround;
    return 0;
}

// CC's static library only. Arrays have fixed lengths and no retained pointers.
extern "C" void mpc_audio_placement_hints(const unsigned char* blob,const double* lengths,
        const double* bounds,double unit,int linked,int edited,wchar_t* output) noexcept {
    using namespace PlacementLimits;
    static_assert(sizeof(Labels)==3*32*sizeof(wchar_t) && sizeof(wchar_t)==2);
    PlaybackSettings base{};
    std::memcpy(&base,blob,sizeof(base));
    Bounds ranges{};
    for(int i=0;i<3;++i)ranges[i]={bounds[2*i],bounds[2*i+1]};
    const auto labels=suggest(base.layout,{lengths[0],lengths[1],lengths[2],lengths[3]},
                              linked!=0,edited,ranges,unit);
    std::memcpy(output,labels.text,sizeof(labels.text));
}

// CC only. Use the same position and filter response as the native property page.
extern "C" int mpc_audio_plot(const unsigned char* blob, unsigned mode,
                              unsigned rate, double limit,
                              double* geometry, double (*curves)[121]) noexcept {
    if(!blob || !geometry || !curves || mode>2 || rate<32000 || rate>192000 ||
       !(limit>20 && limit<=std::min(20000.,rate*0.5)))return 1;
    PlaybackSettings p{};
    std::memcpy(&p,blob,sizeof(p));
    if(!p.valid())return 1;
    const auto& l=p.layout;
    geometry[0]=2*l.lateral();
    geometry[1]=l.offset;
    geometry[2]=l.forward();
    DriverResponse model(l);
    OffAxisEq eq;
    eq.configure(rate,l);
    const double range=std::log(limit/20.);
    for(int ch=0;ch<2;++ch){
        geometry[3+ch]=l.toe[ch];
        geometry[5+ch]=std::abs(l.angle(ch)*180/3.141592653589793-l.toe[ch]);
        for(int i=0;i<=120;++i){
            const double hz=i==120?limit:20*std::exp(range*i/120.);
            curves[ch][i]=(mode==1?0:eq.gainDb(hz,ch))+(mode==0?0:model.relativeDb(hz,ch));
        }
    }
    return 0;
}
