#pragma once
#include "AFWRuntimeProfile.h"
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <memory>

namespace afw_runtime {
// One outstanding sample; no Flush, spinning, or blocking query reads. All
// timestamps share one disjoint interval. Exclusive stage times sum to total;
// inclusive times describe containers and must not be added to their children.
class GpuTimer {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    // V84: bounded per-issued-draw timestamps on diagnostic frames only.
    // Ordinary comparison frames still emit the same markers and quotas.
    static constexpr uint32_t Capacity=16384;
    static constexpr uint32_t DetailCapacity=1024;
    struct Detail {uint32_t stage=0,id=0,calls=0;double gpu=0,cpu=0;};
    std::array<Detail,DetailCapacity> details_{};
    uint32_t detailCount_=0;
    std::array<uint32_t,16> detailStack_{};
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11Query> disjoint_;
    struct Event {uint32_t stage=Render,detail=UINT32_MAX;};
    // Allocate once during Init. A dense diagnostic must not enlarge the game
    // render-thread stack, including Poll's readback and Reset's temporary.
    struct Storage {
        std::array<Ptr<ID3D11Query>,Capacity> queries;
        std::array<int64_t,Capacity> cpuTicks{};
        std::array<uint64_t,Capacity> ticks{};
        std::array<Event,Capacity> events{};
        std::array<uint32_t,Capacity> masks{};
    };
    std::unique_ptr<Storage> storage_;
    // Work-counter samples are diagnostic only and are excluded from the
    // comparison quota/averages by the caller. Keep ordinary timing unchanged.
    std::array<Ptr<ID3D11Query>,2> workQueries_;
    int64_t cpuFrequency_=0;
    bool workSample_=false,workAvailable_=false;
    int workOpen_=-1;
    uint32_t workEnded_=0;
    std::array<Stage,16> stack_{};
    uint32_t size_=0,depth_=0,playerEnd_=0,renderEnd_=0,owner_=0;
    bool open_=false,pending_=false,valid_=false,submitted_=false,failed_=false;
    bool native_=false;
    uint32_t phase_=UINT32_MAX,failures_=0,phaseFrame_=0,modeFrame_=0;
    Identity identity_;
    std::array<uint32_t,Count> calls_{};
    std::array<uint32_t,2> accepted_{};
    uint64_t attempts_=0;
    void Stamp(){
        if(!open_)return;
        if(size_>=Capacity){Fail(1);return;}
        storage_->events[size_].stage=stack_[depth_];
        storage_->events[size_].detail=detailStack_[depth_];
        uint32_t mask=0;for(uint32_t i=0;i<=depth_;++i)mask|=1u<<stack_[i];
        LARGE_INTEGER cpu{};if(!QueryPerformanceCounter(&cpu))Fail(1024);
        storage_->cpuTicks[size_]=cpu.QuadPart;
        storage_->masks[size_]=mask;context_->End(storage_->queries[size_].Get());++size_;
    }
public:
    static constexpr uint32_t QuotaPerEye=96;
    struct Result {
        bool present=false,valid=false,disjoint=false;uint32_t sequence=0,eye=2,markers=0;
        const char* reason="none";
        bool native=false;uint32_t phase=UINT32_MAX,failures=0,phaseFrame=0,modeFrame=0;
        double total=0,player=0,render=0;
        std::array<double,Count> exclusive{},inclusive{};
        std::array<uint32_t,Count> calls{};
        double cpuTotal=0,cpuRender=0;
        std::array<double,Count> cpuExclusive{},cpuInclusive{};
        bool workSample=false,workValid=false;
        uint32_t detailCount=0;std::array<Detail,DetailCapacity> details{};
        D3D11_QUERY_DATA_PIPELINE_STATISTICS renderWork{},compositorWork{};
    };
    bool Init(ID3D11Device* device){
        if(context_)return true;if(!device||failed_)return false;
        storage_=std::make_unique<Storage>();
        D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT,0},t{D3D11_QUERY_TIMESTAMP,0};
        if(FAILED(device->CreateQuery(&d,&disjoint_))){failed_=true;return false;}
        for(auto& q:storage_->queries)if(FAILED(device->CreateQuery(&t,&q))){failed_=true;return false;}
        LARGE_INTEGER frequency{};
        if(!QueryPerformanceFrequency(&frequency)||frequency.QuadPart<=0){failed_=true;return false;}
        cpuFrequency_=frequency.QuadPart;
        D3D11_QUERY_DESC work{D3D11_QUERY_PIPELINE_STATISTICS,0};
        workAvailable_=true;
        for(auto& q:workQueries_)if(FAILED(device->CreateQuery(&work,&q)))workAvailable_=false;
        if(!workAvailable_)for(auto& q:workQueries_)q.Reset();
        // Query creation is device work and can run on the setup thread.
        // Acquire the immediate-context owner only when rendering begins.
        device->GetImmediateContext(&context_);return bool(context_);
    }
    bool Open()const{return open_&&owner_==GetCurrentThreadId();}
    // Detailed render timestamps exist only on already excluded work-counter
    // samples. Ordinary comparison frames retain their original marker stream.
    bool RenderStagesActive()const{return Open()&&workSample_&&!renderEnd_;}
    bool RenderStageMark(Stage stage,bool enter){
        if(stage<CoreCount||stage>=Count||!RenderStagesActive())return false;
        StageMark(stage,enter);return valid_;
    }
    bool RenderDetailMark(Stage stage,uint32_t id,bool enter){
        if(stage<CoreCount||stage>=Count||!RenderStagesActive())return false;
        if(!enter){
            if(!depth_||stack_[depth_]!=stage||detailStack_[depth_]>=detailCount_||
                details_[detailStack_[depth_]].id!=id){Fail(2048);return false;}
            --depth_;Stamp();return valid_;
        }
        uint32_t index=0;
        for(;index<detailCount_;++index)if(details_[index].stage==stage&&details_[index].id==id)break;
        if(index==detailCount_){if(detailCount_==DetailCapacity){Fail(4096);return false;}
            details_[detailCount_++]={uint32_t(stage),id,0,0,0};}
        if(depth_+1>=stack_.size()){Fail(256);return false;}
        stack_[++depth_]=stage;detailStack_[depth_]=index;
        ++calls_[stage];++details_[index].calls;Stamp();return valid_;
    }
    bool Pending()const{return pending_;}
    uint32_t Owner()const{return owner_;}
    bool WorkAvailable()const{return workAvailable_;}
    bool Complete()const{return accepted_[0]>=QuotaPerEye&&accepted_[1]>=QuotaPerEye;}
    void Fail(uint32_t bit=2){if(Open()){valid_=false;failures_|=bit;}}
    Result Poll(){
        Result r;if(!pending_||open_||failed_||owner_!=GetCurrentThreadId())return r;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
        auto hr=context_->GetData(disjoint_.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(hr==S_FALSE)return r;
        if(FAILED(hr)){failed_=true;return r;}
        auto& ticks=storage_->ticks;
        for(uint32_t i=0;i<size_;++i){
            hr=context_->GetData(storage_->queries[i].Get(),&ticks[i],sizeof(ticks[i]),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_FALSE)return r;if(FAILED(hr)){failed_=true;return r;}
        }
        r.workSample=workSample_;
        if(workSample_&&workAvailable_&&workEnded_==3){
            D3D11_QUERY_DATA_PIPELINE_STATISTICS* outputs[2]={&r.renderWork,&r.compositorWork};
            r.workValid=true;
            for(unsigned i=0;i<2;++i){
                hr=context_->GetData(workQueries_[i].Get(),outputs[i],sizeof(*outputs[i]),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(hr==S_FALSE)return Result{};
                if(FAILED(hr))r.workValid=false;
            }
        }
        pending_=false;r.present=true;r.sequence=identity_.sequence;r.eye=identity_.eye;r.markers=size_;r.calls=calls_;r.disjoint=d.Disjoint||!d.Frequency;
        r.native=native_;r.phase=phase_;r.failures=failures_;r.phaseFrame=phaseFrame_;r.modeFrame=modeFrame_;
        if(!submitted_)r.failures|=4;if(!identity_.bound)r.failures|=8;if(!renderEnd_)r.failures|=16;
        r.valid=valid_&&submitted_&&identity_.bound&&!d.Disjoint&&d.Frequency&&size_>=3&&renderEnd_;
        if(!r.valid){r.reason=r.disjoint?"disjoint":"state_or_identity";return r;}
        r.detailCount=detailCount_;r.details=details_;
        const auto& cpuTicks_=storage_->cpuTicks;
        const auto& events_=storage_->events;
        const auto& masks_=storage_->masks;
        const double scale=1000.0/d.Frequency;
        for(uint32_t i=1;i<size_;++i){
            if(ticks[i]<ticks[i-1]||cpuTicks_[i]<cpuTicks_[i-1]){r.valid=false;r.reason="timestamp_order";return r;}
            const double dt=double(ticks[i]-ticks[i-1])*scale;
            const double cpuDt=double(cpuTicks_[i]-cpuTicks_[i-1])*1000.0/cpuFrequency_;
            r.exclusive[events_[i-1].stage]+=dt;
            r.cpuExclusive[events_[i-1].stage]+=cpuDt;
            if(events_[i-1].detail<r.detailCount){auto& detail=r.details[events_[i-1].detail];detail.gpu+=dt;detail.cpu+=cpuDt;}
            for(uint32_t stage=0;stage<Count;++stage)if(masks_[i-1]&(1u<<stage)){
                r.inclusive[stage]+=dt;r.cpuInclusive[stage]+=cpuDt;
            }
        }
        r.total=double(ticks[size_-1]-ticks[0])*scale;
        // The native player-view function can enclose Submit/EndFrame. Its
        // return is optional metadata, not the end of GPU scene rendering.
        r.player=playerEnd_?double(ticks[playerEnd_]-ticks[0])*scale:0;
        r.render=double(ticks[renderEnd_]-ticks[0])*scale;
        r.cpuTotal=double(cpuTicks_[size_-1]-cpuTicks_[0])*1000.0/cpuFrequency_;
        r.cpuRender=double(cpuTicks_[renderEnd_]-cpuTicks_[0])*1000.0/cpuFrequency_;
        bool pipeline=native_?(calls_[CurrentEye]==0&&calls_[TemporalEye]==0&&calls_[Cache]==0&&calls_[Output]==0):
            (calls_[CurrentEye]==1&&calls_[TemporalEye]==1&&calls_[Cache]==2&&calls_[Output]==1);
        if(native_){for(uint32_t i=Cache;i<CoreCount;++i)if(i!=Pacing)pipeline=pipeline&&calls_[i]==0;}
        if(!native_)pipeline=pipeline&&calls_[CurrentCopy]<=1
            &&calls_[HistoryKernel]+calls_[CurrentCopy]==2;
        r.valid=r.total>0&&r.total<200&&r.player<=r.render&&r.render<=r.total&&pipeline;
        if(r.valid&&phase_==UINT32_MAX)++accepted_[r.eye];else if(!r.valid)r.reason="endpoints_or_calls";return r;
    }
    bool Begin(ID3D11DeviceContext* c,bool sample=true,bool native=false,uint32_t phase=UINT32_MAX,bool workSample=false,uint32_t phaseFrame=0,uint32_t modeFrame=0){
        if(Open()){Fail();return false;}
        if(c!=context_.Get()||!c||failed_||pending_||(phase==UINT32_MAX&&Complete()))return false;
        if(!owner_)owner_=GetCurrentThreadId();
        if(owner_!=GetCurrentThreadId())return false;
        if(!sample)return false;
        identity_.Clear();size_=depth_=playerEnd_=renderEnd_=0;calls_={};stack_[0]=Render;
        detailCount_=0;details_={};detailStack_.fill(UINT32_MAX);
        native_=native;phase_=phase;failures_=0;phaseFrame_=phaseFrame;modeFrame_=modeFrame;
        workSample_=workSample;workEnded_=0;workOpen_=-1;
        submitted_=false;valid_=true;open_=pending_=true;
        context_->Begin(disjoint_.Get());
        if(workSample_&&workAvailable_){context_->Begin(workQueries_[0].Get());workOpen_=0;}
        Stamp();return true;
    }
    bool Due(){return (++attempts_%17)==1;}
    bool Bind(uint32_t sequence,uint32_t eye){
        if(!Open())return false;
        if(!identity_.Bind(sequence,eye)||(phase_==UINT32_MAX&&accepted_[eye]>=QuotaPerEye)){Fail(32);return false;}return true;
    }
    void PlayerEnd(){if(!Open()||renderEnd_)return;if(playerEnd_||depth_){Fail(64);return;}Stamp();playerEnd_=size_-1;}
    void RenderEnd(){
        if(!Open())return;
        if(renderEnd_||depth_){Fail(128);return;}
        if(workOpen_==0){context_->End(workQueries_[0].Get());workEnded_|=1;
            context_->Begin(workQueries_[1].Get());workOpen_=1;}
        stack_[0]=Compositor;detailStack_[0]=UINT32_MAX;Stamp();renderEnd_=size_-1;
    }
    void StageMark(Stage stage,bool enter){
        if(!Open())return;
        if(stage>=Count||stage<Cache){Fail(256);return;}
        if(stage>=CoreCount&&!RenderStagesActive()){Fail(256);return;}
        if(enter){
            if(depth_+1>=stack_.size()){Fail(256);return;}
            stack_[++depth_]=stage;detailStack_[depth_]=UINT32_MAX;++calls_[stage];
        }else{if(!depth_||stack_[depth_]!=stage){Fail(256);return;}--depth_;}
        Stamp();
    }
    void Submitted(uint32_t sequence,uint32_t eye,bool success){
        if(!Open())return;
        if(submitted_||!identity_.Matches(sequence,eye)||!success)Fail(512);
        submitted_=success&&identity_.Matches(sequence,eye);
    }
    void End(){
        if(!Open())return;if(depth_)Fail();Stamp();
        if(workOpen_>=0){context_->End(workQueries_[workOpen_].Get());workEnded_|=1u<<workOpen_;workOpen_=-1;}
        context_->End(disjoint_.Get());open_=false;
    }
    void Reset(){End();*this=GpuTimer{};}
};
}
