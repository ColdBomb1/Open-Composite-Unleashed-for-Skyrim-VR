#pragma once
#include <Windows.h>
#include "AFWEngineEyeShader.h"
#include "AFWBatchSchedule.h"
#include "AFWSceneEye.h"
#include "AFWFrameScope.h"
#include "AFWEarlyDepthAudit.h"
#include "AFWDepthEye.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRenderIsolation.h"
namespace afw_engine {
class IsolationClient {
    static inline afw_isolation::ReadFn read_=nullptr;
    static inline afw_isolation::SelectFn select_=nullptr;
    static inline bool resolved_=false,mode_=false;
    static inline afw_isolation::TraceFn trace_=nullptr;
    static inline afw_isolation::TraceFn frameTrace_=nullptr;
    static inline afw_isolation::FrameTraceStatusFn frameTraceStatus_=nullptr;
    static inline afw_isolation::FrameTimingOwnerFn frameTimingOwner_=nullptr;
    static inline afw_isolation::EarlyEyeFn earlyEye_=nullptr;
    static inline afw_isolation::ScopeFn scope_=nullptr;
    static inline afw_isolation::ComputeScopeFn computeScope_=nullptr;
    static inline thread_local bool tracing_=false;
    static inline thread_local uint32_t traceSeq_=0;
    static inline thread_local bool coarse_=false;
public:
    static bool Mode() {
        if(!resolved_)if(auto module=GetModuleHandleW(L"openvr_api.dll")){
            read_=reinterpret_cast<afw_isolation::ReadFn>(GetProcAddress(module,afw_isolation::ReadExport));
            select_=reinterpret_cast<afw_isolation::SelectFn>(GetProcAddress(module,afw_isolation::SelectExport));
            trace_=reinterpret_cast<afw_isolation::TraceFn>(GetProcAddress(module,afw_isolation::TraceExport));
            frameTrace_=reinterpret_cast<afw_isolation::TraceFn>(GetProcAddress(module,afw_isolation::FrameTraceExport));
            frameTraceStatus_=reinterpret_cast<afw_isolation::FrameTraceStatusFn>(GetProcAddress(module,afw_isolation::FrameTraceStatusExport));
            frameTimingOwner_=reinterpret_cast<afw_isolation::FrameTimingOwnerFn>(GetProcAddress(module,afw_isolation::FrameTimingOwnerExport));
            earlyEye_=reinterpret_cast<afw_isolation::EarlyEyeFn>(GetProcAddress(module,afw_isolation::EarlyEyeExport));
            scope_=reinterpret_cast<afw_isolation::ScopeFn>(GetProcAddress(module,afw_isolation::ScopeExport));
            computeScope_=reinterpret_cast<afw_isolation::ComputeScopeFn>(GetProcAddress(module,afw_isolation::ComputeScopeExport));
            afw_isolation::Frame f;mode_=read_&&select_&&read_(&f)&&f.mode;resolved_=true;
        }
        return mode_;
    }
    static bool TraceAvailable(){return Mode()&&trace_&&scope_&&computeScope_;}
    static bool FrameTraceAvailable(){return TraceAvailable()&&frameTimingOwner_;}
    static bool NativeTimingOwner(bool acquire){return Mode()&&frameTimingOwner_&&frameTimingOwner_(acquire);}
    static bool EarlyEyeAvailable(){return Mode()&&earlyEye_;}
    static bool EarlyEye(afw_isolation::EarlyEyeOp op,afw_isolation::EarlyEye& eye){return EarlyEyeAvailable()&&earlyEye_(op,&eye);}
    static void LocalTrace(bool active){tracing_=active;coarse_=true;}
    static afw_isolation::TraceStart BeginFrameTrace(uint32_t seq,uint32_t eye,uint32_t phase,uint32_t attempt){
        coarse_=true;traceSeq_=seq;
        const auto status=TraceAvailable()&&frameTraceStatus_?frameTraceStatus_(seq,eye,phase,attempt):afw_isolation::TraceStart::Disabled;
        tracing_=status==afw_isolation::TraceStart::Started;return status;
    }
    static void BeginTrace(bool sample,uint32_t seq,uint32_t eye,uint32_t phase,uint32_t attempt,bool coarse=false){
        coarse_=coarse;auto begin=coarse?frameTrace_:trace_;
        tracing_=sample&&TraceAvailable()&&begin&&begin(seq,eye,phase,attempt);traceSeq_=seq;
    }
    static void Scope(uint32_t stage,bool enter){
        if(tracing_&&!coarse_)scope_(traceSeq_,stage,enter);
    }
    static void ComputeScope(uint32_t shader,bool enter){if(tracing_&&!coarse_)computeScope_(traceSeq_,shader,enter);}
    static bool Tracing(){return tracing_;}
    static void InvalidateTrace(uint32_t seq){if(scope_)scope_(seq,afw_isolation::StageCount,true);}
    static bool Read(afw_isolation::Frame& f){return Mode()&&read_(&f)&&f.enabled;}
    static bool Select(uint32_t seq,uint32_t eye,bool candidate){return Mode()&&select_(seq,eye,candidate);}
};
class TraceScope {
    uint32_t stage_;
    bool enabled_;
public:
    explicit TraceScope(uint32_t stage,bool enabled=true):stage_(stage),enabled_(enabled){if(enabled_)IsolationClient::Scope(stage_,true);}
    ~TraceScope(){if(enabled_)IsolationClient::Scope(stage_,false);}
};
inline void RestoreNativeStereoGpu(uint8_t cachedStereo,uint32_t& dirtyFlags,void(*flush)(bool),bool compute) {
    if(!cachedStereo){dirtyFlags|=0x400;flush(compute);}
}

// Measurement windows restart on actual readiness/shader changes. This never
// delays rendering and never changes the per-draw qualification rules.
struct ProfileWindow {
    uint32_t frames=0,attempt=0;
    uint32_t vs=0,ps=0,epoch=0;bool observed=false;
    bool Complete() const {return frames>=1024;}
    uint32_t Phase() const {return frames/256;}
    bool Interrupt() {
        if(Complete()||!observed)return false;
        frames=0;observed=false;++attempt;return true;
    }
    bool ObserveShaders(uint32_t vertex,uint32_t pixel,uint32_t discovery=0) {
        const bool changed=observed&&!Complete()&&(vs!=vertex||ps!=pixel||epoch!=discovery);
        if(changed)Interrupt();
        vs=vertex;ps=pixel;epoch=discovery;observed=true;return changed;
    }
    void Advance(){if(frames<1040)++frames;}
};

// Request the next eye only after a trace actually starts. A periodic request
// against an independently busy timer can alias forever to one eye. During
// attribution, arm the timer only for requested frames, then drain it idle.
struct TraceSampler {
    static constexpr uint32_t Quota=6,Spacing=17;
    std::array<std::array<uint32_t,2>,4> accepted{};
    std::array<uint32_t,4> due{};
    bool Wants(uint32_t phase,uint32_t eye,uint32_t frame)const {
        return phase<4&&eye<2&&frame>=due[phase]&&accepted[phase][eye]<Quota&&
            accepted[phase][eye]<=accepted[phase][1-eye];
    }
    void Accepted(uint32_t phase,uint32_t eye,uint32_t frame){
        if(phase<4&&eye<2){++accepted[phase][eye];due[phase]=frame+Spacing;}
    }
};

// One pending pipeline-statistics query, no GPU wait or Flush. Total app GPU
// timing comes from OC's existing completed-query export, avoiding a second
// timestamp-disjoint query inside the production frame timer.
class WorldTimer {
    Ptr<ID3D11Query> stats_;
    Ptr<ID3D11DeviceContext> context_;
    bool pending_=false,open_=false,failed_=false;
    uint32_t seq_=0,eye_=0,phase_=0;bool candidate_=false;
    uint64_t eligible_=0,mono_=0,confirmed_=0;LARGE_INTEGER cpuBegin_{};double cpuMs_=0;
public:
    void Discard() {
        // A previous attempt's asynchronous result must never enter the next.
        if(open_)return;
        stats_.Reset();context_.Reset();pending_=false;
    }
    void Begin(ID3D11DeviceContext* context,bool sample,uint32_t seq,uint32_t eye,uint32_t phase,bool candidate) {
        if(failed_||open_)return;
        if(context_ && context_.Get()!=context){failed_=true;return;}
        if(pending_) {
            D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};
            const auto hr=context_->GetData(stats_.Get(),&stats,sizeof(stats),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(FAILED(hr)){failed_=true;SKSE::log::warn("AFW EngineEye profiler failed hr={:x}",uint32_t(hr));return;}
            if(hr==S_FALSE)return;
            pending_=false;
            SKSE::log::info("AFW EngineEye sample seq={} eye={} phase={} candidate={} worldCpuMs={:.5f} iaVertices={} iaPrimitives={} vs={} gs={} ps={} eligible={} mono={} confirmedMono={}",
                seq_,eye_,phase_,candidate_,cpuMs_,stats.IAVertices,stats.IAPrimitives,stats.VSInvocations,stats.GSInvocations,stats.PSInvocations,eligible_,mono_,confirmed_);
        }
        if(!sample)return;
        if(!context_) {
            Ptr<ID3D11Device> device;context->GetDevice(&device);
            D3D11_QUERY_DESC s{D3D11_QUERY_PIPELINE_STATISTICS,0};
            if(FAILED(device->CreateQuery(&s,&stats_))){failed_=true;return;}
            context_=context;
        }
        seq_=seq;eye_=eye;phase_=phase;candidate_=candidate;
        context->Begin(stats_.Get());QueryPerformanceCounter(&cpuBegin_);open_=true;
    }
    void End(uint64_t eligible,uint64_t mono,uint64_t confirmed=0) {
        if(!open_)return;
        LARGE_INTEGER end{},frequency{};QueryPerformanceCounter(&end);QueryPerformanceFrequency(&frequency);
        cpuMs_=1000.0*double(end.QuadPart-cpuBegin_.QuadPart)/double(frequency.QuadPart);
        eligible_=eligible;mono_=mono;confirmed_=confirmed;context_->End(stats_.Get());open_=false;pending_=true;
    }
};

class EyeScope {
    ID3D11DeviceContext* context_=nullptr;bool* stereo_=nullptr;
    Ptr<ID3D11Buffer> oldVS_,oldPS_;
    void(*restoreGpu_)(bool)=nullptr;
public:
    EyeScope(ID3D11DeviceContext* context,bool* stereo,ID3D11Buffer* selected,void(*restoreGpu)(bool)=nullptr) {
        if(!context||!stereo||!*stereo||!selected)return;
        context_=context;stereo_=stereo;restoreGpu_=restoreGpu;
        context->VSGetConstantBuffers(7,1,&oldVS_);context->PSGetConstantBuffers(7,1,&oldPS_);
        context->VSSetConstantBuffers(7,1,&selected);context->PSSetConstantBuffers(7,1,&selected);
        *stereo_=false; // Original engine helper now chooses DrawIndexed itself.
    }
    ~EyeScope() {
        if(!context_)return;
        *stereo_=true;
        ID3D11Buffer* vs=oldVS_.Get();ID3D11Buffer* ps=oldPS_.Get();
        context_->VSSetConstantBuffers(7,1,&vs);context_->PSSetConstantBuffers(7,1,&ps);
        // Restore through the engine (including the existing CS hook chain),
        // not by lying to its cached byte. A following direct CS/UI pass may
        // consume b13 without another native draw-helper state flush.
        if(restoreGpu_)restoreGpu_(false);
    }
    EyeScope(const EyeScope&)=delete;
    EyeScope& operator=(const EyeScope&)=delete;
};

}
