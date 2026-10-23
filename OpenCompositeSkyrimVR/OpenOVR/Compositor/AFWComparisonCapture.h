#pragma once
#include "AFWRuntimeGpuTimer.h"
#include <iomanip>
#include <locale>
#include <sstream>
#include <memory>

namespace afw_runtime {
// Fixed storage: collecting a query result never allocates or writes to disk.
// 3072 exceeds six phases * 2400 maximum frames / five-frame sampling cadence.
// Format only after comparison termination and the last pending query resolves.
template<size_t Capacity=3072> class ComparisonCapture {
    // Allocate once during construction, never while recording. An array-new
    // loop avoids MSVC expanding thousands of Result initializers at compile time.
    std::unique_ptr<GpuTimer::Result[]> rows_{new GpuTimer::Result[Capacity]};
    size_t size_=0,dropped_=0;
public:
    bool Add(const GpuTimer::Result& r){
        if(size_==Capacity){++dropped_;return false;}
        rows_[size_++]=r;return true;
    }
    void Clear(){size_=dropped_=0;}
    bool Empty()const{return size_==0&&dropped_==0;}
    std::string FormatAndClear(){
        std::ostringstream out;out.imbue(std::locale::classic());out<<std::fixed<<std::setprecision(6);
        for(size_t n=0;n<size_;++n){const auto& r=rows_[n];
            const char* family=r.workSample?"Work":"Compare";
            const auto identity=[&]{out<<" seq="<<r.sequence<<" eye="<<r.eye<<" phase="<<r.phase;};
            out<<"AFW "<<family<<" frame";identity();
            out<<" mode="<<(r.native?"native":"afw")<<" valid="<<r.valid<<" reason="<<r.reason<<" phaseFrame="<<r.phaseFrame<<" modeFrame="<<r.modeFrame;
            if(r.workSample)out<<" countersValid="<<r.workValid<<" excludedFromTiming=1";
            out<<" failures="<<r.failures<<" markers="<<r.markers
                <<" renderMs="<<r.render<<" totalMs="<<r.total<<" pacingMs="<<r.inclusive[Pacing];
            out<<" build=V79\n";
            if(!r.valid)continue;
            if(!r.workSample)for(uint32_t i=0;i<CoreCount;++i){
                out<<"AFW Compare stage";identity();out<<" stage="<<Names[i]
                    <<" exclusiveMs="<<r.exclusive[i]<<" inclusiveMs="<<r.inclusive[i]<<" calls="<<r.calls[i]<<'\n';
            }
            out<<"AFW "<<family<<" cpu frame";identity();out<<" mode="<<(r.native?"native":"afw")
                <<" renderMs="<<r.cpuRender<<" totalMs="<<r.cpuTotal<<" pacingMs="<<r.cpuInclusive[Pacing]<<" build=V79\n";
            double cpuRenderChildren=0;
            for(uint32_t i=CoreCount;i<Count;++i)cpuRenderChildren+=r.cpuExclusive[i];
            for(uint32_t i=0;i<CoreCount;++i){
                out<<"AFW "<<family<<" cpu stage";identity();out<<" stage="<<Names[i]
                    <<" exclusiveMs="<<(r.cpuExclusive[i]+(i==Render?cpuRenderChildren:0))<<" inclusiveMs="<<r.cpuInclusive[i]<<'\n';
            }
            if(r.workSample)for(uint32_t i=0;i<Count;++i){
                if(i!=Render&&i!=Pacing&&i<CoreCount)continue;
                out<<"AFW Work render stage";identity();out<<" stage="<<Names[i]
                    <<" exclusiveMs="<<r.exclusive[i]<<" inclusiveMs="<<r.inclusive[i]<<" calls="<<r.calls[i]
                    <<" cpuExclusiveMs="<<r.cpuExclusive[i]<<" cpuInclusiveMs="<<r.cpuInclusive[i]<<'\n';
            }
            if(r.workSample)for(uint32_t i=0;i<r.detailCount;++i){const auto& detail=r.details[i];
                out<<"AFW Work render detail";identity();out<<" stage="<<Names[detail.stage]<<" id="<<detail.id
                    <<" exclusiveMs="<<detail.gpu<<" cpuExclusiveMs="<<detail.cpu<<" calls="<<detail.calls<<'\n';
            }
            if(!r.workSample||!r.workValid)continue;
            const D3D11_QUERY_DATA_PIPELINE_STATISTICS* work[]={&r.renderWork,&r.compositorWork};
            for(unsigned i=0;i<2;++i){const auto& w=*work[i];
                out<<"AFW Work counters";identity();out<<" interval="<<(i?"compositor":"render")
                    <<" iaVertices="<<w.IAVertices<<" iaPrimitives="<<w.IAPrimitives<<" vs="<<w.VSInvocations
                    <<" gs="<<w.GSInvocations<<" gsPrimitives="<<w.GSPrimitives<<" clipIn="<<w.CInvocations
                    <<" clipOut="<<w.CPrimitives<<" ps="<<w.PSInvocations<<" hs="<<w.HSInvocations
                    <<" ds="<<w.DSInvocations<<" cs="<<w.CSInvocations<<'\n';
            }
        }
        out<<"AFW Compare capture records="<<size_<<" dropped="<<dropped_<<" deferred=1 build=V79\n";
        Clear();return out.str();
    }
};
}
