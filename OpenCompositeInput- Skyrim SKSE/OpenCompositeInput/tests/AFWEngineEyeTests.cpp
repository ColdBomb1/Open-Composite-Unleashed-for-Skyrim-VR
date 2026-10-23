#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <cstring>
static int profilerSamples=0;
namespace SKSE::log {
template<class... T> void info(const char* format,T&&...){if(std::strstr(format,"AFW EngineEye sample"))++profilerSamples;}
template<class... T> void warn(const char*,T&&...){}
template<class... T> void error(const char*,T&&...){}
}
#include "../src/AFWEngineEyeScope.h"
#include "../src/AFWComputeCatalog.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWTrialGpuTimer.h"
using afw_engine::Ptr;
static void Check(bool b,const char* why){if(!b)throw std::runtime_error(why);}
static void HR(HRESULT h){if(FAILED(h))throw std::runtime_error("HRESULT "+std::to_string(uint32_t(h)));}
static ID3D11DeviceContext* restoreContext=nullptr;
static ID3D11Buffer* restoreBuffer=nullptr;
static std::array<float,12>* restoreConstants=nullptr;
static int restoreCalls=0;
static uint32_t dirtyFlags=0;
static int nativeFlushCalls=0;
static void FakeNativeFlush(bool compute){Check(!compute&&(dirtyFlags&0x400),"zero-dirty stereo restoration would be skipped");dirtyFlags=0;++nativeFlushCalls;}
static void RestoreGpu(bool compute){Check(!compute,"wrong engine flush type");(*restoreConstants)[1]=1;restoreContext->UpdateSubresource(restoreBuffer,0,nullptr,restoreConstants->data(),0,0);++restoreCalls;}
struct Includes:ID3DInclude {
    std::filesystem::path overlay,installed;
    HRESULT Open(D3D_INCLUDE_TYPE,LPCSTR name,LPCVOID,LPCVOID* data,UINT* bytes)override {
        auto path=overlay/name;if(!std::filesystem::exists(path))path=installed/name;
        std::ifstream in(path,std::ios::binary);if(!in)return E_FAIL;
        std::string text((std::istreambuf_iterator<char>(in)),{});
        auto* copy=new char[text.size()];std::memcpy(copy,text.data(),text.size());*data=copy;*bytes=UINT(text.size());return S_OK;
    }
    HRESULT Close(LPCVOID data)override{delete[] static_cast<const char*>(data);return S_OK;}
};
static const char* geometryFamily=nullptr;
static Ptr<ID3DBlob> Compile(const char* source,const char* stage,Includes& includes,bool vertex) {
    D3D_SHADER_MACRO defines[]={{"VR","1"},{"LIGHTING","1"},{vertex?"VSHADER":"PSHADER","1"},{geometryFamily?"AFW_GEOMETRY_FAMILY":nullptr,geometryFamily},{nullptr,nullptr}};
    Ptr<ID3DBlob> blob,error;
    auto hr=D3DCompile(source,std::strlen(source),"AFWEngineEyeTests",defines,&includes,"main",stage,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);return blob;
}
int main(int argc,char** argv)try {
    Check(argc>=4&&argc<=6,"usage: AFWEngineEyeTests overlayShaderRoot installedShaderRoot compiledShaderRoot [hardware|warp] [family:1|2|4]");
    const bool hardware=argc>=5&&std::string(argv[4])=="hardware";
    if(argc==6)geometryFamily=argv[5];
    Includes includes;includes.overlay=argv[1];includes.installed=argv[2];
    afw_isolation::State isolation;
    isolation.Begin(true);auto f=isolation.Current();
    Check(!isolation.Blank(0)&&!isolation.Blank(1),"unselected diagnostic frame blanked");
    Check(!isolation.Select(f.sequence-1,f.eye,true),"stale diagnostic decision accepted");
    Check(!isolation.Select(f.sequence,1-f.eye,true),"wrong source eye accepted");
    Check(isolation.Select(f.sequence,f.eye,true)&&isolation.Blank(1-f.eye)&&!isolation.Blank(f.eye),"wrong diagnostic partner cleared");
    isolation.Begin(true);auto next=isolation.Current();
    Check(next.eye!=f.eye&&!isolation.Blank(0)&&!isolation.Blank(1),"cadence depends on warp or stale decision survived");
    isolation.Select(next.sequence,next.eye,true);isolation.Suspend();
    Check(!isolation.Blank(0)&&!isolation.Select(next.sequence,next.eye,true),"suspended frame accepted suppression");
    using EarlyOp=afw_isolation::EarlyEyeOp;
    afw_isolation::EarlyEye early;early.token=1;
    Check(!isolation.Early(EarlyOp::Reserve,early),"reservation accepted while suspended");
    isolation.Begin(true);
    for(uint32_t token=1;token<=1000;++token){
        auto prior=isolation.Current();early={};early.token=token;
        Check(isolation.Early(EarlyOp::Reserve,early)&&early.valid&&early.advances==0,"early eye reservation");
        Check(early.eye!=prior.eye&&early.entrySequence==prior.sequence&&isolation.Current().sequence==prior.sequence&&isolation.Current().eye==prior.eye,"reservation changed previous frame or failed alternation");
        auto duplicate=early;Check(!isolation.Early(EarlyOp::Reserve,duplicate),"duplicate reservation replaced owner");
        auto foreign=early;++foreign.token;Check(!isolation.Early(EarlyOp::Read,foreign)&&!isolation.Early(EarlyOp::Release,foreign),"foreign token stole reservation");
        const auto depthEye=early.eye;
        isolation.Begin(true);auto world=isolation.Current();
        Check(isolation.Early(EarlyOp::Read,early)&&early.valid&&early.advances==1&&world.eye==depthEye&&world.sequence==early.sequence,"depth/world eye diverged across frame boundary");
        Check(isolation.Select(world.sequence,depthEye,true)&&isolation.Blank(1-depthEye)&&!isolation.Blank(depthEye),"reserved eye disagrees with submission");
        Check(isolation.Early(EarlyOp::Release,early)&&early.valid,"consumed reservation release");
        Check(!isolation.Early(EarlyOp::Read,early)&&!isolation.Early(EarlyOp::Release,early),"released reservation reused");
    }
    early={};early.token=1001;Check(isolation.Early(EarlyOp::Reserve,early),"missing begin reserve");
    Check(isolation.Early(EarlyOp::Release,early)&&early.advances==0,"missing begin was fabricated");
    early={};early.token=1002;Check(isolation.Early(EarlyOp::Reserve,early),"double begin reserve");
    isolation.Begin(true);isolation.Begin(true);
    Check(isolation.Early(EarlyOp::Release,early)&&!early.valid&&early.advances==2,"duplicate begin accepted");
    early={};early.token=1003;Check(isolation.Early(EarlyOp::Reserve,early),"interrupted reserve");
    isolation.Suspend();isolation.Begin(true);
    Check(isolation.Early(EarlyOp::Release,early)&&!early.valid,"load interruption restored stale reservation");
    early={};Check(!isolation.Early(EarlyOp::Reserve,early),"zero token accepted");
    early.token=1004;early.version=2;Check(!isolation.Early(EarlyOp::Reserve,early),"wrong early ABI accepted");
    early.version=1;early.size=0;Check(!isolation.Early(EarlyOp::Reserve,early),"wrong early ABI size accepted");
    early.size=sizeof(early);Check(!isolation.Early(static_cast<EarlyOp>(99),early),"unknown operation accepted");
    afw_engine::ProfileWindow window;
    Check(!window.Interrupt(),"idle benchmark interruption counted");
    Check(!window.ObserveShaders(37,728),"initial shader set restarts benchmark");
    window.Advance();window.Advance();
    Check(window.Interrupt()&&window.frames==0&&window.attempt==1,"load transition permanently aborts benchmark");
    window.ObserveShaders(37,728);window.Advance();
    Check(window.ObserveShaders(37,729)&&window.frames==0&&window.attempt==2,"shader compilation did not restart benchmark");
    window.Advance();Check(window.ObserveShaders(37,729,1)&&window.frames==0,"new D3D entrypoint failed to restart measurement");
    for(uint32_t phase=0;phase<4;++phase){
        Check(window.Phase()==phase,"ABBA phase boundary wrong");
        for(int frame=0;frame<256;++frame)window.Advance();
    }
    Check(window.Complete()&&window.Phase()==4,"benchmark did not complete after retry");
    Check(!window.Interrupt()&&!window.ObserveShaders(38,730),"completed measurement discarded by later gameplay");
    afw_engine::TraceSampler sampler;
    // Emulate a one-query timer with two-frame latency and input's next-frame
    // arming. Fixed periodic requests used to lock this timer onto one eye.
    bool armed=false;uint32_t pendingUntil=0;
    for(uint32_t frame=0;frame<1024;++frame){
        const auto phase=frame/256,eye=frame&1;
        const bool open=armed&&frame>=pendingUntil;
        if(open){
            pendingUntil=frame+2;
            if(sampler.Wants(phase,eye,frame))sampler.Accepted(phase,eye,frame);
        }
        armed=sampler.Wants((frame+1)/256,1-eye,frame+1);
    }
    for(const auto& count:sampler.accepted)Check(count[0]==6&&count[1]==6,"timer cadence starved an eye or exceeded trace quota");
    Check(!sampler.Wants(4,0,1024)&&!sampler.Wants(0,2,0),"trace sampler exceeded valid phase/eye");
    sampler={};Check(sampler.Wants(0,1,0),"restart retained old sample quota");
    // V56 shares ABBA phases, never frames, between fine timing and the more
    // expensive state census. Query latency and initial eye must not starve it.
    for(uint32_t latency:{1u,2u,5u,12u})for(uint32_t offset:{0u,1u}){
        afw_engine::TraceSampler timing,census;bool nextArmed=false;uint32_t readyAt=0;
        for(uint32_t frame=0;frame<1024;++frame){
            const auto phase=frame/256,eye=(frame+offset)&1;
            const bool open=nextArmed&&frame>=readyAt;
            const bool timed=open&&timing.Wants(phase,eye,frame);
            if(open)readyAt=frame+latency;
            if(timed)timing.Accepted(phase,eye,frame);
            if(!timed&&census.Wants(phase,eye,frame))census.Accepted(phase,eye,frame);
            nextArmed=timing.Wants((frame+1)/256,1-eye,frame+1);
        }
        for(uint32_t phase=0;phase<4;++phase)for(uint32_t eye=0;eye<2;++eye)
            Check(timing.accepted[phase][eye]==6&&census.accepted[phase][eye]==6,"disjoint timing/census quota starved an eye");
    }
    afw_engine::BatchSchedule batch;
    Check(!batch.Interrupt(),"idle batch interrupted");
    batch.Observe(1,2,3);batch.Advance();
    Check(batch.Observe(1,3,3)&&batch.frames==0&&batch.attempt==1,"batch did not restart on compilation");
    std::array<uint32_t,8> visits{};
    for(uint32_t block=0;block<10;++block){
        Check(batch.Phase()==block&&batch.Mask()==afw_engine::BatchSchedule::Masks[9-block],"batch symmetry");
        ++visits[batch.Mask()];
        for(uint32_t i=0;i<256;++i)batch.Advance();
    }
    Check(batch.Complete()&&batch.Mask()==0&&!batch.Interrupt(),"batch native release");
    for(auto mask:{0,1,2,4,7})Check(visits[mask]==2,"batch arm missing");
    afw_engine::RestoreNativeStereoGpu(0,dirtyFlags,FakeNativeFlush,false);
    afw_engine::RestoreNativeStereoGpu(1,dirtyFlags,FakeNativeFlush,false);
    Check(nativeFlushCalls==1&&dirtyFlags==0,"native stereo restoration cache contract");
    Ptr<ID3D11Device> device;Ptr<ID3D11DeviceContext> context;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
    for(uint32_t phase=0;phase<4;++phase){
        afw_engine::FrameScope frame;auto sink=[](uint32_t,bool){};
        frame.Begin(0,0,phase,0,sink,true);frame.WorldBegin(sink);
        Check(frame.BindWorld(100+phase,phase&1,phase,0,true,sink),"matched depth trial rejected fixed world policy");
        frame.WorldEnd(sink);frame.End(sink);Check(frame.valid,"matched depth scope invalid");
        frame.Begin(0,0,phase,0,sink,true);frame.WorldBegin(sink);
        Check(!frame.BindWorld(100+phase,phase&1,phase,0,false,sink),"matched depth trial accepted native world");
    }
    const char* vertex=R"(
#include "Common/VR.hlsli"
struct O{float4 p:SV_Position;float clip:SV_ClipDistance;uint eye:EYEIDX0;};
O main(uint v:SV_VertexID,uint instance:SV_InstanceID){
 float2 p[3]={float2(-.65,-.65),float2(0,.65),float2(.65,-.65)};
 uint eye=Stereo::GetEyeIndexVS(instance);
 float4 clip=float4(p[v]+float2(eye==0?-.12:.12,0),.5,1);
 Stereo::VR_OUTPUT vr=Stereo::GetVRVSOutput(clip,eye);
 O o;o.p=vr.VRPosition;o.clip=vr.ClipDistance;o.eye=eye;return o;
})";
    const char* pixel=R"(
#include "Common/VR.hlsli"
float4 main(float4 p:SV_Position,float clipDistance:SV_ClipDistance,uint varyingEye:EYEIDX0):SV_Target {
#if AFW_GEOMETRY_FAMILY == 1 || AFW_GEOMETRY_FAMILY == 4
 if(AFWEngineEyeActive()&&varyingEye!=AFWEngineEyeControl.z)discard;
 uint eye=AFWEngineEyeActive()?AFWEngineEyeControl.z:varyingEye;
#else
 uint eye=Stereo::GetEyeIndexPS(p,float4(1.0/32,1.0/16,0,0));
#endif
 return float4(.2+.5*eye,.4,.6,1);
})";
    auto vb=Compile(vertex,"vs_5_0",includes,true),pb=Compile(pixel,"ps_5_0",includes,false);
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(device->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));
    HR(device->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
    Check(!afw_engine::Supports(vs.Get()),"untagged shader accepted");
    afw_engine::TagShader(vs.Get(),vb->GetBufferPointer(),vb->GetBufferSize());
    afw_engine::TagShader(ps.Get(),pb->GetBufferPointer(),pb->GetBufferSize());
    const uint32_t depthFamily=geometryFamily?uint32_t(std::atoi(geometryFamily)):0;
    if(depthFamily==8||depthFamily==16){
        Check(!afw_engine::Supports(vs.Get())&&!afw_engine::Supports(ps.Get()),"depth shader authorized for world");
        Check(afw_engine::TagDepthEye(vs.Get(),vb->GetBufferPointer(),vb->GetBufferSize())&&
            afw_engine::TagDepthEye(ps.Get(),pb->GetBufferPointer(),pb->GetBufferSize()),"depth contract reflection rejected");
        context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
        Ptr<ID3D11VertexShader> actualVS;Ptr<ID3D11PixelShader> actualPS;uint32_t family=0;
        Check(afw_engine::DepthEyePair(context.Get(),actualVS,actualPS,family)&&family==depthFamily,"depth pair rejected");
        context->PSSetShader(nullptr,nullptr,0);
        Check(afw_engine::DepthEyePair(context.Get(),actualVS,actualPS,family)==(depthFamily==8),"null PS contract wrong");
    }else Check(afw_engine::Supports(vs.Get())&&afw_engine::Supports(ps.Get()),"contract reflection rejected");
    afw_engine::TagDepthShader(vs.Get(),vb->GetBufferPointer(),vb->GetBufferSize());
    afw_engine::TagDepthShader(ps.Get(),pb->GetBufferPointer(),pb->GetBufferSize());
    const auto vsId=afw_engine::ReadDepthShader(vs.Get()),psId=afw_engine::ReadDepthShader(ps.Get());
    Check(vsId.hash&&psId.hash&&vsId.hash!=psId.hash&&vsId.bytes==vb->GetBufferSize(),"depth shader identities lost");
    {
        D3D11_TEXTURE2D_DESC d{};d.Width=32;d.Height=16;d.MipLevels=1;d.ArraySize=1;d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_D32_FLOAT;d.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        Ptr<ID3D11Texture2D> depth;Ptr<ID3D11DepthStencilView> view;
        HR(device->CreateTexture2D(&d,nullptr,&depth));HR(device->CreateDepthStencilView(depth.Get(),nullptr,&view));
        context->OMSetRenderTargets(0,nullptr,view.Get());context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
        afw_engine::EarlyDepthAudit audit;
        audit.Record(context.Get(),0x20001,3,true,true,2);audit.Record(context.Get(),0x20001,3,true,true,2);
        Check(audit.draws==2&&audit.count==1&&audit.rows[0].instanced==2,"depth audit did not aggregate identical actual draw state");
        const auto& key=audit.rows[0].key;
        Check(key.main&&key.utility&&key.colors==0&&key.width==32&&key.height==16&&key.array==1&&key.samples==1&&key.format==DXGI_FORMAT_D32_FLOAT&&key.depth&&key.write&&key.vs==vsId.hash&&key.ps==psId.hash,"depth target/state metadata");
        context->PSSetShader(nullptr,nullptr,0);audit.Record(context.Get(),0,0,false,false,0);
        Check(audit.count==2&&audit.rows[1].key.psBound==0&&audit.rows[1].key.ps==0&&!audit.rows[1].key.main,"null pixel shader confused with untagged shader or foreign target");
        for(uint32_t i=0;i<100;++i)audit.Record(context.Get(),i,0,true,false,1);
        Check(audit.count==96&&audit.overflow==6,"bounded depth audit silently lost overflow");
        Ptr<ID3D11DepthStencilView> unchanged;context->OMGetRenderTargets(0,nullptr,&unchanged);
        Check(unchanged.Get()==view.Get(),"read-only audit changed depth binding");
        context->OMSetRenderTargets(0,nullptr,nullptr);context->PSSetShader(ps.Get(),nullptr,0);
    }
    const uint32_t family=geometryFamily?uint32_t(std::stoi(geometryFamily)):0;
    if(family==8||family==16)Check(afw_engine::DepthEyeFamily(vs.Get())==family&&afw_engine::DepthEyeFamily(ps.Get())==family,"depth family identity");
    else Check(afw_engine::ShaderFamily(vs.Get())==family&&afw_engine::ShaderFamily(ps.Get())==family,"family identity");
    auto ordinary=Compile("float4 main(float4 p:SV_Position):SV_Target{return 1;}","ps_5_0",includes,false);
    Ptr<ID3D11PixelShader> unsupported;HR(device->CreatePixelShader(ordinary->GetBufferPointer(),ordinary->GetBufferSize(),nullptr,&unsupported));
    afw_engine::TagShader(unsupported.Get(),ordinary->GetBufferPointer(),ordinary->GetBufferSize());
    Check(!afw_engine::Supports(unsupported.Get()),"ordinary shader accepted");
    Check(!afw_engine::TagDepthEye(unsupported.Get(),ordinary->GetBufferPointer(),ordinary->GetBufferSize()),"ordinary shader accepted for depth");
    {
        D3D11_TEXTURE2D_DESC d{};d.Width=32;d.Height=16;d.MipLevels=d.ArraySize=1;d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;d.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        Ptr<ID3D11Texture2D> t;Ptr<ID3D11DepthStencilView> view;
        HR(device->CreateTexture2D(&d,nullptr,&t));HR(device->CreateDepthStencilView(t.Get(),nullptr,&view));
        context->OMSetRenderTargets(0,nullptr,view.Get());
        Check(!afw_engine::DepthEyeTarget(context.Get()),"default LESS state accepted");
        D3D11_DEPTH_STENCIL_DESC sd{};sd.DepthEnable=TRUE;sd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;sd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        Ptr<ID3D11DepthStencilState> good;HR(device->CreateDepthStencilState(&sd,&good));context->OMSetDepthStencilState(good.Get(),0);
        Check(afw_engine::DepthEyeTarget(context.Get()),"qualified depth target rejected");
        sd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;Ptr<ID3D11DepthStencilState> noWrite;
        HR(device->CreateDepthStencilState(&sd,&noWrite));context->OMSetDepthStencilState(noWrite.Get(),0);
        Check(!afw_engine::DepthEyeTarget(context.Get()),"read-only depth pass qualified");
        context->OMSetDepthStencilState(good.Get(),0);context->OMSetRenderTargets(0,nullptr,nullptr);
        Check(!afw_engine::DepthEyeTarget(context.Get()),"missing depth target qualified");
        context->OMSetDepthStencilState(nullptr,0);
    }
    for(const char* name:{"static","skinned","landscape"})for(bool isVS:{true,false}){
        const auto path=std::filesystem::path(argv[3])/(std::string(name)+(isVS?"-vs.bin":"-ps.bin"));
        Ptr<ID3DBlob> code;HR(D3DReadFileToBlob(path.c_str(),&code));
        Ptr<ID3D11DeviceChild> actual;
        if(isVS){Ptr<ID3D11VertexShader> shader;HR(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));actual=shader;}
        else {Ptr<ID3D11PixelShader> shader;HR(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));actual=shader;}
        afw_engine::TagShader(actual.Get(),code->GetBufferPointer(),code->GetBufferSize());
        Check(afw_engine::Supports(actual.Get()),"installed lighting variant lacks contract");
    }
    D3D11_TEXTURE2D_DESC td{};td.Width=32;td.Height=16;td.MipLevels=td.ArraySize=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    Ptr<ID3D11Texture2D> rt,read;HR(device->CreateTexture2D(&td,nullptr,&rt));
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(device->CreateTexture2D(&td,nullptr,&read));
    Ptr<ID3D11RenderTargetView> rtv;HR(device->CreateRenderTargetView(rt.Get(),nullptr,&rtv));
    ID3D11RenderTargetView* target=rtv.Get();context->OMSetRenderTargets(1,&target,nullptr);
    D3D11_VIEWPORT viewport{0,0,32,16,0,1};context->RSSetViewports(1,&viewport);
    D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;raster.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> rs;HR(device->CreateRasterizerState(&raster,&rs));context->RSSetState(rs.Get());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
    auto buffer=[&](const void* data,UINT size,UINT bind){Ptr<ID3D11Buffer> b;D3D11_BUFFER_DESC d{};d.ByteWidth=size;d.BindFlags=bind;D3D11_SUBRESOURCE_DATA init{data,0,0};HR(device->CreateBuffer(&d,&init,&b));return b;};
    const uint32_t indices[]={0,1,2};auto ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);context->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);
    std::array<float,12> vr{0,1,-.5f,.5f,0,0,0,1,0,0,0,1};auto vrb=buffer(vr.data(),sizeof(vr),D3D11_BIND_CONSTANT_BUFFER);
    restoreContext=context.Get();restoreBuffer=vrb.Get();restoreConstants=&vr;
    std::array<float,87*4> frame{};frame[86*4]=1;auto fb=buffer(frame.data(),sizeof(frame),D3D11_BIND_CONSTANT_BUFFER);
    ID3D11Buffer* vraw=vrb.Get();ID3D11Buffer* fraw=fb.Get();context->VSSetConstantBuffers(13,1,&vraw);context->PSSetConstantBuffers(13,1,&vraw);context->PSSetConstantBuffers(12,1,&fraw);
    afw_engine::Constants inactive;inactive.enabled=0;auto old=buffer(&inactive,sizeof(inactive),D3D11_BIND_CONSTANT_BUFFER);ID3D11Buffer* oraw=old.Get();
    context->VSSetConstantBuffers(7,1,&oraw);context->PSSetConstantBuffers(7,1,&oraw);
    auto snapshot=[&](){context->CopyResource(read.Get(),rt.Get());D3D11_MAPPED_SUBRESOURCE map{};HR(context->Map(read.Get(),0,D3D11_MAP_READ,0,&map));std::vector<uint32_t> result(32*16);for(UINT y=0;y<16;++y)std::memcpy(result.data()+32*y,static_cast<const char*>(map.pData)+y*map.RowPitch,32*4);context->Unmap(read.Get(),0);return result;};
    const float clear[4]{};
    context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,2,0,0,0);auto reference=snapshot();
    uint32_t checked=0;
    for(uint32_t eye=0;eye<2;++eye){
        afw_engine::Constants c;c.eye=eye;auto cb=buffer(&c,sizeof(c),D3D11_BIND_CONSTANT_BUFFER);bool stereo=true;
        context->ClearRenderTargetView(rtv.Get(),clear);
        {
            afw_engine::EyeScope scope(context.Get(),&stereo,cb.Get(),RestoreGpu);Check(!stereo,"engine stayed stereo");
            vr[1]=0;context->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);context->DrawIndexed(3,0,0);
        }
        Check(stereo,"stereo flag not restored");
        Ptr<ID3D11Buffer> restoredVS,restoredPS;context->VSGetConstantBuffers(7,1,&restoredVS);context->PSGetConstantBuffers(7,1,&restoredPS);
        Check(restoredVS.Get()==old.Get()&&restoredPS.Get()==old.Get(),"b7 not restored");
        auto actual=snapshot();uint32_t filled=0;
        for(uint32_t i=0;i<actual.size();++i){const bool selected=(i%32>=16)==bool(eye);
            if(actual[i]!=(selected?reference[i]:0))std::cerr<<"eye="<<eye<<" pixel="<<i<<" actual="<<actual[i]<<" reference="<<reference[i]<<" selected="<<selected<<"\n";
            Check(actual[i]==(selected?reference[i]:0),"mono image differs from physical stereo eye");if(selected&&actual[i])++filled;++checked;}
        Check(filled>20,"empty comparison image");
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,2,0,0,0);
        Check(snapshot()==reference,"subsequent stereo/UI draw changed");
    }
    Check(restoreCalls==2,"GPU stereo restore missing");
    // The new scene lease spans multiple engine state updates. Use the same
    // two physical camera fixture and actual GPU output, including a retained
    // stereo pass, a compute interruption, and the next scene's opposite eye.
    for(uint32_t eye=0;eye<2;++eye){
        afw_engine::Constants value;value.eye=eye;
        auto selected=buffer(&value,sizeof(value),D3D11_BIND_CONSTANT_BUFFER);
        afw_engine::SceneEye scene;bool stereo=true;uint8_t cached=1;uint32_t dirty=0;
        auto nativeFlush=[&](){vr[1]=stereo?1.0f:0.0f;cached=stereo?1:0;dirty=0;context->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);};
        auto verifyEye=[&](){const auto actual=snapshot();for(size_t i=0;i<actual.size();++i){
            Check(actual[i]==(((i%32>=16)==bool(eye))?reference[i]:0),"scene lease changed camera or packed placement");++checked;}};
        Check(scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),false),"baseline scene refused");
        Check(!scene.AfterFlush(true)&&scene.Qualified()&&!scene.Mono()&&stereo,"baseline scene changed native state");
        Check(!afw_engine::LegacyHelperMono(true,scene.Active(),true),"native scene helper mislabeled as mono");
        Check(!scene.End(),"baseline unnecessarily flushed native state");
        Check(scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),true),"scene refused");
        Check(!scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),true),"nested scene replaced owner");
        Check(scene.AfterFlush(true)&&!stereo&&(dirty&0x400),"scene did not select native mono input layout");nativeFlush();
        Check(scene.FinalizeFlush()&&scene.BindingsCurrent()&&afw_engine::SceneOwnsHelper(true,scene.Active()),"scene ownership/final state incorrect");
        Check(scene.Mono()&&!afw_engine::LegacyHelperMono(true,scene.Active(),true),"scene mono lease misattributed to helper");
        for(int draw=0;draw<3;++draw){
            Check(!scene.AfterFlush(true)&&scene.Mono(),"unchanged scene caused a per-draw state transition");
            context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexed(3,0,0);scene.Record(true);scene.Record(true);verifyEye();
        }
        Check(scene.counts.transitions==1&&scene.counts.confirmed==3,"scene receipts or persistent lease incorrect");
        Check(scene.AfterFlush(false)&&stereo&&!scene.Mono()&&!scene.Qualified(),"unsupported pair did not restore native");nativeFlush();
        Check(!afw_engine::LegacyHelperMono(true,scene.Active(),true),"retained scene helper mislabeled as mono");
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,2,0,0,0);
        Check(snapshot()==reference,"retained native pass changed");
        Check(scene.AfterFlush(true),"scene could not resume");nativeFlush();
        scene.BeforeCompute();Check(stereo&&!scene.Mono()&&!scene.Qualified()&&(dirty&0x400),"compute inherited mono graphics state");nativeFlush();
        Check(scene.AfterFlush(true),"scene failed after compute");nativeFlush();
        // Exercise the native object's mono instance count as well as DrawIndexed.
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,1,0,0,0);scene.Record(false);verifyEye();
        Check(scene.End()&&stereo&&!scene.Active(),"scene exit failed to restore");nativeFlush();
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,2,0,0,0);
        Check(snapshot()==reference,"stereo/UI after scene changed");
        Check(scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),true),"second scene refused");
        scene.AfterFlush(true);nativeFlush();
        auto replacement=buffer(&inactive,sizeof(inactive),D3D11_BIND_CONSTANT_BUFFER);auto raw=replacement.Get();
        context->VSSetConstantBuffers(7,1,&raw);context->PSSetConstantBuffers(7,1,&raw);
        Check(!scene.BindingsCurrent(),"fixture failed to replace selected-eye constants");
        scene.Record(true,true);
        Check(scene.counts.stateFailures==1,"draw receipt accepted missing selected-eye constants");
        Check(scene.FinalizeFlush()&&scene.counts.bindingRepairs==1&&scene.BindingsCurrent(),"native refresh lost the selected-eye constants");
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexed(3,0,0);verifyEye();
        scene.End();nativeFlush();Ptr<ID3D11Buffer> saved;context->VSGetConstantBuffers(7,1,&saved);
        Check(saved==replacement,"scene overwrote a newer external b7 binding");
        context->VSSetConstantBuffers(7,1,&oraw);context->PSSetConstantBuffers(7,1,&oraw);
        // A supported main-world draw AFTER the accumulator must retain the
        // old native mono helper path even though scene policy is selected.
        Check(!afw_engine::SceneOwnsHelper(true,scene.Active()),"inactive scene swallowed outside helper");
        Check(afw_engine::LegacyHelperMono(true,scene.Active(),true)&&!afw_engine::LegacyHelperMono(true,scene.Active(),false),"outside helper mono receipt lost");
        context->ClearRenderTargetView(rtv.Get(),clear);
        if(!afw_engine::SceneOwnsHelper(true,scene.Active())){
            afw_engine::EyeScope outside(context.Get(),&stereo,selected.Get(),RestoreGpu);
            nativeFlush();context->DrawIndexed(3,0,0);
        }
        verifyEye();nativeFlush();
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,2,0,0,0);
        Check(snapshot()==reference,"outside helper failed to restore stereo");
        Check(scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),true),"failure fixture scene refused");
        scene.AfterFlush(true); // Deliberately omit the required native refresh.
        Check(!scene.FinalizeFlush()&&scene.counts.stateFailures==2,"stale native stereo cache accepted");
        scene.End();nativeFlush();
        // Reproduce the native save/restore pattern found inside both scene
        // accumulators: it can restore our old false after we released mono.
        Check(scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),true),"native region repro begin");
        scene.AfterFlush(true);nativeFlush();
        const bool staleSaved=stereo;stereo=false;
        scene.AfterFlush(false);nativeFlush(); // inner unsupported/native work
        stereo=staleSaved;
        Check(!stereo&&!scene.Mono()&&!scene.AfterFlush(true)&&!scene.Qualified(),"fixture did not reproduce stale native mono restoration");
        scene.End();stereo=true;nativeFlush();
        Check(scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),true),"native region corrected begin");
        scene.AfterFlush(true);nativeFlush();bool paused=false;
        {
            afw_engine::NativeSceneRegion native(scene,paused,[&](bool compute){Check(!compute&&paused,"restoration was not paused");nativeFlush();});
            Check(native.released&&paused&&stereo&&!scene.Mono()&&!scene.Qualified(),"native scope saved temporary AFW state");
            const bool saved=stereo;stereo=false;nativeFlush();
            {
                afw_engine::NativeSceneRegion nested(scene,paused,[&](bool){Check(false,"nested inactive lease flushed");});
                Check(paused&&!nested.released&&!stereo,"nested native mono was overridden");
            }
            Check(paused&&!stereo,"nested pause revoked outer native ownership");
            // Native flushes in this scope bypass scene qualification.
            Check(!scene.Mono()&&!scene.Qualified(),"native scope inherited a draw receipt");
            stereo=saved;nativeFlush();
        }
        Check(!paused&&stereo&&scene.AfterFlush(true),"world mono did not resume after native scope");nativeFlush();
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexed(3,0,0);verifyEye();
        scene.End();nativeFlush();
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,2,0,0,0);
        Check(snapshot()==reference,"native boundary changed later stereo output");
        stereo=false;Check(!scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),true),"native mono offscreen scope promoted to stereo scene");
    }
    // Three real object instances: native stereo advances instance data every
    // two instances; native mono must advance every one. A count-only change
    // would duplicate the first object and omit another, which this detects.
    const char* objectVertex=R"(
#include "Common/VR.hlsli"
struct I{float2 offset:TEXCOORD0;uint v:SV_VertexID;uint instance:SV_InstanceID;};
struct O{float4 p:SV_Position;float clip:SV_ClipDistance;uint eye:EYEIDX0;};
O main(I i){float2 p[3]={float2(-.18,-.5),float2(0,.5),float2(.18,-.5)};
 uint e=Stereo::GetEyeIndexVS(i.instance);float4 pos=float4(p[i.v]+i.offset+float2(e==0?-.05:.05,0),.5,1);
 Stereo::VR_OUTPUT v=Stereo::GetVRVSOutput(pos,e);O o;o.p=v.VRPosition;o.clip=v.ClipDistance;o.eye=e;return o;})";
    auto objectCode=Compile(objectVertex,"vs_5_0",includes,true);Ptr<ID3D11VertexShader> objectVS;
    HR(device->CreateVertexShader(objectCode->GetBufferPointer(),objectCode->GetBufferSize(),nullptr,&objectVS));
    std::array<Ptr<ID3D11InputLayout>,2> layouts;
    for(UINT rate=1;rate<=2;++rate){D3D11_INPUT_ELEMENT_DESC e{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_INSTANCE_DATA,rate};
        HR(device->CreateInputLayout(&e,1,objectCode->GetBufferPointer(),objectCode->GetBufferSize(),&layouts[rate-1]));}
    const float offsets[]={-.55f,0,0,0,.55f,0};auto instances=buffer(offsets,sizeof(offsets),D3D11_BIND_VERTEX_BUFFER);
    auto instanceRaw=instances.Get();UINT stride=8,offset=0;context->IASetVertexBuffers(0,1,&instanceRaw,&stride,&offset);
    context->VSSetShader(objectVS.Get(),nullptr,0);context->IASetInputLayout(layouts[1].Get());
    context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,6,0,0,0);const auto objects=snapshot();
    Check(std::count_if(objects.begin(),objects.end(),[](auto p){return p!=0;})>30,"object fixture empty");
    for(uint32_t eye=0;eye<2;++eye){
        afw_engine::Constants value;value.eye=eye;auto selected=buffer(&value,sizeof(value),D3D11_BIND_CONSTANT_BUFFER);
        afw_engine::SceneEye scene;bool stereo=true;uint8_t cached=1;uint32_t dirty=0;
        Check(scene.Begin(context.Get(),&stereo,&cached,&dirty,selected.Get(),true)&&scene.AfterFlush(true),"object scene failed");
        Check(dirty&0x400,"mono object layout was not dirtied");context->IASetInputLayout(layouts[0].Get());
        vr[1]=0;context->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,3,0,0,0);const auto actual=snapshot();
        for(size_t i=0;i<actual.size();++i){Check(actual[i]==(((i%32>=16)==bool(eye))?objects[i]:0),"mono object data duplicated or omitted");++checked;}
        Check(scene.End()&&(dirty&0x400),"stereo object layout not restored");context->IASetInputLayout(layouts[1].Get());RestoreGpu(false);
        context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,6,0,0,0);Check(snapshot()==objects,"stereo objects after scene changed");
    }
    context->VSSetShader(vs.Get(),nullptr,0);context->IASetInputLayout(nullptr);
    afw_engine::WorldTimer profiler;
    profiler.Begin(context.Get(),true,1,0,0,false);context->DrawIndexedInstanced(3,2,0,0,0);profiler.End(1,0);
    snapshot(); // Offline test readback completes preceding work; runtime never waits.
    for(int retry=0;retry<1000&&!profilerSamples;++retry){profiler.Begin(context.Get(),false,2,1,0,false);SwitchToThread();}
    Check(profilerSamples==1,"asynchronous statistics result missing or duplicated");
    profiler.Begin(context.Get(),true,3,0,0,false);context->DrawIndexedInstanced(3,2,0,0,0);profiler.End(1,0);
    profiler.Discard();snapshot();profiler.Begin(context.Get(),false,4,1,0,false);
    Check(profilerSamples==1,"discarded attempt delivered stale pipeline sample");
    const char* computeSource="RWTexture2D<uint> Output:register(u0); [numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){Output[p.xy]=42+p.x;}";
    Ptr<ID3DBlob> computeCode;HR(D3DCompile(computeSource,std::strlen(computeSource),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&computeCode,nullptr));
    Ptr<ID3D11ComputeShader> computeA,computeB,computeUnknown;
    for(auto shader:{computeA.GetAddressOf(),computeB.GetAddressOf(),computeUnknown.GetAddressOf()})HR(device->CreateComputeShader(computeCode->GetBufferPointer(),computeCode->GetBufferSize(),nullptr,shader));
    afw_compute_catalog::Catalog catalog;
    Check(catalog.Capture(computeA.Get(),computeCode->GetBufferPointer(),computeCode->GetBufferSize(),"fixture"),"compute capture A failed");
    Check(catalog.Capture(computeB.Get(),computeCode->GetBufferPointer(),computeCode->GetBufferSize(),"fixture"),"compute capture B failed");
    Check(catalog.Capture(computeA.Get(),computeCode->GetBufferPointer(),computeCode->GetBufferSize(),"fixture")&&catalog.Count()==2,"same shader captured twice");
    Check(!catalog.Capture(computeUnknown.Get(),computeSource,afw_compute_catalog::Catalog::MaxShaderBytes+1,"fixture"),"unbounded bytecode accepted");
    Check(afw_compute_catalog::Catalog::Read(computeUnknown.Get())==0,"untagged shader was identified");
    const char computeName[]="Shader::Fixture Compute.hlsl::main";
    HR(computeA->SetPrivateData(afw_compute_catalog::DebugName,sizeof(computeName)-1,computeName));
    std::vector<afw_compute_catalog::Info> catalogRows;
    catalog.Prepare([&](const auto& info){catalogRows.push_back(info);});
    catalog.Prepare([&](const auto& info){catalogRows.push_back(info);});
    Check(catalogRows.size()==2&&catalogRows[0].id==1&&catalogRows[1].id==2&&catalogRows[0].fingerprint==catalogRows[1].fingerprint,"catalog reused identity or re-emitted metadata");
    Check(catalogRows[0].x==8&&catalogRows[0].y==8&&catalogRows[0].z==1&&catalogRows[0].bindings.find("Output:")!=std::string::npos,"deferred compute reflection incomplete");
    Check(catalogRows[0].objectName=="Shader::Fixture_Compute.hlsl::main"&&catalogRows[1].objectName=="unnamed","late shader debug names were not captured safely");
    Check(afw_compute_catalog::Catalog::Token("bad name\nnext")=="bad_name_next","metadata token escaped its log field");
    D3D11_TEXTURE2D_DESC computeDesc{};computeDesc.Width=computeDesc.Height=8;computeDesc.MipLevels=computeDesc.ArraySize=computeDesc.SampleDesc.Count=1;
    computeDesc.Format=DXGI_FORMAT_R32_UINT;computeDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    Ptr<ID3D11Texture2D> computeTarget;HR(device->CreateTexture2D(&computeDesc,nullptr,&computeTarget));
    Ptr<ID3D11UnorderedAccessView> computeUav;HR(device->CreateUnorderedAccessView(computeTarget.Get(),nullptr,&computeUav));
    auto dispatchCompute=[&](ID3D11ComputeShader* shader,uint32_t id){
        context->CSSetShader(shader,nullptr,0);auto uav=computeUav.Get();context->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        Check(afw_compute_catalog::Catalog::Bound(context.Get())==id,"wrong bound shader identity");
        context->Dispatch(1,1,1);uav=nullptr;context->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
    };
    afw_scene_depth::TrialGpuTimer stageTimer;
    using TraceStart=afw_isolation::TraceStart;
    Check(stageTimer.BeginTraceStatus(1,1,0,0,true)==TraceStart::NoContext,"uninitialized timer start reason lost");
    Check(stageTimer.Init(device.Get()),"stage timer initialization failed");
    Check(stageTimer.BeginTraceStatus(1,1,0,0,true)==TraceStart::TimerClosed,"closed timer accepted early trace");
    stageTimer.BeginFrame(1234,true);
    context->ClearRenderTargetView(rtv.Get(),clear);context->DrawIndexedInstanced(3,2,0,0,0);
    stageTimer.MarkRenderComplete();stageTimer.MarkRenderComplete(); // marker is idempotent
    Check(stageTimer.BeginTraceStatus(1,1,0,0,true)==TraceStart::RenderComplete,"post-render trace accepted");
    context->ClearRenderTargetView(rtv.Get(),clear);stageTimer.EndFrame();snapshot();
    afw_scene_depth::TrialGpuTimer::Sample timed;
    for(int retry=0;retry<1000&&stageTimer.Pending();++retry){timed=stageTimer.BeginFrame(5678,false);SwitchToThread();}
    Check(!stageTimer.Pending()&&!stageTimer.Failed(),"stage timing query did not complete");
    Check(timed.beginTick==1234&&timed.ms>0&&timed.renderMs>=0&&timed.renderMs<=timed.ms,"invalid GPU stage attribution");
    auto collectTrace=[&](uint32_t seq,int kind){
        stageTimer.BeginFrame(seq,true);
        const bool began=stageTimer.BeginTrace(seq,seq&1,1,2);
        if(kind==0){
            Check(!began,"allocation frame was incorrectly measured");
            Check(stageTimer.BeginTraceStatus(seq,seq&1,1,2,true)==TraceStart::PoolAllocated,"depth retry measured query-allocation frame");
        }
        else {
            Check(began,"ready diagnostic trace did not begin");
            Check(stageTimer.BeginTraceStatus(seq,seq&1,1,2)==TraceStart::AlreadyStarted,"trace metadata overwritten within frame");
            stageTimer.TraceScope(afw_isolation::OtherWorld,true);
            stageTimer.TraceScope(afw_isolation::QualifiedLighting,true);
            context->DrawIndexedInstanced(3,2,0,0,0);
            stageTimer.TraceScope(afw_isolation::QualifiedLighting,false);
            if(kind==1){
                stageTimer.TraceScope(afw_isolation::Compute,true);
                context->ClearRenderTargetView(rtv.Get(),clear);
                stageTimer.TraceScope(afw_isolation::Compute,false);
                stageTimer.TraceScope(afw_isolation::OtherWorld,false);
            }else if(kind==2)stageTimer.TraceScope(afw_isolation::UtilityGeometry,false); // wrong closing scope
            else if(kind==3){
                for(uint32_t i=0;i<afw_isolation::GpuTrace::Capacity;++i){
                    stageTimer.TraceScope(afw_isolation::Compute,true);stageTimer.TraceScope(afw_isolation::Compute,false);
                }
                stageTimer.TraceScope(afw_isolation::OtherWorld,false);
            }else if(kind==5){
                for(uint32_t id:{1u,2u,0u}){
                    stageTimer.TraceCompute(id,true);dispatchCompute(id==1?computeA.Get():id==2?computeB.Get():computeUnknown.Get(),id);
                    stageTimer.TraceCompute(id,false);
                }
                stageTimer.TraceScope(afw_isolation::OtherWorld,false);
            }else if(kind==6){stageTimer.TraceCompute(1,true);stageTimer.TraceCompute(2,false);}
            else if(kind==7)stageTimer.TraceCompute(afw_isolation::ComputeShaderCapacity,true);
            else if(kind==8){
                stageTimer.TraceCompute(1,true);dispatchCompute(computeA.Get(),1);
                stageTimer.TraceCompute(2,true);dispatchCompute(computeB.Get(),2);
                stageTimer.TraceCompute(2,false);stageTimer.TraceCompute(1,false);
                stageTimer.TraceScope(afw_isolation::OtherWorld,false);
            } // kind 4 leaves a scope open at first Submit
        }
        stageTimer.MarkRenderComplete();
        stageTimer.TraceScope(afw_isolation::Compute,true); // ignored after render endpoint
        stageTimer.EndFrame();snapshot();
        afw_scene_depth::TrialGpuTimer::Sample result;
        for(int retry=0;retry<10000&&stageTimer.Pending();++retry){result=stageTimer.BeginFrame(seq+100,false);SwitchToThread();}
        Check(!stageTimer.Pending()&&!stageTimer.Failed(),"trace queries did not resolve asynchronously");
        return result;
    };
    Check(!collectTrace(2000,0).trace.present,"allocation frame published a trace");
    auto trace=collectTrace(2001,1);
    Check(trace.trace.present&&trace.trace.valid&&trace.trace.markers==6&&trace.trace.sequence==2001&&trace.trace.eye==1&&trace.trace.attempt==2,"nested trace invalid or mislabeled");
    Check(trace.trace.entries[afw_isolation::QualifiedLighting]==1&&trace.trace.entries[afw_isolation::Compute]==1&&trace.trace.entries[afw_isolation::OtherWorld]==1,"scope event counts missing");
    double sum=0;for(auto ms:trace.trace.ms){Check(ms>=0,"negative scope duration");sum+=ms;}
    Check(std::abs(sum-trace.trace.renderMs)<1e-8&&std::abs(sum-trace.renderMs)<1e-4,"exclusive stage times do not sum to rendering interval");
    Check(!collectTrace(2002,2).trace.valid,"mismatched scope accepted");
    Check(!collectTrace(2003,3).trace.valid,"truncated marker pool accepted");
    Check(!collectTrace(2004,4).trace.valid,"unclosed scope accepted");
    Check(collectTrace(2005,1).trace.valid,"invalid trace poisoned next frame");
    for(int kind:{5,8}){
        auto detail=collectTrace(2100+kind,kind).trace;
        Check(detail.valid&&detail.markers==(kind==5?10u:8u),"compute metadata added redundant timestamps or lost nested identity");
        double computeSum=0;uint32_t computeCalls=0;
        for(uint32_t id=0;id<afw_isolation::ComputeShaderCapacity;++id){computeSum+=detail.computeMs[id];computeCalls+=detail.computeEntries[id];}
        Check(std::abs(computeSum-detail.ms[afw_isolation::Compute])<1e-9&&computeCalls==detail.entries[afw_isolation::Compute],"per-shader times/counts fail aggregate partition");
        Check(detail.computeEntries[1]==1&&detail.computeEntries[2]==1&&detail.computeEntries[0]==(kind==5?1u:0u),"compute identities/counts missing");
    }
    Check(!collectTrace(2200,6).trace.valid&&!collectTrace(2201,7).trace.valid,"invalid compute identity accepted");
    Check(collectTrace(2202,5).trace.valid,"invalid compute scope poisoned next frame");
    // Earlier frame stages share the enclosing timer and partition its whole
    // render interval. Broken frame/eye joins and duplicate/missing worlds
    // must invalidate the trace, never silently publish partial timings.
    auto collectFrameTrace=[&](uint32_t seq,int fault){
        // Reproduce a player-entry rejection followed by an available enclosing
        // timer at depth. Only the new identity belongs to the accepted trace.
        Check(stageTimer.BeginTraceStatus(seq-1,1-(seq&1),1,3,true)==TraceStart::TimerClosed,"early closed trace was accepted");
        stageTimer.BeginFrame(seq,true);
        Check(stageTimer.BeginTraceStatus(seq,2,1,3,true)==TraceStart::BadMetadata,"invalid eye accepted");
        Check(stageTimer.BeginTrace(seq,seq&1,1,3,true),"coarse frame trace unavailable");
        afw_engine::FrameScope frame;
        auto marker=[&](uint32_t stage,bool enter){stageTimer.TraceScope(stage,enter);};
        frame.Begin(seq,seq&1,1,3,marker);
        marker(afw_isolation::DepthPrepass,true);
        context->ClearRenderTargetView(rtv.Get(),clear);
        context->DrawIndexedInstanced(3,2,0,0,0);
        marker(afw_isolation::DepthPrepass,false);
        if(fault!=2){
            frame.WorldBegin(marker);
            frame.Confirm(seq+(fault==1),seq&1,1,3,fault!=4,marker);
            context->DrawIndexedInstanced(3,2,0,0,0);
            frame.WorldEnd(marker);
            if(fault==3){frame.WorldBegin(marker);frame.WorldEnd(marker);}
            marker(afw_isolation::FirstPerson,true);
            context->DrawIndexedInstanced(3,2,0,0,0);
            marker(afw_isolation::FirstPerson,false);
        }
        frame.End(marker);
        Check(!frame.active&&frame.valid==(fault==0),"frame scope accepted bad lifecycle");
        stageTimer.MarkRenderComplete();stageTimer.EndFrame();snapshot();
        afw_scene_depth::TrialGpuTimer::Sample result;
        for(int retry=0;retry<10000&&stageTimer.Pending();++retry){result=stageTimer.BeginFrame(seq+100,false);SwitchToThread();}
        Check(!stageTimer.Pending()&&!stageTimer.Failed(),"coarse frame queries did not resolve");
        Check(result.trace.present&&result.trace.coarse&&result.trace.sequence==seq,"coarse trace identity lost");
        Check(result.trace.valid==(fault==0),"coarse GPU trace accepted invalid lifecycle");
        if(!fault){
            double total=0;for(auto ms:result.trace.ms){Check(ms>=0,"negative frame scope duration");total+=ms;}
            Check(std::abs(total-result.trace.renderMs)<1e-8,"frame scope durations overlap or leave a gap");
            for(auto stage:{afw_isolation::BeforeWorld,afw_isolation::DepthPrepass,afw_isolation::OtherWorld,afw_isolation::AfterWorld,afw_isolation::FirstPerson})
                Check(result.trace.entries[stage]==1,"earlier frame boundary not exercised");
            Check(result.trace.entries[afw_isolation::ShadowMasks]==0,"unentered stage fabricated");
        }
    };
    for(int fault=0;fault<5;++fault)collectFrameTrace(2300+fault,fault);
    collectFrameTrace(2305,0); // invalid samples cannot poison subsequent frames
    // V52 reproduces a closed compositor timer at native entry. Its automatic
    // begin/Submit callbacks must not nest or terminate the player-owned timer.
    afw_scene_depth::TrialGpuTimer compositorTimer;
    Check(compositorTimer.Init(device.Get()),"compositor ownership test init");
    afw_isolation::FrameTimingOwnership ownership;
    compositorTimer.BeginFrame(2400,true);
    Check(!ownership.Acquire(compositorTimer.Open())&&ownership.Automatic(true),"stole an active compositor timer");
    compositorTimer.MarkRenderComplete();compositorTimer.EndFrame();
    Check(ownership.Acquire(compositorTimer.Open())&&!ownership.Automatic(true),"closed timer ownership not transferred");
    for(int fault=0;fault<5;++fault){
        const uint32_t token=2401+fault,seq=token+100,eye=seq&1;
        stageTimer.BeginFrame(token,true);
        Check(stageTimer.BeginTraceStatus(token,0,1,4,true,true)==TraceStart::Started,"native trace did not start independently");
        afw_engine::FrameScope frame;
        auto marker=[&](uint32_t s,bool enter){stageTimer.TraceScope(s,enter);};
        frame.Begin(0,0,1,4,marker);
        marker(afw_isolation::DepthPrepass,true);context->DrawIndexedInstanced(3,2,0,0,0);marker(afw_isolation::DepthPrepass,false);
        compositorTimer.BeginFrame(token,ownership.Automatic(true));
        Check(!compositorTimer.Open()&&stageTimer.Open(),"automatic begin nested a disjoint query");
        compositorTimer.MarkRenderComplete();compositorTimer.EndFrame();
        Check(stageTimer.Open(),"compositor endpoint closed native timer");
        frame.WorldBegin(marker);
        if(fault!=1){
            bool bound=frame.BindWorld(seq,eye,1+(fault==2),4,fault!=3,marker);
            Check(bound==(fault!=2&&fault!=3),"bad world identity/policy accepted");
            if(bound){
                Check(stageTimer.BindTrace(seq,eye,1,4),"observed world identity was not bound");
                Check(!stageTimer.BindTrace(seq+1,1-eye,1,4),"native trace rebound to another frame");
            }
        }
        context->DrawIndexedInstanced(3,2,0,0,0);
        frame.WorldEnd(marker);frame.End(marker);
        if(fault==4)stageTimer.DiscardTrace(); // unwanted eye does not consume quota or publish an orphan
        stageTimer.MarkRenderComplete();stageTimer.EndFrame();snapshot();
        afw_scene_depth::TrialGpuTimer::Sample result;
        for(int retry=0;retry<10000&&stageTimer.Pending();++retry){result=stageTimer.BeginFrame(token+1000,false);SwitchToThread();}
        Check(!stageTimer.Pending()&&!stageTimer.Failed(),"native profile query did not resolve");
        Check(result.trace.present==(fault!=4),"discarded native trace published");
        if(fault!=4){Check(result.trace.valid==(fault==0),"unbound/invalid native trace accepted");Check(result.trace.token==token,"native token lost");}
        if(!fault)Check(result.trace.sequence==seq&&result.trace.eye==eye&&result.trace.entries[afw_isolation::DepthPrepass]==1,"native stages joined to pre-world stale identity");
    }
    ownership.Release();Check(ownership.Automatic(true)&&!stageTimer.Open(),"native owner release failed");
    compositorTimer.Reset();
    computeDesc.BindFlags=0;computeDesc.Usage=D3D11_USAGE_STAGING;computeDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> computeRead;HR(device->CreateTexture2D(&computeDesc,nullptr,&computeRead));context->CopyResource(computeRead.Get(),computeTarget.Get());
    D3D11_MAPPED_SUBRESOURCE computeMapped{};HR(context->Map(computeRead.Get(),0,D3D11_MAP_READ,0,&computeMapped));
    Check(static_cast<uint32_t*>(computeMapped.pData)[0]==42,"observed compute dispatch changed output");context->Unmap(computeRead.Get(),0);
    context->CSSetShader(nullptr,nullptr,0);
    stageTimer.Reset();Check(stageTimer.Init(device.Get()),"timer reset failed");
    Check(!collectTrace(2006,0).trace.present,"reset retained old trace allocation or metadata");
    Ptr<ID3D11InfoQueue> info;HR(device.As(&info));
    for(UINT64 i=0;i<info->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T size=0;HR(info->GetMessage(i,nullptr,&size));std::vector<char> bytes(size);auto* message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(info->GetMessage(i,message,&size));Check(message->Severity>D3D11_MESSAGE_SEVERITY_ERROR,message->pDescription);}
    std::cout<<"PASS: "<<checked<<" per-eye pixel comparisons, family="<<family<<", mirrored batch/restart/release, 6 lighting variants, shader contract, engine flag/b7/GPU restoration, subsequent stereo, asynchronous statistics, exclusive GPU traces/overflow/scope validation, deferred compute catalog reflection, actual dispatch output, known/unknown shader partitions and unchanged timestamp counts, "<<(hardware?"hardware":"WARP")<<" debug\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
