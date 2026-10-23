#pragma once
#include "AFWNativeScreenPass.h"
#include "AFWNativeRasterStateAudit.h"

namespace afw_compact_trial {
// Reuse one diagnostic instance, releasing its images after each stage. The
// eight-stage HDR audit has a separate, enforced aggregate readback ceiling.
class NativeScreenAudit {
    NativeScreenPass repeat_;
    JSON stages_=JSON::array(),active_=nullptr,initial_=nullptr;
    uint64_t readbackBytes_=0;
    static constexpr uint64_t ReadbackLimit=2ull*1024*1024*1024;
    bool failed_=false;
    bool readbacks_=true;
    bool referenceEnabled_=true;
public:
    void EnableReadbacks(bool enabled){readbacks_=enabled;repeat_.EnableReadbacks(enabled);}
    void EnableReference(bool enabled){referenceEnabled_=enabled;repeat_.EnableReference(enabled);}
    bool SetEyes(afw_compact_work::Eyes eyes){return repeat_.SetEyes(eyes);}
    void Reset(){repeat_.Reset();stages_=JSON::array();active_=initial_=nullptr;readbackBytes_=0;failed_=false;}
    bool Begin(ID3D11DeviceContext* c,const std::string& key){
        if(!referenceEnabled_)return true;
        if(failed_||!active_.is_null()||readbackBytes_>=ReadbackLimit)return false;
        repeat_.Reset();if(!repeat_.LimitReadback(ReadbackLimit-readbackBytes_))return false;
        repeat_.EnableReadbacks(readbacks_);
        active_={{"stage",key},{"states",JSON::object()}};
        if(readbacks_){initial_=NativeRasterStateAudit::Capture(c);active_["states"]["initial"]=initial_;}
        return true;
    }
    void Check(ID3D11DeviceContext* c,const char* phase){
        // The state audit reads every bound graphics CB through a staging Map.
        // Disabling image comparisons must disable these blocking reads too.
        if(!referenceEnabled_||!readbacks_)return;
        auto state=NativeRasterStateAudit::Capture(c);
        active_["states"][phase]=NativeRasterStateAudit::Compare(initial_,state);
        if(std::string_view(phase)=="afterValidation")active_["states"]["validated"]=std::move(state);
    }
    template<class Resolver>
    bool Repeat(ID3D11DeviceContext* c,const std::string& name,const JSON& state,const JSON& command,
        UINT width,UINT height,Resolver resolve,UINT target,const NativeScreenPass& earlier){
        if(!referenceEnabled_)return true;
        if(active_.is_null()||failed_)return false;
        if(!repeat_.Replay(c,name,state,command,{},0,width,height,resolve,{},target)){failed_=true;return false;}
        Check(c,"afterRepeat");
        active_["inputs"]=repeat_.CompareInputs(c,earlier);
        active_["earlierReference"]=repeat_.CompareOutput(c,active_["stage"].get<std::string>(),earlier);
        return true;
    }
    template<class Resolver>
    bool Capture(ID3D11DeviceContext* c,Resolver resolve){
        if(!referenceEnabled_)return true;
        if(active_.is_null()||failed_)return false;
        if(!repeat_.Capture(c,active_["stage"].get<std::string>(),resolve)){failed_=true;return false;}
        active_["results"]=repeat_.Results(c);active_["report"]=repeat_.Report();
        readbackBytes_+=active_["report"]["readbackBytes"].get<uint64_t>();
        stages_.push_back(std::move(active_));active_=initial_=nullptr;
        repeat_.Reset();return readbackBytes_<=ReadbackLimit;
    }
    JSON Report()const{return {{"stages",stages_},{"failed",failed_},{"unfinished",!active_.is_null()},
        {"referenceEnabled",referenceEnabled_},{"stateAuditEnabled",referenceEnabled_&&readbacks_},
        {"readbackBytes",readbackBytes_},{"readbackBudget",ReadbackLimit},{"referenceUsedByProduction",false},{"performanceMeasured",false}};}
};
}
