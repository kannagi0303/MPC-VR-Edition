// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace edition::osd {
// One-based atlas rows, shared with EditionBadges.cs and PlaybackBadges.hlsl.
enum class Kind : unsigned { None, Sr, Dlaa, Vsr, Mfg, Flow, Tone, Memory, Color, Skin, Flat };
constexpr unsigned Bit(Kind k) { return 1u << unsigned(k); }
struct Size {
    int w=0, h=0;
    bool operator==(const Size&) const = default;
    explicit operator bool() const { return w>0 && h>0; }
};
struct Badge {
    Kind kind{};
    Size input{}, output{};
    int target=0, sourceFps=0; // nominal rates, locked together at page entry
};
inline int RoundedFps(double fps) {
    return std::isfinite(fps) && fps>=1.0 && fps<=1000.0 ? int(std::lround(fps)) : 0;
}
inline int CadenceTarget(double source, double refresh, unsigned multiplier) {
    if (multiplier<2 || !RoundedFps(source) || !RoundedFps(refresh)) return 0;
    const int to=RoundedFps((std::min)(source*multiplier,refresh));
    return to>RoundedFps(source) ? to : 0;
}
inline Badge ScaleBadge(Size in, Size out, bool dlss) {
    if (!in || !out || out.w<in.w || out.h<in.h) return {};
    if (in==out) return dlss ? Badge{Kind::Dlaa,in,out} : Badge{};
    return {dlss ? Kind::Sr : Kind::Vsr,in,out};
}
inline int Resolution(Size s) {
    if (s.w==3840 && s.h==2160) return -4;
    if (s.w==7680 && s.h==4320) return -8;
    return s.h;
}
struct Page {
    Badge first{}, second{}, third{};
    uint64_t start=0;
    unsigned corner=1;
    unsigned Count() const { return third.kind!=Kind::None ? 3 : second.kind!=Kind::None ? 2 : 1; }
};

// Freeze the predicted route once per run. The first presentation after the
// logo starts a continuous timeline; no activation probes or late replays.
class Sequence {
    std::array<Badge,7> slots{};
    unsigned count=0;
    uint64_t epoch=0;
    bool started=false;
public:
    // PlaybackBadges.hlsl: 500 ms entrance, 2700 ms readable, 500 ms exit.
    static constexpr unsigned PageMs=3700;
    void Plan(const std::array<Badge,7>& predicted) {
        *this={};
        unsigned seen=0;
        for (const auto& b:predicted) {
            if (b.kind==Kind::None || (seen & Bit(b.kind))) continue;
            slots[count++]=b;
            seen|=Bit(b.kind);
        }
    }
    Page Next(uint64_t now, unsigned corner) {
        if (!corner) count=0;
        if (!count) return {};
        if (!started) { epoch=now; started=true; }
        const auto index=(now-epoch)/PageMs;
        if (index*3>=count) { count=0; return {}; }
        const size_t i=size_t(index*3);
        return {slots[i],i+1<count ? slots[i+1] : Badge{},i+2<count ? slots[i+2] : Badge{},
                epoch+index*PageMs,corner};
    }
};
} // namespace edition::osd
