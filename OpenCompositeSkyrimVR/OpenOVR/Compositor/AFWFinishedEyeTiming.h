#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>

namespace afw_finished_timing {
inline constexpr char Export[]="OCUAFWFinishedFrameTimingV1";
enum class Op:uint32_t {Begin,WorldCopyBegin,WorldCopyEnd,UICopyBegin,UICopyEnd,BeforeWarp,AfterWarp,Upload,Cancel};
using ControlFn=bool(__cdecl*)(Op,ID3D11DeviceContext*,uint32_t,uint32_t);
// One interval from native player-view entry to queuing the second XR image.
// No GPU synchronization/readback is introduced. Disjoint/query slots are
// never reused until read; busy slots simply skip sampling. Reconstruction
// includes its depth extraction/mask preparation and state preservation.
class Timer {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Slot {Ptr<ID3D11Query> disjoint;std::array<Ptr<ID3D11Query>,9> stamps;
        uint32_t bits=0,sequence=0,mode=2,phase=0,ordinal=0;bool pending=false,bad=false;};
    std::array<Slot,16> slots_{};Ptr<ID3D11DeviceContext> context_;
    Slot* current_=nullptr;uint32_t next_=0;std::array<uint32_t,8> ordinals_{};
    bool ready_=false,failed_=false;
    bool Stamp(UINT index){if(!current_)return false;
        if(index>=9||current_->bits&(1u<<index)){current_->bad=true;return false;}
        context_->End(current_->stamps[index].Get());current_->bits|=1u<<index;return true;}
    void Close(){if(!current_)return;context_->End(current_->disjoint.Get());current_->pending=true;current_=nullptr;}
public:
    struct Result {bool valid=false,disjoint=false;uint32_t sequence=0,mode=2,phase=0,ordinal=0,bits=0,reason=0;
        double engine=0,boundaryCopies=0,reconstruction=0,uploads=0,total=0;};
    bool Init(ID3D11DeviceContext* context){
        if(ready_)return context==context_.Get();if(failed_||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        Ptr<ID3D11Device> device;context->GetDevice(&device);
        D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT,0},t{D3D11_QUERY_TIMESTAMP,0};
        for(auto& s:slots_){if(FAILED(device->CreateQuery(&d,&s.disjoint))){failed_=true;return false;}
            for(auto& q:s.stamps)if(FAILED(device->CreateQuery(&t,&q))){failed_=true;return false;}}
        context_=context;ready_=true;return true;
    }
    bool Open()const{return current_!=nullptr;}
    void ResetSettle(){ordinals_.fill(0);}
    bool Begin(ID3D11DeviceContext* context,uint32_t plannedMode,uint32_t phase=0){
        if(current_){current_->bad=true;Close();}
        if(!Init(context)||plannedMode>1||phase>=ordinals_.size())return false;
        auto& s=slots_[next_];if(s.pending)return false;next_=(next_+1)%slots_.size();
        s.bits=s.sequence=0;s.mode=plannedMode;s.phase=phase;s.ordinal=++ordinals_[phase];s.bad=false;
        current_=&s;context_->Begin(s.disjoint.Get());return Stamp(0);
    }
    bool Mark(Op op,ID3D11DeviceContext* context,uint32_t sequence=0,uint32_t eye=0){
        if(op==Op::Cancel){ResetSettle();if(!current_||context!=context_.Get())return false;current_->bad=true;Close();return true;}
        if(!current_||context!=context_.Get())return false;
        if(op==Op::WorldCopyBegin)return Stamp(1);
        if(op==Op::WorldCopyEnd)return (current_->bits&2)&&Stamp(2);
        if(op==Op::UICopyBegin)return Stamp(3);
        if(op==Op::UICopyEnd)return (current_->bits&8)&&Stamp(4);
        if(op==Op::BeforeWarp){if(!sequence||current_->sequence)return false;current_->sequence=sequence;return Stamp(5);}
        if(sequence!=current_->sequence){current_->bad=true;return false;}
        if(op==Op::AfterWarp){if(eye!=current_->mode)current_->bad=true;return (current_->bits&32)&&Stamp(6);}
        if(op==Op::Upload){
            if(eye>1||!(current_->bits&64)||(eye==1&&!(current_->bits&128))){current_->bad=true;return false;}
            const bool ok=Stamp(7+eye);if(eye==1)Close();return ok;
        }
        return false;
    }
    template<class Emit>void Poll(Emit emit){
        if(!context_)return;
        for(auto& s:slots_)if(s.pending){
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
            const auto hr=context_->GetData(s.disjoint.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_FALSE)continue;
            Result r;r.sequence=s.sequence;r.mode=s.mode;r.phase=s.phase;r.ordinal=s.ordinal;r.bits=s.bits;r.disjoint=d.Disjoint!=FALSE;
            if(FAILED(hr)||d.Disjoint||!d.Frequency){s.pending=false;emit(r);continue;}
            std::array<uint64_t,9> timestamps{};bool available=true;
            for(UINT i=0;i<9;++i)if(s.bits&(1u<<i)){
                const auto h=context_->GetData(s.stamps[i].Get(),&timestamps[i],sizeof(uint64_t),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(h==S_FALSE){available=false;break;}if(FAILED(h))s.bad=true;
            }
            if(!available)continue;s.pending=false;
            constexpr UINT required=1|32|64|128|256;
            bool ordered=true;uint64_t previous=0;
            for(UINT i=0;i<9;++i)if(s.bits&(1u<<i)){ordered&=timestamps[i]>=previous;previous=timestamps[i];}
            const bool pairs=((s.bits>>1)&1)==((s.bits>>2)&1)&&((s.bits>>3)&1)==((s.bits>>4)&1);
            r.reason=(s.bad?1u:0u)|(!ordered?2u:0u)|(!pairs?4u:0u)|((s.bits&required)!=required?8u:0u)|(timestamps[8]<=timestamps[0]?16u:0u);
            if(!s.bad&&ordered&&pairs&&(s.bits&required)==required&&timestamps[8]>timestamps[0]){
                const double factor=1000.0/double(d.Frequency);
                const auto elapsed=[&](UINT b,UINT e){return factor*double(timestamps[e]-timestamps[b]);};
                r.boundaryCopies=(s.bits&2?elapsed(1,2):0)+(s.bits&8?elapsed(3,4):0);
                r.engine=elapsed(0,5)-r.boundaryCopies;r.reconstruction=elapsed(5,6);
                r.uploads=elapsed(6,8);r.total=elapsed(0,8);r.valid=r.engine>=0&&r.total<200;
            }
            emit(r);
        }
    }
};
}
