// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../Source/Edition/FeatureOsd.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <limits>

void TestFeatureOsd() {
    using namespace edition::osd;
    assert(Resolution({3840,2160})==-4 && Resolution({2160,3840})==3840);
    assert(Resolution({7680,4320})==-8 && Resolution({1920,1080})==1080);
    assert(ScaleBadge({1280,720},{3840,2160},true).kind==Kind::Sr);
    assert(ScaleBadge({1280,720},{3840,2160},false).kind==Kind::Vsr);
    assert(ScaleBadge({3840,2160},{1980,1114},true).kind==Kind::None);
    assert(ScaleBadge({3840,2160},{3840,2160},true).kind==Kind::Dlaa);
    assert(ScaleBadge({3840,2160},{3840,2160},false).kind==Kind::None);
    assert(ScaleBadge({0,0},{3840,2160},true).kind==Kind::None);
    assert(!CadenceTarget(30,60,1) && !CadenceTarget(60,60,2));
    assert(!CadenceTarget(std::numeric_limits<double>::infinity(),60,2));
    for(double fps:{23.976,24.,25.,29.97,30.,50.,60.}) for(int hz:{60,90,120,144})
        for(unsigned cap=2;cap<=6;++cap) {
            int expected=int(std::round(std::min(double(hz),fps*cap)));
            assert(CadenceTarget(fps,hz,cap)==(expected>std::round(fps)?expected:0));
        }

    for(unsigned mask=0;mask<128;mask++) {
        Sequence seq;
        std::array<Badge,7> active{};
        unsigned expected=0,shown=0;
        for(unsigned i=0;i<7;i++) if(mask&(1u<<i)) {
            active[i].kind=Kind(i+4);
            expected|=Bit(active[i].kind);
        }
        seq.Plan(active);
        for(unsigned i=0;i<3;i++) {
            const auto t=5000+i*Sequence::PageMs;
            auto p=seq.Next(t,1);
            if (p.first.kind==Kind::None) break;
            assert(p.start==t && seq.Next(t+Sequence::PageMs-1,3).start==t);
            unsigned used=0;
            for(auto b:{p.first,p.second,p.third}) if(b.kind!=Kind::None) {
                assert(!(shown&Bit(b.kind)));
                shown|=Bit(b.kind); ++used;
            }
            assert(used==p.Count());
        }
        assert(shown==expected);
        assert(seq.Next(5000+3*Sequence::PageMs,2).first.kind==Kind::None);
        assert(seq.Next(30000,4).first.kind==Kind::None);
    }
    std::cout<<"PASS FeatureOsd: 128 combinations, dimensions, cadence and single display\n";
}
#ifdef FEATURE_OSD_STANDALONE
int main(){TestFeatureOsd();}
#endif
