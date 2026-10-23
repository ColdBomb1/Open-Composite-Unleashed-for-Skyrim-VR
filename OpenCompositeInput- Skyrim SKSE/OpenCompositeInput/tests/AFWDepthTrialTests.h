#pragma once
#include "../src/AFWDepthTrial.h"
#include "../src/AFWMaterialBoundaryProbe.h"
#include "../src/AFWComputeReadObserver.h"
#include "../src/AFWDepthClearObserver.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWTrialGpuTimer.h"
#include <thread>
#include "AFWComputeObserverTests.h"

static afw_probe::MaterialBoundaryProbe* boundaryTestProbe=nullptr;
static unsigned computeCallbacks=0;
static void ObserveComputeTest(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch& dispatch) {
    ++computeCallbacks; if(boundaryTestProbe) boundaryTestProbe->BeforeDispatch(c,dispatch);
}
static unsigned clearCallbacks=0;
static afw_probe::NativeSceneDepthClient* clearTestClient=nullptr;
static void ObserveClearTest(ID3D11DeviceContext* c,ID3D11DepthStencilView* d,UINT f,FLOAT z,UINT8) {
    ++clearCallbacks;
    if(clearTestClient) clearTestClient->ObserveClear(c,d,55,observerIdentity,f,z);
}
// Fake COM surface only: never replace the real runtime's vtable or alter its
// threading mode. Two public entries, one forwarding to the other, reproduce
// mutable-entry discovery and nested-hook forwarding deterministically.
struct FakeClearSurface { uintptr_t* table; unsigned calls=0,callbacks=0; UINT flags=0; FLOAT depth=0; UINT8 stencil=0; };
struct FakeClearTag {};
static __declspec(noinline) D3D11_DEVICE_CONTEXT_TYPE STDMETHODCALLTYPE FakeType(ID3D11DeviceContext*) { return D3D11_DEVICE_CONTEXT_IMMEDIATE; }
static __declspec(noinline) void STDMETHODCALLTYPE FakeClearA(ID3D11DeviceContext* c,ID3D11DepthStencilView*,UINT f,FLOAT z,UINT8 s) {
    auto& x=*reinterpret_cast<FakeClearSurface*>(c); ++x.calls; x.flags=f; x.depth=z; x.stencil=s;
}
static __declspec(noinline) void STDMETHODCALLTYPE FakeClearB(ID3D11DeviceContext* c,ID3D11DepthStencilView* d,UINT f,FLOAT z,UINT8 s) {
    FakeClearA(c,d,f,z,s);
    // Make this a distinct hookable non-tail entry under Release optimization.
    reinterpret_cast<FakeClearSurface*>(c)->flags|=0x100;
}
static void ObserveFakeClear(ID3D11DeviceContext* c,ID3D11DepthStencilView*,UINT f,FLOAT z,UINT8 s) {
    auto& x=*reinterpret_cast<FakeClearSurface*>(c);
    Check(x.calls==x.callbacks+1 && x.depth==z && x.stencil==s && (x.flags&f)==f,"clear observer ran before/duplicated original");
    ++x.callbacks;
}

static void RunDepthTrialTests(ID3D11Device* device,ID3D11DeviceContext* context) {
    compute_observer_test::Run();
    using T=afw_probe::DepthTrial;
    const auto epoch=T::Clock::time_point{};
    T trial;
    uint64_t calls=0; unsigned sequence=0;
    for(unsigned ms=0;ms<=50100;ms+=20) {
        const auto before=trial.phase;
        trial.Tick(++sequence,true,123,calls,0,0,epoch+std::chrono::milliseconds(ms));
        if(before!=trial.phase) trial.SetPhaseTick(ms);
        calls+=trial.Retain()?7:0;
        trial.GpuSample(sequence,ms,ms,trial.Retain()?5.0:2.0);
        trial.GpuSample(sequence,ms,ms,90.0); // Duplicate must never count.
        trial.GpuSample(100000+sequence,0,ms,90.0); // Wrong phase/old origin.
        Check(trial.Retain()==((ms>=18000 && ms<26000)||(ms>=34000 && ms<50000)),"depth trial retention timing incorrect");
        Check(trial.Observe()==(ms>=34000 && ms<50000),"capture contaminated A-B-A performance phases");
    }
    Check(trial.phase==T::Finished && !trial.Retain(),"trial failed to return to ordinary AFW");
    Check(trial.Report().find("gpu_elapsed_mean_ms=5")!=std::string::npos,"stereo-depth GPU samples missing");
    Check(trial.Report().find("gpu_elapsed_mean_ms=2")!=std::string::npos,"baseline GPU samples missing");
    Check(trial.Report().find("gpu_elapsed_mean_ms=90")==std::string::npos,"stale/duplicate GPU samples used");
    Check(trial.Report().find("gpu_cost_comparison_available=1")!=std::string::npos,"valid measurement marked unavailable");
    T inactive;
    T hands;hands.VisibleHands(true);
    for(unsigned ms=0;ms<=147000;ms+=100){
        hands.Tick(ms+1,true,123,ms,0,0,epoch+std::chrono::milliseconds(ms));
        Check(hands.Retain()==(ms>=18000&&ms<138000),"visible hands activation window wrong");
        Check(!hands.Observe(),"visible hands test armed heavyweight captures");
    }
    Check(hands.phase==T::Finished,"visible hands did not return to baseline");
    for(unsigned ms=0;ms<=50100;ms+=20) inactive.Tick(ms+1,true,1,0,0,ms,epoch+std::chrono::milliseconds(ms));
    Check(inactive.Report().find("invalid_reason=no_stereo_depth_draws_issued")!=std::string::npos,"inactive depth trial mislabeled successful");
    Check(inactive.Report().find("invalid_reason=insufficient_gpu_samples")!=std::string::npos,"missing GPU timings treated as zero cost");
    T interrupted;
    interrupted.Tick(1,true,3,0,0,0,epoch);
    interrupted.Tick(2,true,3,0,0,0,epoch+std::chrono::seconds(19));
    interrupted.Tick(3,false,3,0,0,0,epoch+std::chrono::seconds(20));
    Check(interrupted.phase==T::Aborted && !interrupted.Retain(),"menu did not abort retention");
    T changed;
    changed.Tick(1,true,3,0,0,0,epoch); changed.Tick(2,true,4,0,0,0,epoch+std::chrono::seconds(19));
    Check(changed.phase==T::Aborted,"target identity change accepted in trial");

    T boundaryOnly; boundaryOnly.BoundaryOnly(true);
    uint64_t depthCalls=0;
    for(unsigned ms=0;ms<=27000;ms+=20) {
        boundaryOnly.Tick(ms+1,true,3,depthCalls,0,0,epoch+std::chrono::milliseconds(ms));
        depthCalls+=boundaryOnly.Retain()?7:0;
        Check(boundaryOnly.Observe()==(ms>=10000 && ms<26000),"boundary-only capture schedule wrong");
        Check(boundaryOnly.phase!=T::Baseline && boundaryOnly.phase!=T::StereoDepth && boundaryOnly.phase!=T::Recovery,
            "boundary-only mode repeated the cost trial");
    }
    Check(boundaryOnly.Report().find("depth_execution_observed=1")!=std::string::npos,"boundary-only depth execution missing");
    Check(boundaryOnly.Report().find("gpu_measurement=not_requested_boundary_only")!=std::string::npos,"boundary-only report claims timing measurement");

    using FakeObserver=afw_probe::DepthClearObserver<FakeClearTag>;
    std::array<uintptr_t,115> table{};
    table[112]=reinterpret_cast<uintptr_t>(&FakeType);
    FakeClearSurface fake{table.data()}; auto* fakeContext=reinterpret_cast<ID3D11DeviceContext*>(&fake);
    for(auto entry:{&FakeClearA,&FakeClearB,&FakeClearA}) {
        table[53]=reinterpret_cast<uintptr_t>(entry);
        Check(FakeObserver::Attach(fakeContext,ObserveFakeClear),"clear observer failed changed entry discovery");
        reinterpret_cast<decltype(&FakeClearA)>(table[53])(fakeContext,nullptr,D3D11_CLEAR_DEPTH,.25f,7);
    }
    Check(fake.calls==3 && fake.callbacks==3 && FakeObserver::Count()==2,"changed clear entry lost or duplicated calls");
    Check(afw_probe::DepthClearObserver<>::Attach(context,ObserveClearTest),"real clear observer attach failed");

    afw_scene_depth::TrialGpuTimer timer;
    Check(timer.Init(device),"trial GPU timer init failed");
    Check(timer.BeginFrame(111,false).ms==0 && !timer.Pending(),"unarmed timer issued queries");
    D3D11_TEXTURE2D_DESC timingDesc{}; timingDesc.Width=timingDesc.Height=512;
    timingDesc.ArraySize=timingDesc.MipLevels=timingDesc.SampleDesc.Count=1;
    timingDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; timingDesc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> timingTarget; ComPtr<ID3D11RenderTargetView> timingRTV;
    HR(device->CreateTexture2D(&timingDesc,nullptr,&timingTarget));
    HR(device->CreateRenderTargetView(timingTarget.Get(),nullptr,&timingRTV));
    timer.BeginFrame(123,true);
    Check(timer.Open() && timer.Pending(),"armed timer did not begin");
    timer.BeginFrame(456,true); // An open sample must retain the original epoch.
    for(unsigned i=0;i<64;++i) {
        const float color[]{float(i)/64,.25f,.5f,1}; context->ClearRenderTargetView(timingRTV.Get(),color);
    }
    timer.EndFrame(); timer.EndFrame(); // Never double-end a pending query.
    context->Flush(); // Test-only: runtime does not wait or flush.
    afw_scene_depth::TrialGpuTimer::Sample timing;
    for(unsigned i=0;i<1000 && timer.Pending() && !timer.Failed();++i) {
        timing=timer.BeginFrame(789,false);
        if(!timing.ms) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if(timer.Failed() || timer.Pending() || timing.ms<=0 || timing.beginTick!=123)
        std::cerr<<"GPU timing test: failed="<<timer.Failed()<<" pending="<<timer.Pending()<<" ms="<<timing.ms<<" origin="<<timing.beginTick<<'\n';
    Check(!timer.Failed() && !timer.Pending() && timing.ms>0 && timing.beginTick==123,"GPU timer lost pending sample/origin");
    Check(!timer.Open(),"disabled timer restarted queries");
    timer.Reset();

    context->ClearState();
    D3D11_TEXTURE2D_DESC td{}; td.Width=32; td.Height=16; td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM; td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> color,out,aux;
    HR(device->CreateTexture2D(&td,nullptr,&color));
    ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11ShaderResourceView> srv;
    HR(device->CreateRenderTargetView(color.Get(),nullptr,&rtv)); HR(device->CreateShaderResourceView(color.Get(),nullptr,&srv));
    HR(device->CreateTexture2D(&td,nullptr,&aux));
    ComPtr<ID3D11RenderTargetView> auxRTV; HR(device->CreateRenderTargetView(aux.Get(),nullptr,&auxRTV));
    td.BindFlags=D3D11_BIND_UNORDERED_ACCESS; HR(device->CreateTexture2D(&td,nullptr,&out));
    ComPtr<ID3D11UnorderedAccessView> uav; HR(device->CreateUnorderedAccessView(out.Get(),nullptr,&uav));
    auto code=Compile("Texture2D<float4> a:register(t0); RWTexture2D<float4> b:register(u0); [numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){b[p.xy]=a.Load(int3(p.xy,0));}","main","cs_5_0");
    ComPtr<ID3D11ComputeShader> cs; HR(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs));
    const GUID debugName{0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
    const char shaderLabel[]="material_copy_fixture";
    HR(cs->SetPrivateData(debugName,sizeof(shaderLabel)-1,shaderLabel));
    D3D11_BUFFER_DESC indirectDesc{}; indirectDesc.ByteWidth=12; indirectDesc.Usage=D3D11_USAGE_DEFAULT;
    indirectDesc.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    const UINT groups[]{4,2,1}; D3D11_SUBRESOURCE_DATA argsData{groups};
    ComPtr<ID3D11Buffer> args; HR(device->CreateBuffer(&indirectDesc,&argsData,&args));
    Check(afw_probe::ComputeReadObserver::Attach(context,ObserveComputeTest),"compute observer attach failed");
    for(const auto format:{DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R32_TYPELESS}) {
        td.Format=format; td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> z; HR(device->CreateTexture2D(&td,nullptr,&z));
        D3D11_DEPTH_STENCIL_VIEW_DESC vd{}; vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        vd.Format=format==DXGI_FORMAT_R24G8_TYPELESS?DXGI_FORMAT_D24_UNORM_S8_UINT:DXGI_FORMAT_D32_FLOAT;
        ComPtr<ID3D11DepthStencilView> dsv; HR(device->CreateDepthStencilView(z.Get(),&vd,&dsv));
        const auto id=reinterpret_cast<uint64_t>(z.Get());
        afw_probe::NativeSceneDepthClient clearClient; clearClient.enabled=true;
        clearTestClient=&clearClient; observerIdentity=id;
        const auto oldClearCallbacks=clearCallbacks;
        context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1,0);
        Check(clearCallbacks==oldClearCallbacks+1 && clearClient.clearSequence==55 && clearClient.clearIdentity==id,
            "actual clear entry did not establish matching depth epoch");
        clearTestClient=nullptr;
        afw_probe::MaterialBoundaryProbe probe; boundaryTestProbe=&probe;
        const auto path=std::filesystem::temp_directory_path()/("OCU-material-test-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(format)+"-"+std::to_string(GetTickCount64()));
        probe.Arm(path); probe.Tick(context,1,0,id,true,0,0,0,epoch);
        Check(!probe.Active(),"material probe ignored warmup");
        for(unsigned eye=0;eye<2;++eye) {
            const auto now=epoch+std::chrono::seconds(10+eye*3);
            context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,eye?.75f:.375f,0);
            const auto expected=Read(device,context,z.Get());
            context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.125f,0);
            const float clear[]{.25f,.5f,.75f,1}; context->ClearRenderTargetView(rtv.Get(),clear);
            const auto expectedColor=Read(device,context,color.Get());
            ID3D11ShaderResourceView* nullSRV=nullptr; context->CSSetShaderResources(0,1,&nullSRV);
            auto* rt=rtv.Get(); context->OMSetRenderTargets(1,&rt,dsv.Get());
            probe.Tick(context,2000+eye*2000,eye,id,true,21,0,0,now);
            Check(probe.Active(),"material probe did not select both eye parities");
            probe.BeforeDraw(context); // Candidate attachment observation, not a fabricated draw.
            // Flood slot-zero-only shadow-mask candidates. They must not take
            // the snapshot or consume the later multi-MRT dependency trace.
            context->OMSetRenderTargets(0,nullptr,nullptr);
            context->CSSetShader(cs.Get(),nullptr,0); auto* zero=srv.Get(); context->CSSetShaderResources(0,1,&zero);
            for(unsigned repeat=0;repeat<120;++repeat) probe.BeforeDispatch(context);
            context->CSSetShaderResources(0,1,&nullSRV);
            // Change depth after the early candidate. The saved plane must be
            // from the later, higher-MRT consumer, not the early shadow mask.
            context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,eye?.75f:.375f,0);
            ID3D11RenderTargetView* mrt[]{auxRTV.Get(),rtv.Get()}; context->OMSetRenderTargets(2,mrt,dsv.Get());
            probe.BeforeDraw(context);
            context->OMSetRenderTargets(0,nullptr,nullptr);
            context->CSSetShader(cs.Get(),nullptr,0); auto* sr=srv.Get(); auto* ur=uav.Get();
            context->CSSetShaderResources(0,1,&sr); context->CSSetUnorderedAccessViews(0,1,&ur,nullptr);
            const auto count=computeCallbacks; context->Dispatch(4,2,1);
            Check(computeCallbacks==count+1,"compute observer recursed/dropped callback");
            Check(Read(device,context,out.Get())==expectedColor,"compute original call was changed or swallowed");
            const FLOAT zeros[4]{}; context->ClearUnorderedAccessViewFloat(uav.Get(),zeros);
            context->DispatchIndirect(args.Get(),0);
            Check(computeCallbacks==count+2,"indirect compute observer recursed/dropped callback");
            Check(Read(device,context,out.Get())==expectedColor,"indirect compute work changed or swallowed");
            ComPtr<ID3D11ComputeShader> actual; context->CSGetShader(&actual,nullptr,nullptr);
            Check(actual==cs,"probe altered compute shader");
            // This later clear must not alter the frozen depth snapshot.
            context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1,0);
            context->Flush(); // Test-only completion. Runtime never Flushes/waits.
            for(unsigned i=0;i<1000 && probe.saved<=eye && probe.failure.empty();++i) {
                probe.Tick(context,2001+eye*2000+i,eye,id,true,42,0,0,now+std::chrono::seconds(1));
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            Check(probe.failure.empty(),"material probe runtime failure");
            Check(probe.saved==eye+1,"material probe background bundle not saved");
            const auto file=path/("sample-"+std::to_string(eye+1));
            std::ifstream data(file.string()+"-depth.bin",std::ios::binary);
            std::vector<uint32_t> saved(expected.size()); data.read(reinterpret_cast<char*>(saved.data()),saved.size()*4);
            Check(bool(data) && saved==expected,"saved current-depth snapshot not exact");
            std::ifstream meta(file.string()+".txt"); const std::string text{std::istreambuf_iterator<char>(meta),{}};
            Check(text.find("mrt1@0")!=std::string::npos,"higher MRT consumer lost to duplicate shadow-mask events");
            Check(text.find("compute_bindings shader=")!=std::string::npos && text.find(" u0=")!=std::string::npos,
                "compute input/output binding record missing");
            Check(text.find("label=\"material_copy_fixture\"")!=std::string::npos && text.find("compute_callsite caller=")!=std::string::npos,
                "compute shader name or module callsite missing");
            Check(text.find("repeated_read_events=120")!=std::string::npos,"duplicate candidate events not suppressed");
            Check(text.find("visibility_certified=0")!=std::string::npos && text.find("depth_is_native_oracle=0")!=std::string::npos,"probe mislabeled depth as oracle");
        }
        Check(probe.Done(),"probe did not stop after two parities");
        boundaryTestProbe=nullptr;
    }
    context->ClearState();
}
