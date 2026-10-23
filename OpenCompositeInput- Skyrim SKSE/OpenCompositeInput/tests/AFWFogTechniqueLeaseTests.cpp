#include "../src/AFWFogTechniqueLease.h"
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>

namespace {
using Microsoft::WRL::ComPtr;
unsigned checks = 0;
void Require(bool v,const char* message){++checks;if(!v)throw std::runtime_error(message);}
void HR(HRESULT v,const char* message){Require(SUCCEEDED(v),message);}
constexpr uintptr_t Fog = 0x18fa2f8, Other = 0x18fa450, Shader = 0x10000;
constexpr uint64_t Seq = 80;
}
int main()try{
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context,other,deferred;
    HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context),"WARP device");
    ComPtr<ID3D11Device> otherDevice;
    HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&otherDevice,nullptr,&other),"other context");
    HR(device->CreateDeferredContext(0,&deferred),"deferred context");
    ComPtr<ID3DBlob> code,error;const char* shader="float4 main():SV_Target{return float4(1,0.5,0.25,1);}";
    HR(D3DCompile(shader,std::strlen(shader),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&code,&error),"shader compile");
    ComPtr<ID3D11PixelShader> a,b;
    HR(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&a),"PS A");
    HR(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&b),"PS B");
    afw_fog::TechniqueLease lease;
    Require(!lease.OwnerThreadId(),"unconfigured lease has an owner");
    auto setup=[&]{lease.SetFrame(context.Get(),Seq,Fog,true);Require(lease.OpenWindow(context.Get(),Seq),"open current window");context->PSSetShader(a.Get(),nullptr,0);};
    auto complete=[&](uint64_t token){return lease.Complete(context.Get(),token,Shader,Fog,0,0,false,true);};
    auto arm=[&]{auto t=lease.Begin(context.Get());Require(t&&complete(t)&&lease.Armed(),"exact Fog arm");return t;};
    Require(!lease.Begin(context.Get())&&!lease.ConsumeFirstDraw(context.Get(),Seq),"unconfigured lease accepted");
    lease.SetFrame(context.Get(),Seq,Fog,false);Require(!lease.OpenWindow(context.Get(),Seq),"inactive trial opened");
    const DWORD ownerThread=GetCurrentThreadId();
    Require(lease.OwnerThreadId()==ownerThread,"inactive SetFrame did not identify first owner");
    DWORD observedOwner=0,foreignCaller=0;bool foreignOpened=true;
    std::thread startup([&]{
        foreignCaller=GetCurrentThreadId();observedOwner=lease.OwnerThreadId();
        lease.SetFrame(context.Get(),Seq+1,Fog,true);
        foreignOpened=lease.OpenWindow(context.Get(),Seq+1);
        lease.Reset();
    });startup.join();
    Require(observedOwner==ownerThread&&foreignCaller!=ownerThread&&!foreignOpened&&lease.OwnerThreadId()==ownerThread,
        "foreign startup resume migrated inactive ownership");
    lease.SetFrame(context.Get(),Seq+1,Fog,true);
    Require(lease.OpenWindow(context.Get(),Seq+1),"original startup owner failed to resume");
    lease.Reset();Require(lease.OwnerThreadId()==ownerThread,"Reset silently released thread ownership");
    lease.SetFrame(deferred.Get(),Seq,Fog,true);Require(!lease.OpenWindow(deferred.Get(),Seq),"deferred trial opened");
    lease.SetFrame(context.Get(),Seq,0,true);Require(!lease.OpenWindow(context.Get(),Seq),"missing vtable opened");
    setup();const auto t=arm();
    Require(lease.ConsumeFirstDraw(context.Get(),Seq)&&!lease.Armed(),"exact PS did not consume");
    Require(!lease.ConsumeFirstDraw(context.Get(),Seq)&&!complete(t),"draw token reused/rearmed");
    arm();context->PSSetShader(b.Get(),nullptr,0);
    Require(!lease.ConsumeFirstDraw(context.Get(),Seq)&&!lease.Armed(),"wrong bound PS accepted");
    context->PSSetShader(a.Get(),nullptr,0);Require(!lease.ConsumeFirstDraw(context.Get(),Seq),"wrong PS attempt did not spend token");
    const auto current=arm();lease.SetFrame(context.Get(),Seq,Fog,true);
    Require(lease.Armed()&&lease.ConsumeFirstDraw(context.Get(),Seq),"unchanged frame unnecessarily reset");
    Require(!complete(current),"unchanged frame allowed consumed completion");
    setup();arm();Require(!lease.ConsumeFirstDraw(context.Get(),Seq+1)&&!lease.Armed(),"wrong sequence accepted/unspent");
    arm();const auto next=lease.Begin(context.Get());
    Require(!lease.Armed()&&!lease.Complete(context.Get(),next,Shader,Other,0,0,false,true),"other technique failed invalidation");
    Require(!complete(next),"failed completion retried as Fog");
    for(unsigned variant=0;variant<5;++variant){
        const auto token=lease.Begin(context.Get());
        Require(!lease.Complete(context.Get(),token,variant==0?0:Shader,Fog,variant==1?1:0,variant==2?1:0,variant==3,variant!=4),"invalid Fog metadata accepted");
        Require(!lease.Armed()&&!complete(token),"invalid completion retried");
    }
    context->PSSetShader(nullptr,nullptr,0);const auto nullToken=lease.Begin(context.Get());
    Require(!complete(nullToken)&&!lease.Armed(),"null bound PS accepted");context->PSSetShader(a.Get(),nullptr,0);
    Require(!complete(nullToken),"null PS completion retried");
    const auto outer=lease.Begin(context.Get()),inner=lease.Begin(context.Get());
    Require(inner>outer&&complete(inner),"nested entry serial did not advance");
    Require(!complete(outer)&&!lease.Armed()&&!lease.ConsumeFirstDraw(context.Get(),Seq),"outer completion left nested permission");
    const auto interrupted=lease.Begin(context.Get());Require(!lease.ConsumeFirstDraw(context.Get(),Seq),"mid-Begin draw accepted");
    Require(!complete(interrupted),"intervening draw allowed rearm");
    const auto dispatched=lease.Begin(context.Get());lease.Invalidate(context.Get());
    Require(!complete(dispatched)&&!lease.Armed(),"dispatch allowed rearm");
    arm();lease.CloseWindow(context.Get());Require(!lease.Armed()&&!lease.WindowOpen()&&!lease.Begin(context.Get()),"HDR/Submit window close failed");
    setup();const auto closed=lease.Begin(context.Get());lease.CloseWindow();
    Require(!complete(closed),"window close during original allowed completion");
    setup();arm();const auto serial=lease.Serial();
    Require(!lease.Begin(other.Get())&&!lease.ConsumeFirstDraw(other.Get(),Seq)&&!lease.OpenWindow(other.Get(),Seq),"foreign context accepted");
    lease.Invalidate(other.Get());lease.CloseWindow(other.Get());
    Require(lease.Serial()==serial&&lease.Armed()&&lease.WindowOpen(),"foreign context mutated owner lease");
    bool foreignBegin=false,foreignDraw=false;
    std::thread thread([&]{foreignBegin=lease.Begin(context.Get())!=0;foreignDraw=lease.ConsumeFirstDraw(context.Get(),Seq);
        lease.Invalidate();lease.CloseWindow();lease.Reset();lease.SetFrame(other.Get(),Seq+1,Other,false);});thread.join();
    Require(!foreignBegin&&!foreignDraw&&lease.Armed()&&lease.Serial()==serial,"foreign thread mutated owner COM/plain state");
    Require(!lease.ConsumeFirstDraw(context.Get(),Seq)&&!lease.Armed()&&!lease.WindowOpen(),"foreign revocation left owner permission alive");
    setup();const auto foreignInterrupted=lease.Begin(context.Get());
    std::thread interrupt([&]{lease.Begin(context.Get());});interrupt.join();
    Require(!complete(foreignInterrupted)&&!lease.Armed(),"foreign Begin allowed older completion");
    const auto acknowledged=arm();
    Require(acknowledged>foreignInterrupted&&lease.ConsumeFirstDraw(context.Get(),Seq),"fresh owner Begin could not acknowledge revocation");
    arm();std::thread dispatch([&]{lease.Invalidate(context.Get());});dispatch.join();
    Require(!lease.ConsumeFirstDraw(context.Get(),Seq)&&!lease.Armed(),"same-context foreign dispatch preserved permission");
    arm();std::thread unrelated([&]{lease.Invalidate(other.Get());lease.CloseWindow(other.Get());});unrelated.join();
    Require(lease.ConsumeFirstDraw(context.Get(),Seq),"known unrelated context revoked owner token");
    arm();std::thread close([&]{lease.CloseWindow(context.Get());});close.join();
    Require(!lease.Begin(context.Get())&&!lease.WindowOpen()&&!lease.Armed(),"foreign close was acknowledged as an open window");
    setup();
    const auto oldFrame=lease.Begin(context.Get());lease.SetFrame(context.Get(),Seq+1,Fog,true);
    Require(!lease.WindowOpen()&&!complete(oldFrame),"new frame retained window/token");
    setup();arm();const auto beforeReset=lease.Serial();lease.Reset();
    Require(!lease.Armed()&&!lease.WindowOpen()&&lease.Serial()>beforeReset,"reset lost monotonic invalidation");
    Require(!lease.Begin(context.Get())&&!lease.ConsumeFirstDraw(context.Get(),Seq),"reset permission survived");
    setup();arm();a.Reset();Require(lease.ConsumeFirstDraw(context.Get(),Seq),"retained PS identity lifetime lost");
    std::printf("AFW Fog technique lease: %u checks passed; WARP identity, one-use, nested/epoch/window/foreign invalidation.\n",checks);return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAILED: %s\n",e.what());return 1;}
