#pragma once
#include <algorithm>
#include <cmath>

// All distances in cm. Reference is the front baffle midpoint horizontally,
// and the midrange (or main driver) vertically. Positive offset is right.
struct SpeakerLayout {
    static constexpr int capacity=64;
    double width=30,height=66,depth=30,gap=132,distance=112,offset=0,earHeight=0;
    double toe[2]={0,0};
    double diameter[capacity]={4,11,24};
    DWORD count=3,version=1;

    double lateral() const {return (gap+width)*0.5;}
    double forward() const {return distance-depth;}
    double across(int ch) const {return lateral()+(ch==0?offset:-offset);}
    double earDistance(int ch) const {return std::hypot(across(ch),forward(),earHeight);}
    // Spatial renderers still need geometry with calibration bypassed. An
    // on-axis point source at +/-30 degrees has no off-axis EQ or pan trim.
    static SpeakerLayout uncalibrated(){
        SpeakerLayout l;
        l.distance=l.depth+l.lateral()*std::sqrt(3.);
        l.toe[0]=l.toe[1]=30.;
        l.count=1;
        l.diameter[0]=24.; // Full-band enhancement's no-extra-bass reference.
        return l;
    }
    bool setTriangle(double spacing,double left,double right,double elevation){
        if(!(spacing>=1 && spacing<=5500 && left>0 && left<=10000 &&
             right>0 && right<=10000 && std::abs(elevation)<=500))return false;
        if(spacing==2*lateral() && left==earDistance(0) &&
           right==earDistance(1) && elevation==earHeight)return true;
        // Subtract squared distances to recover the signed seat offset.
        const double x=(left-right)*(left+right)/(2*spacing);
        const double y2=left*left-elevation*elevation-(spacing/2+x)*(spacing/2+x);
        if(y2<1 || std::abs(x)>5000)return false;
        const double y=std::sqrt(y2);
        if(y>4999)return false;
        // Keep LayoutV1 readable in both directions. Width/depth are only
        // storage offsets now and cannot constrain a smaller triangle.
        width=std::clamp(width,std::max(1.,spacing-5000),std::min(500.,spacing));
        gap=spacing-width;
        depth=std::min(depth,5000-y);
        distance=depth+y;
        offset=x;
        earHeight=elevation;
        return true;
    }
    double angle(int ch) const {return std::atan2(across(ch),forward());}
    double sinOffAxis(int ch,double driverHeight) const {
        const double x=across(ch), y=forward(), z=driverHeight-earHeight;
        const double yaw=toe[ch]*3.141592653589793/180;
        // Treat sources behind the baffle as grazing, not on-axis.
        if(y*std::cos(yaw)+x*std::sin(yaw)<=0)return 1;
        const double side=x*std::cos(yaw)-y*std::sin(yaw);
        return std::hypot(side,z)/std::hypot(std::hypot(x,y),z);
    }
    bool valid() const {
        if(version!=1 || count<1 || count>capacity)return false;
        if(!(width>=1 && width<=500 && height>=1 && height<=500 &&
             depth>=1 && depth<=500 && gap>=0 && gap<=5000 &&
             forward()>=1 && distance<=5000 && std::abs(offset)<=5000 &&
             std::abs(earHeight)<=500 && std::abs(toe[0])<=90 && std::abs(toe[1])<=90))return false;
        for(DWORD i=0;i<count;++i)
            if(!(diameter[i]>=0.1 && diameter[i]<=150))return false;
        return true;
    }
};

enum class AudioSource : DWORD { Stereo=0, Binaural=1 };

struct EffectLevel {
    DWORD enabled, strength;
    bool valid() const {return enabled<=1 && strength<=100;}
    double gain() const {return enabled?strength/100.:0.;}
};
struct EnhancementSettings {
    EffectLevel cinema{1,100},virtualBass{0,50},transient{0,40};
    bool valid() const {return cinema.valid() && virtualBass.valid() && transient.valid();}
};
enum class StemMode : DWORD { Original, Vocals, Instrumental, Apollo };
struct StemStatus {
    enum State : DWORD { Off, Waiting, Loading, Active, Unsupported, LoadError, InferenceError } state=Off;
    double ms=0;
};
struct PlaybackSettings {
    SpeakerLayout layout;
    AudioSource source=AudioSource::Stereo;
    DWORD version=5;
    EnhancementSettings effects{};
    StemMode stem=StemMode::Original;
    // PlaybackV4 reserved DWORD. Zero retains the default for existing users.
    DWORD fullBandCode=0;
    EffectLevel separation{1,50};
    EffectLevel fullBand() const {
        if(!fullBandCode || fullBandCode>202)return {0,40};
        return {(fullBandCode-1)/101,(fullBandCode-1)%101};
    }
    void setFullBand(EffectLevel level){
        fullBandCode=1+level.enabled*101+level.strength;
    }
    bool valid() const {
        return version==5 && separation.valid() && fullBandCode<=202 && stem<=StemMode::Apollo && effects.valid() && layout.valid() &&
            (source==AudioSource::Stereo || source==AudioSource::Binaural);
    }
};

namespace CalibrationStore {
    constexpr wchar_t key[]=L"Software\\MPC-AR-Edition";
    // Separate switch leaves PlaybackV5 and the renderer interface unchanged.
    inline constexpr bool defaultEnabled=false;
    inline bool enabled(){
        DWORD value=0,size=sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER,key,L"SpeakerCalibration",RRF_RT_REG_DWORD,
                            nullptr,&value,&size)==ERROR_SUCCESS ? value!=0 : defaultEnabled;
    }
    inline HRESULT saveEnabled(bool enabled){
        const DWORD value=enabled?1:0;
        return HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_CURRENT_USER,key,L"SpeakerCalibration",
                                                  REG_DWORD,&value,sizeof(value)));
    }
    inline ULONGLONG revision(){
        ULONGLONG value=0;
        DWORD size=sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER,key,L"SettingsRevision",RRF_RT_REG_QWORD,
                            nullptr,&value,&size)==ERROR_SUCCESS ? value : 0;
    }
    inline HRESULT publish(){
        FILETIME stamp{};
        GetSystemTimeAsFileTime(&stamp);
        return HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_CURRENT_USER,key,L"SettingsRevision",
                                                   REG_QWORD,&stamp,sizeof(stamp)));
    }
    inline DWORD stereoRoom(){
        DWORD value=0,size=sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER,key,L"StereoRoom",RRF_RT_REG_DWORD,
                            nullptr,&value,&size)==ERROR_SUCCESS && value<=6 ? value : 0;
    }
    inline HRESULT saveStereoRoom(DWORD value){
        if(value>6)return E_INVALIDARG;
        return HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_CURRENT_USER,key,L"StereoRoom",
                                                  REG_DWORD,&value,sizeof(value)));
    }
    inline DWORD surroundMode(){
        DWORD value=0, size=sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER,key,L"RearRelative",RRF_RT_REG_DWORD,
                            nullptr,&value,&size)==ERROR_SUCCESS && value<=17 ? value : 0;
    }
    inline HRESULT saveSurroundMode(DWORD value){
        if(value>17)return E_INVALIDARG;
        return HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_CURRENT_USER,key,L"RearRelative",
                                                   REG_DWORD,&value,sizeof(value)));
    }
    inline PlaybackSettings load(){
        PlaybackSettings data;
        DWORD bytes=sizeof(data);
        if(!RegGetValueW(HKEY_CURRENT_USER,key,L"PlaybackV5",RRF_RT_REG_BINARY,nullptr,&data,&bytes)
            && bytes==sizeof(data) && data.valid())return data;
        PlaybackSettings legacy;
        constexpr DWORD v4Size=offsetof(PlaybackSettings,separation);
        static_assert(v4Size==632);
        bytes=v4Size;
        if(!RegGetValueW(HKEY_CURRENT_USER,key,L"PlaybackV4",RRF_RT_REG_BINARY,nullptr,&legacy,&bytes)
            && bytes==v4Size && legacy.version==4){
            legacy.version=5;
            if(legacy.valid())return legacy;
        }
        legacy={};
        constexpr DWORD v3Size=offsetof(PlaybackSettings,stem);
        static_assert(v3Size==624 && offsetof(PlaybackSettings,effects)==600);
        bytes=v3Size;
        if(!RegGetValueW(HKEY_CURRENT_USER,key,L"PlaybackV3",RRF_RT_REG_BINARY,nullptr,&legacy,&bytes)
            && bytes==v3Size && legacy.version==3){
            legacy.version=5;
            legacy.stem=StemMode::Original;
            if(legacy.valid())return legacy;
        }
        legacy={};
        constexpr DWORD oldSize=offsetof(PlaybackSettings,effects);
        bytes=oldSize;
        if(!RegGetValueW(HKEY_CURRENT_USER,key,L"PlaybackV2",RRF_RT_REG_BINARY,nullptr,&legacy,&bytes)
            && bytes==oldSize && legacy.version==2){
            legacy.version=5;
            if(legacy.valid())return legacy;
        }
        legacy={};
        bytes=sizeof(legacy.layout);
        if(RegGetValueW(HKEY_CURRENT_USER,key,L"LayoutV1",RRF_RT_REG_BINARY,nullptr,&legacy.layout,&bytes)
            || bytes!=sizeof(legacy.layout) || !legacy.valid())return {};
        return legacy;
    }
    inline HRESULT save(const PlaybackSettings& data){
        if(!data.valid())return E_INVALIDARG;
        return HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_CURRENT_USER,key,L"PlaybackV5",REG_BINARY,&data,sizeof(data)));
    }
}
