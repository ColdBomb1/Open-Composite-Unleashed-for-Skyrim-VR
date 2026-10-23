#pragma once
#include <array>
#include <cstdint>

namespace afw_native_mirror {
// Evidence that both query entry points were monitored throughout an interval.
// Installation after an interval began cannot establish its missing history.
struct QueryCoverage {
    std::array<uintptr_t,2> entries{};
    uint64_t begins=0,ends=0,coveredEntryChanges=0,coverageSerial=0;
    const char* uncertaintyReason=nullptr;
    std::array<uintptr_t,2> firstExpected{},firstObserved{};
    uint64_t firstBegins=0,firstEnds=0;
    bool uncertain=false;
    void MarkUncertain(const char* reason,std::array<uintptr_t,2> observed){
        if(!uncertain){uncertaintyReason=reason;firstExpected=entries;
            firstObserved=observed;firstBegins=begins;firstEnds=ends;}
        uncertain=true;
    }
    template<class InstalledAt>void Observe(std::array<uintptr_t,2> observed,
        uint64_t latestInstallation,const InstalledAt& installedAt,const char* where){
        if(entries!=observed){
            bool covered=true;
            for(unsigned kind=0;kind<2;++kind){
                const auto installed=installedAt(kind,observed[kind]);
                covered&=installed!=0&&installed<=coverageSerial;
            }
            if(covered){entries=observed;++coveredEntryChanges;}
            else MarkUncertain(where,observed);
        }
        if(!uncertain)coverageSerial=latestInstallation;
    }
};
}
