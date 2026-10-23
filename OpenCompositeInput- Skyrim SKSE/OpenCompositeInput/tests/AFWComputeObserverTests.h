#pragma once
// Pure fake COM surfaces exercise PUBLIC entry replacement deterministically;
// no real D3D vtable/threading mode is modified. Real GPU forwarding is tested
// separately by the material capture fixture on hardware and WARP.
namespace compute_observer_test {
struct Tag {};
using Observer=afw_probe::BasicComputeReadObserver<Tag>;
struct Surface {
    uintptr_t* table;
    uintptr_t nextDirect=0,nextIndirect=0;
    UINT calls=0,observed=0,bindCalls=0,x=0,y=0,z=0,offset=0,first=0,count=0;
    ID3D11Buffer* arguments=nullptr;
    const void* pointer=nullptr;
    const UINT* initial=nullptr;
    bool indirect=false;
    UINT after=0,beforeCalls=0;
    afw_probe::ObservedDispatch last{};
};
static __declspec(noinline) D3D11_DEVICE_CONTEXT_TYPE STDMETHODCALLTYPE Type(ID3D11DeviceContext*) { return D3D11_DEVICE_CONTEXT_IMMEDIATE; }
static __declspec(noinline) void STDMETHODCALLTYPE DirectA(ID3D11DeviceContext* c,UINT x,UINT y,UINT z) {
    auto& s=*reinterpret_cast<Surface*>(c); ++s.calls; s.x=x; s.y=y; s.z=z; s.indirect=false;
}
static __declspec(noinline) void STDMETHODCALLTYPE DirectB(ID3D11DeviceContext* c,UINT x,UINT y,UINT z) {
    DirectA(c,x,y,z); reinterpret_cast<Surface*>(c)->offset=123; // not a tail call
}
static __declspec(noinline) void STDMETHODCALLTYPE Conflict(ID3D11DeviceContext* c,UINT x,UINT y,UINT z) {
    auto& s=*reinterpret_cast<Surface*>(c); ++s.calls; s.x=x+10; s.y=y; s.z=z;
}
static void STDMETHODCALLTYPE ConflictHook(ID3D11DeviceContext*,UINT,UINT,UINT) { /* deliberately never enabled */ }
static __declspec(noinline) void STDMETHODCALLTYPE IndirectA(ID3D11DeviceContext* c,ID3D11Buffer* a,UINT offset) {
    auto& s=*reinterpret_cast<Surface*>(c); ++s.calls; s.arguments=a; s.offset=offset; s.indirect=true;
}
static __declspec(noinline) void STDMETHODCALLTYPE IndirectB(ID3D11DeviceContext* c,ID3D11Buffer* a,UINT offset) {
    IndirectA(c,a,offset); reinterpret_cast<Surface*>(c)->x=321;
}
static void Bind(ID3D11DeviceContext* c,UINT first,UINT n,const void* v) {
    auto& s=*reinterpret_cast<Surface*>(c); ++s.bindCalls; s.first=first; s.count=n; s.pointer=v;
    s.table[41]=s.nextDirect; s.table[42]=s.nextIndirect;
}
static __declspec(noinline) void STDMETHODCALLTYPE Resources(ID3D11DeviceContext* c,UINT first,UINT n,ID3D11ShaderResourceView* const* v) { Bind(c,first,n,v); }
static __declspec(noinline) void STDMETHODCALLTYPE UAVs(ID3D11DeviceContext* c,UINT first,UINT n,ID3D11UnorderedAccessView* const* v,const UINT* counts) {
    Bind(c,first,n,v); reinterpret_cast<Surface*>(c)->initial=counts;
}
static __declspec(noinline) void STDMETHODCALLTYPE Shader(ID3D11DeviceContext* c,ID3D11ComputeShader* shader,ID3D11ClassInstance* const* ci,UINT n) {
    Bind(c,0,n,ci); reinterpret_cast<Surface*>(c)->arguments=reinterpret_cast<ID3D11Buffer*>(shader);
}
static __declspec(noinline) void STDMETHODCALLTYPE Samplers(ID3D11DeviceContext* c,UINT first,UINT n,ID3D11SamplerState* const* v) {
    Bind(c,first,n,v); reinterpret_cast<Surface*>(c)->y=2;
}
static __declspec(noinline) void STDMETHODCALLTYPE Buffers(ID3D11DeviceContext* c,UINT first,UINT n,ID3D11Buffer* const* v) {
    Bind(c,first,n,v); reinterpret_cast<Surface*>(c)->z=3;
}
static void Observe(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch& d) {
    auto& s=*reinterpret_cast<Surface*>(c); ++s.observed; s.last=d;s.beforeCalls=s.calls;
}
static void ObserveAfter(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch& d) {
    auto& s=*reinterpret_cast<Surface*>(c);++s.after;
    Check(s.calls==s.beforeCalls+1 && d.indirect==s.last.indirect,"post callback ran before original or duplicated");
}
static void Run() {
    std::array<uintptr_t,115> table{}; table[112]=reinterpret_cast<uintptr_t>(&Type);
    const std::array<uintptr_t,7> entries{reinterpret_cast<uintptr_t>(&DirectA),reinterpret_cast<uintptr_t>(&IndirectA),
        reinterpret_cast<uintptr_t>(&Resources),reinterpret_cast<uintptr_t>(&UAVs),reinterpret_cast<uintptr_t>(&Shader),
        reinterpret_cast<uintptr_t>(&Samplers),reinterpret_cast<uintptr_t>(&Buffers)};
    for(size_t i=0;i<entries.size();++i) table[Observer::Slots[i]]=entries[i];
    Surface s{table.data(),reinterpret_cast<uintptr_t>(&DirectB),reinterpret_cast<uintptr_t>(&IndirectB)};
    auto* c=reinterpret_cast<ID3D11DeviceContext*>(&s);
    Check(Observer::Attach(c,Observe,ObserveAfter),"fake compute attach failed");
    Check(Observer::ActiveFor(c,Observe,ObserveAfter),"active exact callbacks not certified");
    Check(!Observer::ActiveFor(c,Observe) && !Observer::ActiveFor(nullptr,Observe,ObserveAfter),"wrong callback/context certified");
    Check(Observer::Counters().entries==7,"unexpected initial compute entry count");
    ID3D11ShaderResourceView* srvs[]{reinterpret_cast<ID3D11ShaderResourceView*>(0x1234)};
    reinterpret_cast<decltype(&Resources)>(table[67])(c,3,1,srvs);
    Check(s.bindCalls==1 && s.first==3 && s.count==1 && s.pointer==srvs,"CS resource binding altered");
    Check(Observer::Counters().entries==9,"within-frame dispatch entry replacement not learned after binding");
    reinterpret_cast<decltype(&DirectA)>(table[41])(c,4,2,1);
    Check(s.calls==1 && s.observed==1 && s.x==4 && s.y==2 && s.z==1,"nested public direct forwarding duplicated/lost");
    Check(s.last.x==4 && s.last.y==2 && s.last.z==1 && !s.last.indirect && s.last.caller,"direct provenance missing");
    auto* args=reinterpret_cast<ID3D11Buffer*>(0x5678);
    reinterpret_cast<decltype(&IndirectA)>(table[42])(c,args,12);
    Check(s.calls==2 && s.observed==2 && s.arguments==args && s.offset==12,"indirect arguments/forwarding changed");
    Check(s.last.indirect && s.last.arguments==reinterpret_cast<uintptr_t>(args) && s.last.offset==12,"indirect provenance wrong");
    Check(s.after==2,"nested public forwarding duplicated/lost post callback");
    reinterpret_cast<decltype(&DirectA)>(table[41])(c,0,2,1);
    Check(s.calls==3 && s.observed==2 && Observer::Counters().zero==1,"zero dispatch not forwarded or falsely observed");
    Check(s.after==2,"zero dispatch falsely post-observed");
    Surface foreign{table.data()}; auto* f=reinterpret_cast<ID3D11DeviceContext*>(&foreign);
    reinterpret_cast<decltype(&DirectA)>(table[41])(f,4,2,1);
    Check(foreign.calls==1 && foreign.observed==0 && Observer::Counters().foreign==1,"foreign context observed/blocked");
    Check(foreign.after==0,"foreign context post-observed");
    Check(!Observer::Attach(f,Observe),"observer accepted another context");
    UINT initial[]{UINT(-1)}; ID3D11UnorderedAccessView* uav[]{nullptr};
    reinterpret_cast<decltype(&UAVs)>(table[68])(c,4,1,uav,initial);
    Check(s.pointer==uav && s.initial==initial && s.first==4,"UAV binding/counts altered");
    ID3D11ClassInstance* ci[]{nullptr}; auto* shader=reinterpret_cast<ID3D11ComputeShader*>(0x1234);
    reinterpret_cast<decltype(&Shader)>(table[69])(c,shader,ci,1);
    Check(s.pointer==ci && s.count==1 && s.arguments==reinterpret_cast<ID3D11Buffer*>(shader),"shader/class binding altered");
    ID3D11SamplerState* samplers[]{nullptr}; reinterpret_cast<decltype(&Samplers)>(table[70])(c,2,1,samplers);
    Check(s.pointer==samplers && s.first==2 && s.count==1,"sampler binding altered");
    ID3D11Buffer* buffers[]{nullptr}; reinterpret_cast<decltype(&Buffers)>(table[71])(c,6,1,buffers);
    Check(s.pointer==buffers && s.first==6 && s.count==1,"constant buffer binding altered");
    Check(s.bindCalls==5 && Observer::Counters().bindings==5,"CS bindings lost/duplicated");
    Observer::Pause(); const auto counts=Observer::Counters();
    Check(!Observer::ActiveFor(c,Observe,ObserveAfter),"paused callbacks still certified");
    reinterpret_cast<decltype(&DirectA)>(table[41])(c,4,2,1);
    reinterpret_cast<decltype(&Buffers)>(table[71])(c,6,1,buffers);
    Check(s.calls==4 && s.observed==2 && s.bindCalls==6,"paused observer altered originals");
    Check(s.after==2,"paused observer ran post callback");
    Check(Observer::Counters().direct==counts.direct && Observer::Counters().bindings==counts.bindings,"paused diagnostic still collecting");
    Check(Observer::Attach(c,Observe),"compute observer failed to resume known entries");
    Check(Observer::ActiveFor(c,Observe) && !Observer::ActiveFor(c,Observe,ObserveAfter),"replaced callback pair still certified");
    void* foreignTrampoline=nullptr;
    Check(MH_CreateHook(reinterpret_cast<void*>(&Conflict),reinterpret_cast<void*>(&ConflictHook),&foreignTrampoline)==MH_OK,
        "failed to establish conflicting observer fixture");
    s.nextDirect=reinterpret_cast<uintptr_t>(&Conflict);
    reinterpret_cast<decltype(&Buffers)>(table[71])(c,6,1,buffers);
    Check(s.bindCalls==7 && Observer::Counters().failed && !Observer::Installed(),"conflicting entry did not fail closed");
    const auto failure=Observer::LastFailure();
    Check(std::string_view(failure.reason)=="create_hook" && failure.slot==41 &&
        failure.target==reinterpret_cast<uintptr_t>(&Conflict) && failure.status==MH_ERROR_ALREADY_CREATED,
        "compute conflict did not preserve first failing public entry/status");
    Check(!Observer::ActiveFor(c,Observe),"failed discovery still certified");
    reinterpret_cast<decltype(&DirectA)>(table[41])(c,4,2,1);
    Check(s.calls==5 && s.observed==2 && s.x==14,"conflicting hook failure changed original dispatch");
    Check(!Observer::Attach(c,Observe),"failed observer silently resumed");
    Check(MH_RemoveHook(reinterpret_cast<void*>(&Conflict))==MH_OK,"failed to release never-enabled fixture hook");
}
} // namespace compute_observer_test
