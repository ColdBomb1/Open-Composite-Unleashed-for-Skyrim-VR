#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>
#include <MinHook.h>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>
#include "AFWContextMapObserver.h"
#include "AFWContextCommandListObserver.h"
#include "AFWGpuWorkObserver.h"

namespace afw_native_resource {
enum class Kind { Map,Unmap,CopyRegion,Copy,Update,Resolve,Mips,ClearColor,ClearUint,ClearFloat,ClearDepth,CommandList,
    CopyRegion1,Update1,DiscardResource,DiscardView,ClearView,DiscardView1 };
struct Operation {
    Kind kind{};
    ID3D11Resource* destination=nullptr;
    ID3D11Resource* source=nullptr;
    ID3D11View* view=nullptr;
    UINT subresource=0,sourceSubresource=0,x=0,y=0,z=0,flags=0,rowPitch=0,depthPitch=0;
    const D3D11_BOX* box=nullptr;
    const void* data=nullptr;
    const D3D11_RECT* rectangles=nullptr;
    UINT rectangleCount=0;
    D3D11_MAP map=D3D11_MAP_READ;
    HRESULT result=S_OK;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
};
// Passive public-context observation. Each trampoline forwards its original
// arguments once. Map is observed AFTER the original succeeds; Unmap BEFORE
// the original invalidates the CPU address. No GPU copies/readbacks, target
// replacements, context protection changes, or private renderer ABI.
class Observer {
public:
    using Callback=void(*)(ID3D11DeviceContext*,const Operation&);
    static constexpr size_t BaseKinds=12,Kinds=18,Capacity=8;
    // Slot order checked against the Windows SDK ID3D11DeviceContext1Vtbl.
    static constexpr std::array<size_t,Kinds> Slots{14,15,46,47,48,57,54,50,51,52,53,58,115,116,117,118,132,133};
    struct Failure {const char* reason="none";size_t slot=0;uintptr_t target=0;MH_STATUS status=MH_OK;};
    static bool Attach(ID3D11DeviceContext* context,Callback callback) {
        if(!context||!callback||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        std::lock_guard lock(mutex_);
        if(failed_||(context_&&context_!=context))return false;
        const auto initialized=MH_Initialize();
        if(initialized!=MH_OK&&initialized!=MH_ERROR_ALREADY_INITIALIZED){Fail("initialize",0,0,initialized);return false;}
        context_=context;callback_=callback;
        if(!context1_)context->QueryInterface(IID_PPV_ARGS(&context1_));
        auto* table=*reinterpret_cast<uintptr_t**>(context);
        auto* extended=context1_?*reinterpret_cast<uintptr_t**>(context1_.Get()):nullptr;bool added=false;
        if(!afw_context_map::Observer::Results(MapEnter,MapResult)||!afw_context_map::Observer::Attach(context)){
            Fail("map_observer",14,table[14]);return false;}
        if(!afw_context_commands::Observer::CaptureBoundaries(CommandEnter,CommandLeave)||!afw_context_commands::Observer::Attach(context)){
            Fail("command_list_observer",58,table[58]);return false;}
        for(size_t kind=0;kind<Kinds;++kind){
            if(kind==0||kind==11)continue; // Shared with the early query guard.
            if(kind>=BaseKinds&&!extended)continue;
            const auto target=(kind<BaseKinds?table:extended)[Slots[kind]];bool known=false;
            for(size_t i=0;i<counts_[kind];++i)known|=records_[kind][i].target==target;
            if(known)continue;
            if(!target||counts_[kind]==Capacity){Fail(!target?"null_entry":"entry_capacity",Slots[kind],target);break;}
            auto& record=records_[kind][counts_[kind]];record.target=target;
            const auto created=MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(Hooks()[counts_[kind]][kind]),
                reinterpret_cast<void**>(&record.original));
            // An existing unowned detour is NOT proof that our observer runs.
            if(created!=MH_OK){Fail("create_hook",Slots[kind],target,created);break;}
            ++counts_[kind];added=true;
            const auto queued=MH_QueueEnableHook(reinterpret_cast<void*>(target));
            if(queued!=MH_OK){Fail("queue_enable",Slots[kind],target,queued);break;}
        }
        if(added){const auto applied=MH_ApplyQueued();if(applied!=MH_OK)Fail("apply_queue",0,0,applied);}
        return !failed_;
    }
    static bool ActiveFor(ID3D11DeviceContext* context,Callback callback){return !failed_&&afw_context_map::Observer::Healthy()&&afw_context_commands::Observer::Healthy()&&context_==context&&callback_==callback;}
    static Failure LastFailure(){return failed_.load(std::memory_order_acquire)?failure_:Failure{};}
    static size_t Entries(){size_t n=afw_context_map::Observer::Entries()+afw_context_commands::Observer::Entries();for(const auto count:counts_)n+=count;return n;}
    static uint64_t Calls(){return calls_;}
    static bool Context1Available(){return bool(context1_);}
private:
    struct Record {uintptr_t target=0,original=0;};
    struct Guard {bool outer=depth_++==0;~Guard(){--depth_;}};
    static inline thread_local unsigned depth_=0;
    static inline std::mutex mutex_;
    static inline std::atomic<ID3D11DeviceContext*> context_=nullptr;
    static inline Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1_;
    static inline std::atomic<Callback> callback_=nullptr;
    static inline std::atomic<bool> failed_=false;
    static inline Failure failure_;
    static inline std::atomic<uint64_t> calls_=0;
    static inline std::array<std::array<Record,Capacity>,Kinds> records_{};
    static inline std::array<size_t,Kinds> counts_{};
    static void Fail(const char* reason,size_t slot=0,uintptr_t target=0,MH_STATUS status=MH_OK){
        if(!failed_)failure_={reason,slot,target,status};failed_=true;callback_=nullptr;
    }
    static void Notify(ID3D11DeviceContext* c,const Operation& op) noexcept {
        if(c!=context_&&c!=context1_.Get())return;
        if(auto callback=callback_.load())try{++calls_;callback(context_.load(),op);}catch(...){Fail("callback_exception");}
    }
    static void MapEnter(ID3D11DeviceContext*){++depth_;}
    static void MapResult(ID3D11DeviceContext* c,ID3D11Resource* r,UINT sub,D3D11_MAP type,UINT flags,D3D11_MAPPED_SUBRESOURCE* mapped,HRESULT result){
        if(depth_==1){Operation op{Kind::Map};op.destination=r;op.subresource=sub;op.map=type;op.flags=flags;op.result=result;
            if(SUCCEEDED(result)&&mapped){op.data=mapped->pData;op.rowPitch=mapped->RowPitch;op.depthPitch=mapped->DepthPitch;}Notify(c,op);}
        --depth_;
    }
    template<size_t I> static void STDMETHODCALLTYPE Unmap(ID3D11DeviceContext* c,ID3D11Resource* r,UINT sub){
        Guard guard;Operation op{Kind::Unmap};op.destination=r;op.subresource=sub;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT);reinterpret_cast<Fn>(records_[1][I].original)(c,r,sub);
    }
    template<size_t I> static void STDMETHODCALLTYPE CopyRegion(ID3D11DeviceContext* c,ID3D11Resource* d,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* s,UINT sourceSub,const D3D11_BOX* box){
        Guard guard;Operation op{Kind::CopyRegion};op.destination=d;op.source=s;op.subresource=sub;op.sourceSubresource=sourceSub;op.x=x;op.y=y;op.z=z;op.box=box;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,UINT,UINT,UINT,ID3D11Resource*,UINT,const D3D11_BOX*);
        reinterpret_cast<Fn>(records_[2][I].original)(c,d,sub,x,y,z,s,sourceSub,box);
    }
    template<size_t I> static void STDMETHODCALLTYPE Copy(ID3D11DeviceContext* c,ID3D11Resource* d,ID3D11Resource* s){
        Guard guard;Operation op{Kind::Copy};op.destination=d;op.source=s;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,ID3D11Resource*);reinterpret_cast<Fn>(records_[3][I].original)(c,d,s);
    }
    template<size_t I> static void STDMETHODCALLTYPE Update(ID3D11DeviceContext* c,ID3D11Resource* d,UINT sub,const D3D11_BOX* box,const void* data,UINT row,UINT depth){
        Guard guard;Operation op{Kind::Update};op.destination=d;op.subresource=sub;op.box=box;op.data=data;op.rowPitch=row;op.depthPitch=depth;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,const D3D11_BOX*,const void*,UINT,UINT);
        reinterpret_cast<Fn>(records_[4][I].original)(c,d,sub,box,data,row,depth);
    }
    template<size_t I> static void STDMETHODCALLTYPE Resolve(ID3D11DeviceContext* c,ID3D11Resource* d,UINT sub,ID3D11Resource* s,UINT sourceSub,DXGI_FORMAT format){
        Guard guard;Operation op{Kind::Resolve};op.destination=d;op.source=s;op.subresource=sub;op.sourceSubresource=sourceSub;op.format=format;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,ID3D11Resource*,UINT,DXGI_FORMAT);
        reinterpret_cast<Fn>(records_[5][I].original)(c,d,sub,s,sourceSub,format);
    }
    template<size_t I> static void STDMETHODCALLTYPE Mips(ID3D11DeviceContext* c,ID3D11ShaderResourceView* v){
        Guard guard;Operation op{Kind::Mips};op.view=v;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11ShaderResourceView*);reinterpret_cast<Fn>(records_[6][I].original)(c,v);
    }
    template<size_t I> static void STDMETHODCALLTYPE ClearColor(ID3D11DeviceContext* c,ID3D11RenderTargetView* v,const FLOAT* values){
        Guard guard;Operation op{Kind::ClearColor};op.view=v;op.data=values;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11RenderTargetView*,const FLOAT*);reinterpret_cast<Fn>(records_[7][I].original)(c,v,values);
    }
    template<size_t I> static void STDMETHODCALLTYPE ClearUint(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* v,const UINT* values){
        Guard guard;Operation op{Kind::ClearUint};op.view=v;op.data=values;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11UnorderedAccessView*,const UINT*);reinterpret_cast<Fn>(records_[8][I].original)(c,v,values);
    }
    template<size_t I> static void STDMETHODCALLTYPE ClearFloat(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* v,const FLOAT* values){
        Guard guard;Operation op{Kind::ClearFloat};op.view=v;op.data=values;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11UnorderedAccessView*,const FLOAT*);reinterpret_cast<Fn>(records_[9][I].original)(c,v,values);
    }
    template<size_t I> static void STDMETHODCALLTYPE ClearDepth(ID3D11DeviceContext* c,ID3D11DepthStencilView* v,UINT flags,FLOAT depth,UINT8 stencil){
        Guard guard;Operation op{Kind::ClearDepth};op.view=v;op.flags=flags;op.x=stencil;op.data=&depth;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11DepthStencilView*,UINT,FLOAT,UINT8);reinterpret_cast<Fn>(records_[10][I].original)(c,v,flags,depth,stencil);
    }
    static void CommandEnter(ID3D11DeviceContext* c,ID3D11CommandList*,BOOL restore){
        if(depth_++==0){Operation op{Kind::CommandList};op.flags=restore!=FALSE;Notify(c,op);
            afw_gpu_replay::ResourceScope gpu(c,op);}
    }
    static void CommandLeave(ID3D11DeviceContext*,ID3D11CommandList*,BOOL){--depth_;}
    template<size_t I> static void STDMETHODCALLTYPE CopyRegion1(ID3D11DeviceContext1* c,ID3D11Resource* d,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* s,UINT sourceSub,const D3D11_BOX* box,UINT flags){
        Guard guard;Operation op{Kind::CopyRegion1};op.destination=d;op.source=s;op.subresource=sub;op.sourceSubresource=sourceSub;
        op.x=x;op.y=y;op.z=z;op.box=box;op.flags=flags;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11Resource*,UINT,UINT,UINT,UINT,ID3D11Resource*,UINT,const D3D11_BOX*,UINT);
        reinterpret_cast<Fn>(records_[12][I].original)(c,d,sub,x,y,z,s,sourceSub,box,flags);
    }
    template<size_t I> static void STDMETHODCALLTYPE Update1(ID3D11DeviceContext1* c,ID3D11Resource* d,UINT sub,const D3D11_BOX* box,const void* data,UINT row,UINT depth,UINT flags){
        Guard guard;Operation op{Kind::Update1};op.destination=d;op.subresource=sub;op.box=box;op.data=data;op.rowPitch=row;op.depthPitch=depth;op.flags=flags;
        if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11Resource*,UINT,const D3D11_BOX*,const void*,UINT,UINT,UINT);
        reinterpret_cast<Fn>(records_[13][I].original)(c,d,sub,box,data,row,depth,flags);
    }
    template<size_t I> static void STDMETHODCALLTYPE DiscardResource(ID3D11DeviceContext1* c,ID3D11Resource* r){
        Guard guard;Operation op{Kind::DiscardResource};op.destination=r;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11Resource*);reinterpret_cast<Fn>(records_[14][I].original)(c,r);
    }
    template<size_t I> static void STDMETHODCALLTYPE DiscardView(ID3D11DeviceContext1* c,ID3D11View* v){
        Guard guard;Operation op{Kind::DiscardView};op.view=v;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11View*);reinterpret_cast<Fn>(records_[15][I].original)(c,v);
    }
    template<size_t I> static void STDMETHODCALLTYPE ClearView(ID3D11DeviceContext1* c,ID3D11View* v,const FLOAT* values,const D3D11_RECT* rectangles,UINT count){
        Guard guard;Operation op{Kind::ClearView};op.view=v;op.data=values;op.rectangles=rectangles;op.rectangleCount=count;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11View*,const FLOAT*,const D3D11_RECT*,UINT);
        reinterpret_cast<Fn>(records_[16][I].original)(c,v,values,rectangles,count);
    }
    template<size_t I> static void STDMETHODCALLTYPE DiscardView1(ID3D11DeviceContext1* c,ID3D11View* v,const D3D11_RECT* rectangles,UINT count){
        Guard guard;Operation op{Kind::DiscardView1};op.view=v;op.rectangles=rectangles;op.rectangleCount=count;if(guard.outer)Notify(c,op);
        afw_gpu_replay::ResourceScope gpu(c,op);
        using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11View*,const D3D11_RECT*,UINT);
        reinterpret_cast<Fn>(records_[17][I].original)(c,v,rectangles,count);
    }
    template<size_t I> static std::array<uintptr_t,Kinds> HookRow(){return {0,reinterpret_cast<uintptr_t>(Unmap<I>),
        reinterpret_cast<uintptr_t>(CopyRegion<I>),reinterpret_cast<uintptr_t>(Copy<I>),reinterpret_cast<uintptr_t>(Update<I>),reinterpret_cast<uintptr_t>(Resolve<I>),
        reinterpret_cast<uintptr_t>(Mips<I>),reinterpret_cast<uintptr_t>(ClearColor<I>),reinterpret_cast<uintptr_t>(ClearUint<I>),reinterpret_cast<uintptr_t>(ClearFloat<I>),reinterpret_cast<uintptr_t>(ClearDepth<I>),0,
        reinterpret_cast<uintptr_t>(CopyRegion1<I>),reinterpret_cast<uintptr_t>(Update1<I>),reinterpret_cast<uintptr_t>(DiscardResource<I>),reinterpret_cast<uintptr_t>(DiscardView<I>),
        reinterpret_cast<uintptr_t>(ClearView<I>),reinterpret_cast<uintptr_t>(DiscardView1<I>)};}
    template<size_t... I>static auto MakeHooks(std::index_sequence<I...>){return std::array{HookRow<I>()...};}
    static const auto& Hooks(){static const auto value=MakeHooks(std::make_index_sequence<Capacity>{});return value;}
};
}
