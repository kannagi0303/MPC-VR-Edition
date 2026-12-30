#pragma once
#include "AudioControlSettings.h"

namespace CalibrationPageSync {
    struct Snapshot {
        AudioControl::Settings settings;
        bool enabled=CalibrationStore::defaultEnabled;
        ULONGLONG revision=0;
    };

    enum class Result { Merged, Conflict, Invalid };

    // Compare editable values, not storage offsets. For example, adjusting ear
    // height changes the Cartesian coordinates, but not the two ear distances.
    inline Result merge(const Snapshot& baseline,const Snapshot& edit,const Snapshot& latest,
                        Snapshot& output,bool allowConflict=false){
        double before[AudioControl::count],local[AudioControl::count],saved[AudioControl::count];
        AudioControl::encode(baseline.settings,before);
        AudioControl::encode(edit.settings,local);
        AudioControl::encode(latest.settings,saved);
        const auto equal=[](unsigned i,double a,double b){
            return i==13 || i==14 ? std::abs(a-b)<1e-9 : a==b;
        };
        const auto changedDrivers=[&](const double* data){
            return !std::equal(before+20,before+AudioControl::count,data+20);
        };
        // Inserting/removing a driver can shift every later index. Never
        // silently reassign a diameter edit to a different physical driver.
        const bool collision=(local[19]!=before[19] && changedDrivers(saved)) ||
                             (saved[19]!=before[19] && changedDrivers(local)) ||
                             (saved[19]!=before[19] && local[19]!=before[19]);
        const bool driverConflict=collision &&
            !std::equal(local+19,local+AudioControl::count,saved+19);
        if(driverConflict && !allowConflict)return Result::Conflict;
        for(unsigned i=0;i<AudioControl::count;++i){
            if(i>=19 && driverConflict){saved[i]=local[i];continue;}
            if(equal(i,before[i],local[i]))continue;
            if(!allowConflict && !equal(i,before[i],saved[i]) && !equal(i,local[i],saved[i]))
                return Result::Conflict;
            saved[i]=local[i];
        }
        Snapshot merged=latest;
        if(!AudioControl::decode(saved,latest.settings,merged.settings))return Result::Invalid;
        if(edit.enabled!=baseline.enabled)merged.enabled=edit.enabled;
        output=merged;
        return Result::Merged;
    }
}
