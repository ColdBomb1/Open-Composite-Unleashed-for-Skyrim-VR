#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include "AFWIsolationGpuTrace.h"

namespace afw_scene_depth {
// Opt-in diagnostic timer, separate from disabled production timing. At most
// one query set outstanding: unread results are never overwritten or waited on.
// Sampling may skip frames; every sample retains its actual frame-begin time.
class TrialGpuTimer {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11Query> disjoint_,begin_,end_,renderEnd_;
    bool renderMarked_=false;
    bool open_=false,pending_=false,failed_=false;
    uint64_t origin_=0;
    afw_isolation::GpuTrace trace_;
    bool traceStarted_=false,traceAllocationFrame_=false;
public:
    struct Sample { uint64_t beginTick=0; float ms=0,renderMs=0; afw_isolation::GpuTrace::Result trace; };
    afw_isolation::TraceStart BeginTraceStatus(uint32_t seq,uint32_t eye,uint32_t phase,uint32_t attempt,bool coarse=false,bool deferIdentity=false) {
        using Start=afw_isolation::TraceStart;
        if(!context_)return Start::NoContext;
        if(failed_)return Start::TimerFailed;
        if(!open_)return Start::TimerClosed;
        if(renderMarked_)return Start::RenderComplete;
        if(traceStarted_)return Start::AlreadyStarted;
        if(eye>1||phase>3)return Start::BadMetadata;
        if(traceAllocationFrame_)return Start::PoolAllocated;
        // Allocate only in the separate diagnostic pass and omit its first
        // frame: resource creation must not masquerade as rendering cost.
        if(!trace_.Initialized()){
            if(!trace_.Init(context_.Get()))return Start::PoolFailed;
            traceAllocationFrame_=true;return Start::PoolAllocated;
        }
        trace_.Begin(seq,eye,phase,attempt,coarse,deferIdentity);traceStarted_=true;return Start::Started;
    }
    bool BindTrace(uint32_t seq,uint32_t eye,uint32_t phase,uint32_t attempt){
        return open_&&!renderMarked_&&traceStarted_&&trace_.BindFrame(seq,eye,phase,attempt);
    }
    void DiscardTrace(){trace_.Discard();traceStarted_=false;}
    bool BeginTrace(uint32_t seq,uint32_t eye,uint32_t phase,uint32_t attempt,bool coarse=false) {
        return BeginTraceStatus(seq,eye,phase,attempt,coarse)==afw_isolation::TraceStart::Started;
    }
    void TraceScope(uint32_t stage,bool enter){if(open_&&!renderMarked_&&traceStarted_)trace_.Scope(context_.Get(),stage,enter);}
    void TraceCompute(uint32_t shader,bool enter){if(open_&&!renderMarked_&&traceStarted_)trace_.Scope(context_.Get(),afw_isolation::Compute,enter,shader);}
    bool Init(ID3D11Device* device) {
        if(context_) return true;
        if(!device || failed_) return false;
        D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT,0},t{D3D11_QUERY_TIMESTAMP,0};
        if(FAILED(device->CreateQuery(&d,&disjoint_)) || FAILED(device->CreateQuery(&t,&begin_)) ||
            FAILED(device->CreateQuery(&t,&end_)) || FAILED(device->CreateQuery(&t,&renderEnd_))) { failed_=true; return false; }
        device->GetImmediateContext(&context_); return bool(context_);
    }
    bool Pending() const { return pending_; }
    bool Open() const { return open_; }
    bool Failed() const { return failed_; }
    Sample BeginFrame(uint64_t tick,bool enabled) {
        Sample result;
        if(!context_ || failed_ || open_) return result;
        if(pending_) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
            auto hr=context_->GetData(disjoint_.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_FALSE) return result;
            if(FAILED(hr)) { failed_=true; return result; }
            if(d.Disjoint || !d.Frequency) {pending_=false;trace_.Discard();}
            else {
                uint64_t b=0,e=0;
                hr=context_->GetData(begin_.Get(),&b,sizeof(b),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(hr==S_FALSE) return result;
                if(FAILED(hr)) { failed_=true; return result; }
                hr=context_->GetData(end_.Get(),&e,sizeof(e),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(hr==S_FALSE) return result;
                if(FAILED(hr)) { failed_=true; return result; }
                uint64_t render=0;
                if(renderMarked_){
                    hr=context_->GetData(renderEnd_.Get(),&render,sizeof(render),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                    if(hr==S_FALSE)return result;
                    if(FAILED(hr)){failed_=true;return result;}
                }
                afw_isolation::GpuTrace::Result traceResult;
                hr=trace_.Resolve(context_.Get(),b,render,d.Frequency,traceResult);
                if(hr==S_FALSE)return result;
                if(FAILED(hr)){failed_=true;return result;}
                pending_=false;
                if(e>b) {
                    const auto ms=1000.0*double(e-b)/double(d.Frequency);
                    if(ms>0 && ms<200) result={origin_,static_cast<float>(ms),
                        renderMarked_&&render>=b&&render<=e?static_cast<float>(1000.0*double(render-b)/double(d.Frequency)):0.0f,traceResult};
                }
            }
        }
        if(enabled) {
            origin_=tick; context_->Begin(disjoint_.Get()); context_->End(begin_.Get());
            open_=pending_=true;renderMarked_=false;traceStarted_=traceAllocationFrame_=false;
        }
        return result;
    }
    void MarkRenderComplete(){if(open_&&!renderMarked_){trace_.Seal();context_->End(renderEnd_.Get());renderMarked_=true;}}
    void EndFrame() {
        if(!open_) return;
        context_->End(end_.Get()); context_->End(disjoint_.Get()); open_=false;
    }
    void Reset() {
        EndFrame(); context_.Reset(); disjoint_.Reset(); begin_.Reset(); end_.Reset();renderEnd_.Reset();renderMarked_=false;
        pending_=failed_=traceStarted_=traceAllocationFrame_=false;trace_.Reset();
    }
};
} // namespace afw_scene_depth
