#pragma once
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <vector>
#include <cstdint>
namespace afw_direct {
inline constexpr std::array<const char*,6> WarpStageNames{
    "seal_source", "player_mask", "world_and_water", "player_reconstruction", "ui_composition", "pack_output"};
inline double ClockMs(){LARGE_INTEGER t{},f{};QueryPerformanceCounter(&t);QueryPerformanceFrequency(&f);return 1000.0*double(t.QuadPart)/double(f.QuadPart);}
struct FrameCounts {
    uint64_t draws=0,candidates=0,replaced=0,instancesRemoved=0,unknown=0,unadmitted=0,queries=0,prepare=0;
    uint64_t dispatches=0,computeCandidates=0,computeReplaced=0,groupsRemoved=0;
    uint64_t targetRejected=0,stereoRejected=0,legacyRejected=0,uavRejected=0,planRejected=0;
    uint64_t postCandidates=0,postReplaced=0,postRejected=0,postPixelsAvoided=0;
    uint64_t warpCompleted=0,warpFailed=0;
    double handlerMs=0;
};
struct TimingRow {
    uint32_t frame=0,phase=99,eye=0,width=0,height=0,epoch=0;
    bool reduced=false,settled=false,valid=false,submitBeforePlayerReturn=false;
    uint32_t error=0;
    double cpuToSubmit=0,cpuWithSubmit=0,gpuToSubmit=0,gpuWithSubmit=0;
    std::array<uint64_t,3> ticks{};
    std::array<uint64_t,7> warpTicks{};
    std::array<double,6> warpMs{};
    unsigned warpTimestampMask=0;
    uint64_t frequency=0;unsigned timestampMask=0;
    FrameCounts counts;
};
// Asynchronous timestamp ring. No Flush, waits, image capture or busy polling.
// These are queue elapsed intervals, NOT GPU-busy counters: CPU starvation can
// inflate them. CPU submission/handler times are reported alongside each row.
// The outer native render function can itself Submit both eyes before returning.
// Measure entry -> first Submit -> both Submits complete. Its return is NOT a
// required intermediate marker (V305 incorrectly assumed that ordering).
class DirectTimer {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Slot{Ptr<ID3D11Query> disjoint;std::array<Ptr<ID3D11Query>,3> q;
        std::array<Ptr<ID3D11Query>,7> warpQueries;
        TimingRow row;unsigned bits=0;bool pending=false;double start=0;};
    std::array<Slot,16> slots_{};Ptr<ID3D11DeviceContext> context_;
    Slot* active_=nullptr;size_t next_=0;
public:
    bool Initialized()const{return context_!=nullptr;}
    bool Init(ID3D11DeviceContext* c){
        if(context_)return context_.Get()==c;if(!c)return false;
        Ptr<ID3D11Device> d;c->GetDevice(&d);D3D11_QUERY_DESC dj{D3D11_QUERY_TIMESTAMP_DISJOINT,0},ts{D3D11_QUERY_TIMESTAMP,0};
        for(auto& s:slots_){if(FAILED(d->CreateQuery(&dj,&s.disjoint)))return false;
            for(auto& q:s.q)if(FAILED(d->CreateQuery(&ts,&q)))return false;
            for(auto& q:s.warpQueries)if(FAILED(d->CreateQuery(&ts,&q)))return false;}
        context_=c;return true;
    }
    bool Begin(TimingRow row){
        if(active_)Cancel();if(!context_)return false;auto& s=slots_[next_];if(s.pending)return false;
        next_=(next_+1)%slots_.size();s.row=row;s.bits=1;s.start=ClockMs();active_=&s;
        context_->Begin(s.disjoint.Get());context_->End(s.q[0].Get());return true;
    }
    void BeforeSubmit(bool insidePlayer=false){if(active_&&!(active_->bits&2)){context_->End(active_->q[1].Get());active_->bits|=2;
        active_->row.cpuToSubmit=ClockMs()-active_->start;active_->row.submitBeforePlayerReturn=insidePlayer;}}
    // Shares the frame's disjoint query and sampling cadence. These markers do
    // not read back, wait, flush, allocate, or start nested disjoint queries.
    void WarpStage(unsigned index){
        if(!active_)return;
        if(index>=7||!(active_->bits&2)||active_->row.warpTimestampMask!=((1u<<index)-1)){
            active_->row.error|=32;return;}
        context_->End(active_->warpQueries[index].Get());active_->row.warpTimestampMask|=1u<<index;
    }
    void Finish(FrameCounts counts,bool valid){
        if(!active_)return;active_->row.counts=counts;active_->row.valid=valid;
        context_->End(active_->q[2].Get());active_->bits|=4;active_->row.cpuWithSubmit=ClockMs()-active_->start;
        context_->End(active_->disjoint.Get());active_->pending=true;active_=nullptr;
    }
    void Cancel(){if(active_){active_->row.valid=false;active_->row.error|=1;context_->End(active_->disjoint.Get());active_->pending=true;active_=nullptr;}}
    template<class Emit>void Poll(Emit emit){
        if(!context_)return;
        for(auto& s:slots_)if(s.pending){
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};auto h=context_->GetData(s.disjoint.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(h==S_FALSE)continue;
            s.row.frequency=d.Frequency;s.row.timestampMask=s.bits;
            if(FAILED(h)||d.Disjoint||!d.Frequency){s.pending=false;s.row.valid=false;s.row.error|=2;emit(s.row);continue;}
            auto& t=s.row.ticks;bool ready=true;
            for(unsigned i=0;i<3;++i)if(s.bits&(1<<i)){
                h=context_->GetData(s.q[i].Get(),&t[i],sizeof(t[i]),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(h==S_FALSE){ready=false;break;}if(FAILED(h))s.row.error|=4;}
            for(unsigned i=0;ready&&i<7;++i)if(s.row.warpTimestampMask&(1u<<i)){
                h=context_->GetData(s.warpQueries[i].Get(),&s.row.warpTicks[i],sizeof(uint64_t),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(h==S_FALSE){ready=false;break;}if(FAILED(h))s.row.error|=4;}
            if(!ready)continue;s.pending=false;
            if(s.bits!=7)s.row.error|=8;
            if(s.bits==7&&(t[0]>t[1]||t[1]>t[2]))s.row.error|=16;
            if(s.row.warpTimestampMask!=(s.row.counts.warpCompleted?127u:0u))s.row.error|=32;
            if(s.row.warpTimestampMask==127){
                if(t[1]>s.row.warpTicks[0]||s.row.warpTicks[6]>t[2])s.row.error|=64;
                for(unsigned i=0;i<6;++i)if(s.row.warpTicks[i]>s.row.warpTicks[i+1])s.row.error|=64;
            }
            if(!s.row.error){const double scale=1000.0/d.Frequency;
                s.row.gpuToSubmit=scale*(t[1]-t[0]);s.row.gpuWithSubmit=scale*(t[2]-t[0]);
                if(s.row.warpTimestampMask==127)for(unsigned i=0;i<6;++i)s.row.warpMs[i]=scale*(s.row.warpTicks[i+1]-s.row.warpTicks[i]);}
            s.row.valid=s.row.valid&&!s.row.error;emit(s.row);
        }
    }
};
// Explicit user/menu readiness. Render-only benchmarks use balanced A/B/B/A
// blocks with a blank partner in both modes. WithWarp benchmarks instead use
// native / render-only / warp / warp / render-only / native: only render-only
// blocks have a blank partner; native blocks display both untouched eyes.
// Stable-scene warm-up and post-switch exclusions are measurement controls,
// not the production AFW readiness mechanism.
class DirectSchedule {
    bool seenWorld_=false,menuAfterWorld_=false;unsigned phase_=99,frames_=0,stable_=0,epoch_=0;
    uint64_t began_=0,lastPreparation_=0;
    bool withWarp_=false,continuous_=false;
public:
    void WithWarp(){withWarp_=true;}
    // Gameplay has only native preparation and continuous render+warp. Never
    // enter the benchmark's render-only (blank partner) or completion phases.
    void Continuous(){continuous_=withWarp_=true;}
    bool Armed()const{return phase_<(withWarp_?6u:4u);}
    unsigned Phase()const{return phase_;}unsigned Epoch()const{return epoch_;}
    const char* WaitingFor()const{
        if(phase_==(withWarp_?6u:4u))return "complete";
        if(Armed())return continuous_?"active":"collecting";
        if(continuous_)return "prepared_world_frames";
        if(!seenWorld_)return "gameplay";
        if(!menuAfterWorld_)return "menu_open_close";
        return "prepared_world_frames";
    }
    unsigned Eye()const{return phase_==2||phase_==3?1:0;}
    bool Reduced()const{return withWarp_?(phase_>=1&&phase_<=4):(phase_==1||phase_==2);}
    bool Warp()const{return withWarp_&&(phase_==2||phase_==3);}
    bool Settled(uint64_t now)const{return Armed()&&frames_>=120&&now-began_>=3000&&now-lastPreparation_>=3000;}
    void Preparation(uint64_t now){lastPreparation_=now;stable_=0;}
    void Tick(unsigned menuPhase,uint64_t now,bool prepared){
        if(continuous_){
            if(menuPhase!=3||!prepared){phase_=99;frames_=stable_=0;began_=now;return;}
            if(stable_<120)++stable_;
            if(!Armed()&&stable_>=120&&now-lastPreparation_>=3000){phase_=2;frames_=0;began_=now;++epoch_;}
            if(Armed()&&frames_<120)++frames_;
            return;
        }
        if(menuPhase==3)seenWorld_=true;
        if(menuPhase!=3){
            if(menuPhase==4&&seenWorld_)menuAfterWorld_=true;
            frames_=stable_=0;if(Armed())phase_=99;return;
        }
        stable_=prepared?stable_+1:0;
        if(menuAfterWorld_&&phase_==99&&stable_>=120&&now-lastPreparation_>=3000){
            phase_=0;frames_=0;began_=now;menuAfterWorld_=false;++epoch_;}
        if(Armed()){
            ++frames_;
            // At least 12 seconds of eligible collection after settling, with
            // 15 seconds total per block. Invalidation resets the block's clock.
            if(!prepared){began_=now;frames_=0;}
            if(now-began_>=15000&&frames_>=360&&now-lastPreparation_>=15000){++phase_;frames_=0;began_=now;}
        }
    }
};
}
