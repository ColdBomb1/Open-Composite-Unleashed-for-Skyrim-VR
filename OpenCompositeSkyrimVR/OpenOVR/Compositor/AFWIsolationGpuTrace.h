#pragma once
#include "AFWRenderIsolation.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <array>

namespace afw_isolation {
// Sparse, bounded frame traces using the enclosing TrialGpuTimer disjoint and
// its render endpoint. No nested disjoint, waits, readbacks, or state changes.
// Capacity overflow and unmatched scopes invalidate the WHOLE trace.
class GpuTrace {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
public:
    static constexpr uint32_t Capacity=8192, StackCapacity=32;
    struct Result {
        bool present=false,valid=false,coarse=false;
        uint32_t sequence=0,eye=0,phase=0,attempt=0,markers=0,token=0;
        double renderMs=0;
        std::array<double,StageCount> ms{};
        std::array<uint32_t,StageCount> entries{};
        std::array<double,ComputeShaderCapacity> computeMs{};
        std::array<uint32_t,ComputeShaderCapacity> computeEntries{};
    };
private:
    std::array<Ptr<ID3D11Query>,Capacity> queries_;
    struct ScopeKey {uint32_t stage=OutsideWorld,shader=0;};
    std::array<ScopeKey,Capacity> stages_{};
    std::array<ScopeKey,StackCapacity> stack_{};
    uint32_t depth_=0,count_=0;
    uint32_t root_=OutsideWorld;
    bool initialized_=false,initFailed_=false,active_=false,invalid_=false,sealed_=false;
    bool identityBound_=true;
    Result meta_;
public:
    bool Init(ID3D11DeviceContext* context) {
        if(initialized_)return true;
        if(initFailed_)return false;
        Ptr<ID3D11Device> device;context->GetDevice(&device);
        D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP,0};
        for(auto& query:queries_)if(FAILED(device->CreateQuery(&desc,&query))){initFailed_=true;return false;}
        initialized_=true;return true;
    }
    bool Initialized()const{return initialized_;}
    void Begin(uint32_t seq,uint32_t eye,uint32_t phase,uint32_t attempt,bool coarse=false,bool deferIdentity=false) {
        count_=depth_=0;root_=OutsideWorld;invalid_=sealed_=false;active_=true;
        meta_={};meta_.present=true;meta_.sequence=seq;meta_.eye=eye;meta_.phase=phase;meta_.attempt=attempt;
        meta_.coarse=coarse;
        identityBound_=!deferIdentity;meta_.token=deferIdentity?seq:0;
    }
    bool BindFrame(uint32_t seq,uint32_t eye,uint32_t phase,uint32_t attempt){
        if(!active_||sealed_||invalid_||identityBound_||!meta_.coarse||eye>1||phase!=meta_.phase||attempt!=meta_.attempt)return false;
        meta_.sequence=seq;meta_.eye=eye;identityBound_=true;return true;
    }
    void Scope(ID3D11DeviceContext* context,uint32_t stage,bool enter,uint32_t shader=0) {
        if(!active_||sealed_||invalid_)return;
        if(stage>=StageCount||shader>=ComputeShaderCapacity||(stage!=Compute&&shader)){invalid_=true;return;}
        const auto previous=depth_?stack_[depth_-1]:ScopeKey{root_,0};
        if(enter){
            if(depth_==StackCapacity){invalid_=true;return;}
            stack_[depth_++]={stage,shader};
            ++meta_.entries[stage];
            if(stage==Compute)++meta_.computeEntries[shader];
        }else{
            if(!depth_||stack_[depth_-1].stage!=stage||stack_[depth_-1].shader!=shader){invalid_=true;return;}
            --depth_;
            if(stage==OtherWorld&&!depth_)root_=AfterWorld;
        }
        const auto next=depth_?stack_[depth_-1]:ScopeKey{root_,0};
        if(previous.stage==next.stage&&previous.shader==next.shader)return;
        if(count_==Capacity){invalid_=true;return;}
        stages_[count_]=next;
        context->End(queries_[count_++].Get());
    }
    void Seal(){if(active_){sealed_=true;if(depth_)invalid_=true;}}
    void Discard(){active_=false;}
    // S_FALSE leaves all state intact for a later nonblocking read.
    HRESULT Resolve(ID3D11DeviceContext* context,uint64_t begin,uint64_t render,uint64_t frequency,Result& result) {
        result={};if(!active_)return S_OK;
        auto completed=meta_;completed.markers=count_;
        completed.valid=!invalid_&&sealed_&&identityBound_&&frequency&&render>=begin;
        if(completed.valid){
            uint64_t previous=begin;ScopeKey key;
            const auto accumulate=[&](double ms){
                completed.ms[key.stage]+=ms;
                if(key.stage==Compute)completed.computeMs[key.shader]+=ms;
            };
            for(uint32_t i=0;i<count_;++i){
                uint64_t tick=0;
                const auto hr=context->GetData(queries_[i].Get(),&tick,sizeof(tick),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(hr!=S_OK)return hr;
                if(tick<previous||tick>render){completed.valid=false;break;}
                accumulate(1000.0*double(tick-previous)/double(frequency));
                previous=tick;key=stages_[i];
            }
            if(completed.valid){
                accumulate(1000.0*double(render-previous)/double(frequency));
                completed.renderMs=1000.0*double(render-begin)/double(frequency);
            }
        }
        result=completed;active_=false;return S_OK;
    }
    void Reset(){Discard();for(auto& q:queries_)q.Reset();initialized_=initFailed_=false;}
};
}
