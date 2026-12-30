#pragma once
#include <array>
#include "SpatialBandPass.h"
#include "../Calibration/SpeakerGeometry.h"

// Stereo ambience cues. No feedback from the output or delay on direct sound.
class SpatialCues {
    SpatialBandPass crossL,crossR,elevation;

    // Power-of-two delay lines cover 32-192 kHz. The index is shared.
    unsigned cursor=0;
    std::array<double,128> left{},right{};
    std::array<double,8192> reflections{};
    unsigned whole=0,early=0,middle=0,late=0;
    double fraction=0,crossGain=0;

    double delayed(const std::array<double,128>& buffer) const {
        const unsigned i=cursor-whole;
        return buffer[i&127]*(1-fraction)+buffer[(i-1)&127]*fraction;
    }
public:
    void reset(){
        crossL.reset();
        crossR.reset();
        elevation.reset();
        left.fill(0);
        right.fill(0);
        reflections.fill(0);
        cursor=0;
    }
    void configure(double rate,const SpeakerLayout& layout){
        reset();
        // Direct paths to the nearer and farther ear, distances in cm.
        constexpr double halfEarSpacing=8.75;
        const double ipsi=std::hypot(layout.lateral()-halfEarSpacing,layout.forward());
        const double contra=std::hypot(layout.lateral()+halfEarSpacing,layout.forward());
        const double seconds=(contra-ipsi)/34300.;
        const double samples=std::clamp(seconds*rate,1.,126.);
        whole=static_cast<unsigned>(samples);
        fraction=samples-whole;
        const double centered=std::clamp(1-std::abs(layout.offset)/halfEarSpacing,0.,1.);
        crossGain=seconds>=0.000125 ? 0.12*ipsi/contra*centered : 0.;
        const double center=crossGain>0 ? 0.25/seconds : 700.;
        crossL.tune(center,1.1,rate);
        crossR.tune(center,1.1,rate);
        elevation.tune(8000,1.2,rate);
        early=static_cast<unsigned>(std::lround(0.011*rate));
        middle=static_cast<unsigned>(std::lround(0.017*rate));
        late=static_cast<unsigned>(std::lround(0.029*rate));
    }
    void apply(const StageMix& mix,double& l,double& r,double separation){
        // First-order partial XTC. Store the gated input, never the return.
        left[cursor&127]=mix.crossMask*crossL.step(l);
        right[cursor&127]=mix.crossMask*crossR.step(r);
        const double cancelL=crossGain*delayed(right);
        const double cancelR=crossGain*delayed(left);

        // Common high-frequency cue for diffuse content only.
        const double lift=0.065*mix.heightMask*elevation.step((l+r)*0.5);

        // Replace a small part of the positive spread with lateral reflections.
        reflections[cursor&8191]=mix.ambienceSide;
        const double depth=0.055*reflections[(cursor-early)&8191]
                          -0.035*reflections[(cursor-middle)&8191]
                          +0.025*reflections[(cursor-late)&8191];
        const double side=mix.width-0.045*mix.ambienceSide*separation+depth;
        l+=side+lift-cancelL;
        r+=-side+lift-cancelR;
        ++cursor;
    }
};
