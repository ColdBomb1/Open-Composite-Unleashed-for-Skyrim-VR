#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRenderIsolation.h"

namespace afw_engine {
// Coarse timestamps enclose native calls without changing render state. The
// caller supplies a sink so transitions and failed frame joins are testable.
struct FrameScope {
    bool active=false,valid=false,confirmed=false,expectedCandidate=false;
    uint32_t sequence=0,eye=0,phase=0,attempt=0,worlds=0;
    uint32_t stage=afw_isolation::BeforeWorld;
    template<class Sink> void Begin(uint32_t seq,uint32_t e,uint32_t p,uint32_t a,Sink sink,bool sceneAllPhases=false) {
        active=valid=true;confirmed=false;worlds=0;sequence=seq;eye=e;phase=p;attempt=a;
        expectedCandidate=p<4&&(sceneAllPhases||p==1||p==2);
        stage=afw_isolation::BeforeWorld;sink(stage,true);
    }
    template<class Sink> void Fail(Sink sink) {
        if(active){valid=false;sink(afw_isolation::StageCount,true);}
    }
    template<class Sink> void WorldBegin(Sink sink) {
        if(!active)return;
        if(++worlds!=1||stage!=afw_isolation::BeforeWorld){Fail(sink);return;}
        sink(stage,false);stage=afw_isolation::OtherWorld;sink(stage,true);
    }
    template<class Sink> void Confirm(uint32_t seq,uint32_t e,uint32_t p,uint32_t a,bool candidate,Sink sink) {
        if(!active)return;
        confirmed=seq==sequence&&e==eye&&p==phase&&a==attempt&&candidate==expectedCandidate;
        if(!confirmed)Fail(sink);
    }
    // Native timing starts before the world frame identity is observed. Bind
    // once at the single world invocation in this same player-view call.
    template<class Sink> bool BindWorld(uint32_t seq,uint32_t e,uint32_t p,uint32_t a,bool candidate,Sink sink){
        if(!active||!valid||confirmed||worlds!=1||stage!=afw_isolation::OtherWorld||e>1||phase!=p||attempt!=a){Fail(sink);return false;}
        sequence=seq;eye=e;Confirm(seq,e,p,a,candidate,sink);return valid&&confirmed;
    }
    template<class Sink> void WorldEnd(Sink sink) {
        if(!active)return;
        if(stage!=afw_isolation::OtherWorld||!confirmed){Fail(sink);return;}
        sink(stage,false);stage=afw_isolation::AfterWorld;sink(stage,true);
    }
    template<class Sink> void End(Sink sink) {
        if(!active)return;
        if(worlds!=1||stage!=afw_isolation::AfterWorld||!confirmed)Fail(sink);
        sink(stage,false);active=false;
    }
};
}
