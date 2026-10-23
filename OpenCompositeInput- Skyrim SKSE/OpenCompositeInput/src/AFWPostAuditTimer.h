#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWPostAuditContract.h"

namespace afw_post_audit {
// Diagnostic-only timestamps. No state changes, waiting, flush, image readback,
// allocation at draw time, or slot overwrite. Nested inclusive and exclusive
// costs are separate; exclusive command intervals are not shader busy time.
class Timer {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
public:
    static constexpr uint32_t Capacity=256,Ring=4,Stack=16;
    struct Event {uint32_t stage=0,id=0,parent=UINT32_MAX;bool closed=false;};
    struct Result {State state;bool valid=false,disjoint=false;uint32_t events=0,reason=0;
        double total=0,exclusive=0,unattributed=0;
        std::array<Event,Capacity> keys{};
        std::array<double,Capacity> inclusiveMs{},exclusiveMs{};};
private:
    struct Slot {
        Ptr<ID3D11Query> disjoint;std::array<Ptr<ID3D11Query>,Capacity*2+2> stamps;
        State state;std::array<Event,Capacity> events{};
        std::array<uint32_t,Stack> stack{};uint32_t used=0,depth=0;
        bool pending=false,bad=false;
    };
    std::array<Slot,Ring> slots_{};Ptr<ID3D11DeviceContext> context_;
    Slot* current_=nullptr;uint32_t next_=0;bool ready_=false,failed_=false;
public:
    bool Init(ID3D11DeviceContext* c){
        if(ready_)return c==context_.Get();
        if(failed_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        D3D11_QUERY_DESC dq{D3D11_QUERY_TIMESTAMP_DISJOINT,0},tq{D3D11_QUERY_TIMESTAMP,0};
        for(auto& s:slots_){if(FAILED(device->CreateQuery(&dq,&s.disjoint))){failed_=true;return false;}
            for(auto& q:s.stamps)if(FAILED(device->CreateQuery(&tq,&q))){failed_=true;return false;}}
        context_=c;return ready_=true;
    }
    bool Open()const{return current_!=nullptr;}
    bool Pending()const{for(const auto& s:slots_)if(s.pending)return true;return false;}
    bool Begin(ID3D11DeviceContext* c,const State& state){
        if(current_||!ready_||c!=context_.Get()||!state.sequence||state.eye>1||state.phase>=6||
            state.mode>2||state.complete||!Wants(state.ordinal))return false;
        auto& s=slots_[next_];if(s.pending)return false;next_=(next_+1)%Ring;
        s.state=state;s.used=s.depth=0;s.bad=false;s.events={};current_=&s;
        c->Begin(s.disjoint.Get());c->End(s.stamps[0].Get());return true;
    }
    bool Mark(ID3D11DeviceContext* c,uint32_t stage,uint32_t id,bool enter){
        if(!current_||c!=context_.Get())return false;auto& s=*current_;
        if(enter){
            if(s.used==Capacity||s.depth==Stack){s.bad=true;return false;}
            const auto i=s.used++;s.events[i]={stage,id,s.depth?s.stack[s.depth-1]:UINT32_MAX,false};
            s.stack[s.depth++]=i;c->End(s.stamps[2+2*i].Get());return true;
        }
        if(!s.depth){s.bad=true;return false;}
        const auto i=s.stack[s.depth-1];auto& e=s.events[i];
        if(e.stage!=stage||e.id!=id){s.bad=true;return false;}
        --s.depth;e.closed=true;c->End(s.stamps[3+2*i].Get());return true;
    }
    void End(){
        if(!current_)return;auto& s=*current_;s.bad|=s.depth!=0;
        context_->End(s.stamps[1].Get());context_->End(s.disjoint.Get());s.pending=true;current_=nullptr;
    }
    template<class Emit>void Poll(Emit emit){
        if(!context_)return;
        for(auto& s:slots_)if(s.pending){
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
            const auto hr=context_->GetData(s.disjoint.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_FALSE)continue;
            Result r;r.state=s.state;r.events=s.used;r.keys=s.events;r.disjoint=d.Disjoint!=FALSE;
            if(FAILED(hr)||d.Disjoint||!d.Frequency){r.reason=1;s.pending=false;emit(r);continue;}
            std::array<uint64_t,Capacity*2+2> t{};bool available=true;
            for(uint32_t i=0;i<2+2*s.used;++i){
                if(i>=2&&i%2==1&&!s.events[(i-2)/2].closed)continue;
                const auto h=context_->GetData(s.stamps[i].Get(),&t[i],sizeof(uint64_t),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(h==S_FALSE){available=false;break;}if(FAILED(h))s.bad=true;
            }
            if(!available)continue;s.pending=false;
            const auto scale=1000.0/double(d.Frequency);
            bool ordered=t[1]>t[0];r.total=ordered?double(t[1]-t[0])*scale:0;
            for(uint32_t i=0;i<s.used;++i){const auto& e=s.events[i];
                const auto a=t[2+2*i],b=t[3+2*i];
                const bool inside=e.closed&&a>=t[0]&&b>=a&&b<=t[1];ordered&=inside;
                r.inclusiveMs[i]=inside?double(b-a)*scale:0;r.exclusiveMs[i]=r.inclusiveMs[i];
                if(e.parent!=UINT32_MAX){
                    if(e.parent>=i)ordered=false;
                    else{const auto p=e.parent;ordered&=a>=t[2+2*p]&&b<=t[3+2*p];}
                }else if(i){uint32_t p=i-1;while(s.events[p].parent!=UINT32_MAX)p=s.events[p].parent;
                    ordered&=a>=t[3+2*p];}
            }
            for(uint32_t i=0;i<s.used;++i)if(s.events[i].parent!=UINT32_MAX&&s.events[i].parent<i)
                r.exclusiveMs[s.events[i].parent]-=r.inclusiveMs[i];
            for(uint32_t i=0;i<s.used;++i){ordered&=r.exclusiveMs[i]>=-.000001;r.exclusive+=r.exclusiveMs[i];}
            r.unattributed=r.total-r.exclusive;ordered&=r.unattributed>=-.000001;
            r.reason=(s.bad?2:0)|(!ordered?4:0)|(!s.used?8:0);
            r.valid=!r.reason&&r.total<200;emit(r);
        }
    }
};
}
