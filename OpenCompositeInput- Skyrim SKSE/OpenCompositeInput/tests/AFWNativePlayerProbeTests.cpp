#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <stdexcept>
#include <memory>
#include <algorithm>
#include <cstring>
namespace SKSE::log {
template<class... T> void info(const char*, T&&...) {}
template<class... T> void warn(const char*, T&&...) {}
}
#include "../src/AFWNativePlayerProbe.h"
namespace afw_probe {
struct NativePlayerProbeTestAccess {
    static void Arm(NativePlayerProbe& p,ID3D11DeviceContext* c,uintptr_t identity,
        std::unique_ptr<NativePlayerReplay> r,const std::filesystem::path& path,uint32_t eye=0) {
        p.checked_=p.armed_=p.selected_=true; p.context_=c; p.sequence_=7;
        p.eye_=eye; p.identity_=identity; p.replay_=std::move(r); p.directory_=path;
    }
    static void Poll(NativePlayerProbe& p,ID3D11DeviceContext* c) { p.Poll(c); }
    static unsigned Completed(NativePlayerProbe& p) { return p.completed_; }
    static void Query(NativePlayerProbe& p,afw_native_probe::QueryRasterV1 q) { p.query_=q; }
    static NativePlayerReplay& Replay(NativePlayerProbe& p) { return *p.replay_; }
};
}
using Microsoft::WRL::ComPtr;
void Check(bool v,const char* s) { if (!v) throw std::runtime_error(s); }
void HR(HRESULT hr) { Check(SUCCEEDED(hr),"D3D failure"); }
using OMFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,ID3D11RenderTargetView* const*,ID3D11DepthStencilView*);
OMFn originalOM;
ID3D11DepthStencilView* mainDS;
ID3D11RasterizerState* clippedRS;
D3D11_RECT clippedRect{0,0,16,16};
ID3D11RasterizerState* probeGameRS;
HRESULT __cdecl QueryRaster(ID3D11DeviceContext*,afw_native_probe::RasterV1* r) {
    r->worldEye=0; r->rasterizer=probeGameRS; r->rasterizer->AddRef(); return S_OK;
}
void STDMETHODCALLTYPE OM(ID3D11DeviceContext* c,UINT n,ID3D11RenderTargetView* const* r,ID3D11DepthStencilView* d) {
    originalOM(c,n,r,d);
    // Model OC's independent main-target re-entry, not a globally disabled skip.
    if (d==mainDS) { c->RSSetState(clippedRS); c->RSSetScissorRects(1,&clippedRect); }
}
std::vector<uint8_t> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t) {
    D3D11_TEXTURE2D_DESC desc{}; t->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> s; HR(d->CreateTexture2D(&desc,nullptr,&s)); c->CopyResource(s.Get(),t);
    D3D11_MAPPED_SUBRESOURCE m; HR(c->Map(s.Get(),0,D3D11_MAP_READ,0,&m));
    std::vector<uint8_t> b(desc.Width*desc.Height*4);
    for (UINT y=0;y<desc.Height;++y) memcpy(b.data()+y*desc.Width*4,static_cast<char*>(m.pData)+y*m.RowPitch,desc.Width*4);
    c->Unmap(s.Get(),0); return b;
}
int main(int argc,char** argv) try {
    struct Node { Node* parent{}; } first, third, npc, mesh{&third}, unrelated{&npc};
    afw_probe::NativeUtilityScope scope;
    scope.Enter(&mesh,&first,&third,123,456);
    Check(scope.active && scope.player && scope.geometry==reinterpret_cast<uintptr_t>(&mesh) &&
        scope.technique==123 && scope.flags==456,"live Utility player ancestry not recorded");
    scope.Enter(&unrelated,&first,&third,321,654);
    Check(scope.active && !scope.player,"Utility scope carried player ownership into NPC draw");
    mesh.parent=&npc; scope.Enter(&mesh,&first,&third,0,0);
    Check(!scope.player,"recycled geometry ancestry was cached");
    scope.Enter(static_cast<Node*>(nullptr),&first,&third,0,0);
    Check(!scope.player,"null Utility geometry accepted");
    bool hardware=argc>1 && std::string(argv[1])=="--hardware";
    bool debug=argc>2 && std::string(argv[2])=="--debug";
    ComPtr<ID3D11Device> d; ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    D3D11_TEXTURE2D_DESC td{}; td.Width=32; td.Height=16; td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM; td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> color,z; ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11DepthStencilView> dsv;
    HR(d->CreateTexture2D(&td,nullptr,&color)); HR(d->CreateRenderTargetView(color.Get(),nullptr,&rtv));
    td.Format=DXGI_FORMAT_R32_TYPELESS; td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    HR(d->CreateTexture2D(&td,nullptr,&z));
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{}; dv.Format=DXGI_FORMAT_D32_FLOAT; dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    HR(d->CreateDepthStencilView(z.Get(),&dv,&dsv));
    D3D11_RASTERIZER_DESC rd{}; rd.FillMode=D3D11_FILL_SOLID; rd.CullMode=D3D11_CULL_NONE; rd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> gameRS,clipRS; HR(d->CreateRasterizerState(&rd,&gameRS));
    rd.ScissorEnable=TRUE; HR(d->CreateRasterizerState(&rd,&clipRS));
    mainDS=dsv.Get(); clippedRS=clipRS.Get();
    HR(MH_Initialize()==MH_OK?S_OK:E_FAIL);
    auto table=*reinterpret_cast<void***>(c.Get());
    Check(MH_CreateHook(table[33],reinterpret_cast<void*>(&OM),reinterpret_cast<void**>(&originalOM))==MH_OK,"OM hook failed");
    Check(MH_EnableHook(table[33])==MH_OK,"OM enable failed");
    const char* shader=R"(
float4 VS(uint v:SV_VertexID,uint i:SV_InstanceID):SV_Position {
float2 p[3]={float2(-.95,-.8),float2(-.05,-.8),float2(-.5,.8)};
return float4(p[v]+float2(i,0),.5,1); }
float4 PS(float4 p:SV_Position):SV_Target { clip(p.y-4); return float4(1,0,0,1); }
float4 Green(float4 p:SV_Position):SV_Target { clip(p.y-4); return float4(0,1,0,1); }
struct MultiOut { float4 color:SV_Target0; float2 motion:SV_Target1; };
MultiOut Multi(float4 p:SV_Position) {
    clip(p.y-4); MultiOut o; o.color=float4(.5,.25,.125,1);
    o.motion=float2(p.x/128.0,-p.y/64.0); return o;
}
)";
    const auto compile=[&](const char* e,const char* profile) { ComPtr<ID3DBlob> b,error; HR(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,e,profile,0,0,&b,&error)); return b; };
    auto vb=compile("VS","vs_5_0"),pb=compile("PS","ps_5_0"),gb=compile("Green","ps_5_0");
    auto mb=compile("Multi","ps_5_0");
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps,green;
    HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));
    HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
    HR(d->CreatePixelShader(gb->GetBufferPointer(),gb->GetBufferSize(),nullptr,&green));
    ComPtr<ID3D11PixelShader> multi;
    HR(d->CreatePixelShader(mb->GetBufferPointer(),mb->GetBufferSize(),nullptr,&multi));
    D3D11_DEPTH_STENCIL_DESC dd{}; dd.DepthEnable=TRUE; dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    ComPtr<ID3D11DepthStencilState> write,equal; HR(d->CreateDepthStencilState(&dd,&write));
    dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO; dd.DepthFunc=D3D11_COMPARISON_EQUAL;
    HR(d->CreateDepthStencilState(&dd,&equal));
    auto* target=rtv.Get(); c->OMSetRenderTargets(1,&target,dsv.Get());
    c->OMSetDepthStencilState(write.Get(),0); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT vp{0,0,32,16,0,1}; c->RSSetViewports(1,&vp);
    c->VSSetShader(vs.Get(),nullptr,0); c->PSSetShader(ps.Get(),nullptr,0);
    const FLOAT zero[4]{}; c->ClearRenderTargetView(rtv.Get(),zero); c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1,0);
    c->DrawInstanced(3,1,0,0); // Actual world still only renders one eye.
    auto before=Read(d.Get(),c.Get(),color.Get()),beforeZ=Read(d.Get(),c.Get(),z.Get());
    afw_native_probe::RasterV1 game; game.rasterizer=gameRS.Get();
    using Replay=afw_probe::NativePlayerReplay;
    const auto draw=[&] { Check(afw_probe::nativePlayerReplayDepth==1 && afw_probe::drawObserverDepth==1,"replay guard missing"); c->DrawInstanced(3,2,0,0); };
    Replay missing;
    c->OMSetDepthStencilState(equal.Get(),0);
    Check(missing.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw),"EQUAL diagnostic rejected");
    auto missingBytes=Read(d.Get(),c.Get(),missing.targets[0].texture.Get());
    Check(std::all_of(missingBytes.begin(),missingBytes.end(),[](auto b){return b==0;}),"missing prerequisite was fabricated");
    Replay replay;
    c->OMSetDepthStencilState(write.Get(),0);
    Check(replay.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw),"opaque replay failed");
    auto both=Read(d.Get(),c.Get(),replay.targets[0].texture.Get());
    unsigned left=0,right=0;
    for (unsigned y=0;y<16;++y) for(unsigned x=0;x<32;++x) {
        auto red=both[4*(y*32+x)]; if(red) (x<16?left:right)++;
        if(y<4) Check(!red,"original PS discard was lost");
    }
    Check(left && left==right,"original two-eye instance arguments or scissor incorrect");
    c->OMSetDepthStencilState(equal.Get(),0); c->PSSetShader(green.Get(),nullptr,0);
    Check(replay.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw),"prepassed opaque replay failed");
    auto shaded=Read(d.Get(),c.Get(),replay.targets[0].texture.Get());
    for(size_t p=0;p<both.size();p+=4) Check(shaded[p]==0 && shaded[p+1]==both[p],"EQUAL shading mismatches private prepass");
    Check(Read(d.Get(),c.Get(),color.Get())==before && Read(d.Get(),c.Get(),z.Get())==beforeZ,"native color/depth was modified");
    // Actual depth-only Utility draw (no MRT), followed by original EQUAL
    // lighting. Never relax EQUAL or copy stale skipped-world depth to get color.
    Replay utility;
    c->OMSetRenderTargets(0,nullptr,dsv.Get()); c->OMSetDepthStencilState(write.Get(),0);
    Check(utility.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw,true),"depth-only Utility replay rejected");
    Check(utility.targets.empty(),"Utility fabricated color targets");
    c->OMSetRenderTargets(1,&target,dsv.Get()); c->OMSetDepthStencilState(equal.Get(),0);
    Check(utility.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw),"Utility -> EQUAL lighting rejected");
    Check(Read(d.Get(),c.Get(),utility.targets[0].texture.Get())==shaded,"Utility depth did not unlock exact EQUAL lighting");
    Check(Read(d.Get(),c.Get(),color.Get())==before && Read(d.Get(),c.Get(),z.Get())==beforeZ,"Utility modified game buffers");
    Check(!utility.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw,true),"read-only Utility accepted as a prepass");
    // Route the Utility pass through the public producer callback while the
    // runtime lighting mask says "not player". Nonplayer Utility must also
    // override a stale lighting flag instead of inheriting player ownership.
    afw_probe::NativePlayerProbe routed;
    afw_probe::NativePlayerProbeTestAccess::Arm(routed,c.Get(),reinterpret_cast<uintptr_t>(z.Get()),std::make_unique<Replay>(),{});
    afw_probe::NativePlayerProbeTestAccess::Query(routed,QueryRaster); probeGameRS=gameRS.Get();
    afw_probe::ObservedDraw args; args.kind=afw_probe::ObservedDraw::Kind::Instanced; args.count=3; args.instances=2;
    mesh.parent=&third; routed.BeginUtility(&mesh,&first,&third,13,2);
    c->OMSetRenderTargets(0,nullptr,dsv.Get()); c->OMSetDepthStencilState(write.Get(),0);
    routed.AfterDraw(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),false,draw,args,0);
    Check(afw_probe::NativePlayerProbeTestAccess::Replay(routed).utilityDraws==1,"Utility failed to reach independent producer");
    routed.EndUtility(); routed.BeginUtility(&unrelated,&first,&third,13,2);
    routed.AfterDraw(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),true,draw,args,reinterpret_cast<uintptr_t>(&mesh));
    Check(afw_probe::NativePlayerProbeTestAccess::Replay(routed).draws==1,"world Utility inherited lighting player scope");
    routed.EndUtility(); routed.LightingPass(19,4);
    c->OMSetRenderTargets(1,&target,dsv.Get()); c->OMSetDepthStencilState(equal.Get(),0);
    routed.AfterDraw(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),true,draw,args,reinterpret_cast<uintptr_t>(&mesh));
    auto& routedReplay=afw_probe::NativePlayerProbeTestAccess::Replay(routed);
    Check(routedReplay.draws==2 && routedReplay.utilityDraws==1 &&
        Read(d.Get(),c.Get(),routedReplay.targets[0].texture.Get())==shaded,"Utility/lighting producer sequence incorrect");
    Check(routedReplay.trace.str().find("family=utility technique=13")!=std::string::npos &&
        routedReplay.trace.str().find("family=lighting technique=19")!=std::string::npos,"pass identity absent from trace");
    ComPtr<ID3D11RasterizerState> restored; c->RSGetState(&restored); Check(restored==clipRS,"world clipping not restored");
    UINT n=1; D3D11_RECT rect{}; c->RSGetScissorRects(&n,&rect); Check(rect.right==16,"world eye scissor not restored");
    ComPtr<ID3D11PixelShader> restoredPS; c->PSGetShader(&restoredPS,nullptr,nullptr); Check(restoredPS==green,"PS changed");
    ComPtr<ID3D11RenderTargetView> restoredRT; ComPtr<ID3D11DepthStencilView> restoredDS;
    c->OMGetRenderTargets(1,&restoredRT,&restoredDS); Check(restoredRT==rtv && restoredDS==dsv,"OM state changed");
    Check(!replay.DrawPlayer(c.Get(),1,game,draw),"unrelated target accepted");
    D3D11_BLEND_DESC blend{}; blend.RenderTarget[0].BlendEnable=TRUE; blend.RenderTarget[0].RenderTargetWriteMask=15;
    blend.RenderTarget[0].SrcBlend=blend.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlend=blend.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ZERO;
    blend.RenderTarget[0].BlendOp=blend.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;
    ComPtr<ID3D11BlendState> alpha; HR(d->CreateBlendState(&blend,&alpha)); c->OMSetBlendState(alpha.Get(),nullptr,~0u);
    Check(replay.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw),"ONE/ZERO opaque overwrite misclassified as transparency");
    Check(Read(d.Get(),c.Get(),replay.targets[0].texture.Get())==shaded,"opaque blending changed original output");
    blend.RenderTarget[0].SrcBlend=D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
    alpha.Reset(); HR(d->CreateBlendState(&blend,&alpha)); c->OMSetBlendState(alpha.Get(),nullptr,~0u);
    Check(!replay.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw),"unvalidated source-alpha blend replayed");
    Check(replay.trace.str().find("blend0=1,15,5,6,1")!=std::string::npos &&
        replay.trace.str().find("reject=unverified_blend_equation")!=std::string::npos,"rejected blend equation not recorded");
    ComPtr<ID3D11BlendState> unchangedBlend; FLOAT unchangedFactors[4]; UINT unchangedMask;
    c->OMGetBlendState(&unchangedBlend,unchangedFactors,&unchangedMask);
    Check(unchangedBlend==alpha && unchangedMask==~0u,"blend state modified by rejection");
    auto masked=blend.RenderTarget[0]; masked.RenderTargetWriteMask=0;
    Check(!Replay::NeedsBlendValidation(masked),"write-disabled blend incorrectly rejected");
    c->OMSetBlendState(nullptr,nullptr,~0u); c->OMSetDepthStencilState(write.Get(),0);
    // Opposite world-eye parity must still restore right-half clipping, while
    // respecting an original game-enabled scissor within the private replay.
    clippedRect={16,0,32,16}; c->OMSetRenderTargets(1,&target,dsv.Get());
    game.rasterizer=clipRS.Get(); game.scissorCount=1; game.scissors[0]={0,8,32,16};
    Replay gameScissor;
    Check(gameScissor.DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw),"game-enabled scissor rejected");
    auto clipped=Read(d.Get(),c.Get(),gameScissor.targets[0].texture.Get());
    for (unsigned y=0;y<8;++y) for(unsigned x=0;x<32;++x) Check(!clipped[4*(y*32+x)+1],"game scissor ignored");
    n=1; c->RSGetScissorRects(&n,&rect); Check(rect.left==16 && rect.right==32,"opposite world-eye clipping leaked");
    UINT tagSize=4; uint32_t tag=0;
    HR(gameScissor.depth->GetPrivateData(afw_native_probe::PrivateDepthGuid,&tagSize,&tag));
    Check(tagSize==4 && tag==1,"scratch depth not excluded from legacy game-depth discovery");
    afw_native_probe::RasterV1 query; query.mainDepthIdentity=1;
    Check(afw_native_probe::Valid(query),"raster ABI valid request rejected");
    query.version=2; Check(!afw_native_probe::Valid(query),"raster ABI invalid version accepted");
    // Exercise actual staging/cropping/background completion-marker path, not
    // just the render core. It must never advertise a production-ready layer.
    afw_probe::NativePlayerProbe capture;
    auto captureReplay=std::make_unique<Replay>();
    Check(captureReplay->DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(z.Get()),game,draw),"capture fixture replay failed");
    auto directory=std::filesystem::temp_directory_path()/
        ("OCUNativePlayerTests-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    std::filesystem::create_directory(directory);
    afw_probe::NativePlayerProbeTestAccess::Arm(capture,c.Get(),reinterpret_cast<uintptr_t>(z.Get()),std::move(captureReplay),directory);
    ComPtr<ID3D11Texture2D> referenceDepth;
    td.Format=DXGI_FORMAT_R32_FLOAT; td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    HR(d->CreateTexture2D(&td,nullptr,&referenceDepth)); c->CopyResource(referenceDepth.Get(),z.Get());
    afw_capture::NativeFrameV1 frame; frame.sequence=7; frame.eye=0;
    frame.mainDepthIdentity=reinterpret_cast<uintptr_t>(z.Get()); frame.color=color.Get(); frame.depth=referenceDepth.Get();
    frame.colorRect=frame.depthRect={0,0,0,16,16,1};
    capture.Submit(c.Get(),frame); c->Flush(); // Test harness only; runtime never flushes.
    for(unsigned i=0;i<10000 && !afw_probe::NativePlayerProbeTestAccess::Completed(capture);++i) {
        afw_probe::NativePlayerProbeTestAccess::Poll(capture,c.Get()); Sleep(1);
    }
    Check(afw_probe::NativePlayerProbeTestAccess::Completed(capture)==1,"capture writer did not complete");
    std::ifstream marker(directory/"sample-0-complete.txt");
    std::string info((std::istreambuf_iterator<char>(marker)),{});
    Check(info.find("production_layer_ready=0")!=std::string::npos && info.find("bundle_complete=1")!=std::string::npos,"capture readiness mislabeled");
    Check(info.find("reference-real-eye-color=16,16,28,4")!=std::string::npos,"native reference crop invalid");
    Check(std::filesystem::file_size(directory/"sample-0-player-mrt0.bin")==32*16*4,"two-eye MRT readback truncated");
    std::cout<<"Capture fixture: "<<directory.string()<<'\n';

    // Same-stage snapshot oracle: actual D24S8 prepass and two original MRTs,
    // both real-eye parities. Later clears must not turn snapshots into Submit-
    // time data. Copy the entire DS resource, never an illegal depth eye crop.
    ComPtr<ID3D11Texture2D> stageZ,motionTarget;
    ComPtr<ID3D11DepthStencilView> stageDS;
    ComPtr<ID3D11RenderTargetView> motionRT;
    td.Format=DXGI_FORMAT_R24G8_TYPELESS; td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    HR(d->CreateTexture2D(&td,nullptr,&stageZ));
    dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
    HR(d->CreateDepthStencilView(stageZ.Get(),&dv,&stageDS));
    td.Format=DXGI_FORMAT_R16G16_FLOAT; td.BindFlags=D3D11_BIND_RENDER_TARGET;
    HR(d->CreateTexture2D(&td,nullptr,&motionTarget));
    HR(d->CreateRenderTargetView(motionTarget.Get(),nullptr,&motionRT));
    ID3D11RenderTargetView* stageRTs[]{rtv.Get(),motionRT.Get()};
    mainDS=stageDS.Get(); game.rasterizer=gameRS.Get(); game.scissorCount=0;
    for (unsigned eye=0;eye<2;++eye) {
        clippedRect={LONG(eye*16),0,LONG((eye+1)*16),16};
        c->OMSetRenderTargets(0,nullptr,stageDS.Get());
        c->ClearDepthStencilView(stageDS.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
        c->ClearRenderTargetView(rtv.Get(),zero); c->ClearRenderTargetView(motionRT.Get(),zero);
        c->OMSetDepthStencilState(write.Get(),0); c->PSSetShader(nullptr,nullptr,0);
        c->DrawInstanced(3,2,0,0);
        auto stageReplay=std::make_unique<Replay>();
        Check(stageReplay->DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(stageZ.Get()),game,draw,true,eye),"stage Utility failed");
        c->OMSetRenderTargets(2,stageRTs,stageDS.Get()); c->OMSetDepthStencilState(equal.Get(),0);
        c->PSSetShader(multi.Get(),nullptr,0); c->DrawInstanced(3,2,0,0);
        auto originalColor=Read(d.Get(),c.Get(),color.Get()),originalMotion=Read(d.Get(),c.Get(),motionTarget.Get());
        auto originalDepth=Read(d.Get(),c.Get(),stageZ.Get());
        Check(stageReplay->DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(stageZ.Get()),game,draw,false,eye),"stage Lighting failed");
        Check(stageReplay->SameStageReady() && stageReplay->sameStageEye==eye && stageReplay->sameStageDraw==2,"stage readiness/ordinal wrong");
        Check(Read(d.Get(),c.Get(),color.Get())==originalColor && Read(d.Get(),c.Get(),stageZ.Get())==originalDepth,
            "stage snapshots modified main buffers");
        auto snapColor=Read(d.Get(),c.Get(),stageReplay->sameStage[1].Get());
        auto snapMotion=Read(d.Get(),c.Get(),stageReplay->sameStage[2].Get());
        auto snapDepth=Read(d.Get(),c.Get(),stageReplay->sameStage[0].Get());
        auto privateColor=Read(d.Get(),c.Get(),stageReplay->targets[0].texture.Get());
        auto privateMotion=Read(d.Get(),c.Get(),stageReplay->targets[1].texture.Get());
        Check(snapDepth==originalDepth,"full depth snapshot differs");
        for(unsigned y=0;y<16;++y) for(unsigned x=0;x<16;++x) {
            size_t src=(y*32+eye*16+x)*4,dst=(y*16+x)*4;
            Check(!memcmp(&snapColor[dst],&originalColor[src],4) && !memcmp(&snapMotion[dst],&originalMotion[src],4),"stage real-eye crop incorrect");
            Check(!memcmp(&snapColor[dst],&privateColor[src],4) && !memcmp(&snapMotion[dst],&privateMotion[src],4),"same-stage replay is not exact");
        }
        // Rejected post-opaque alpha draws do not advance the private stage.
        c->OMSetBlendState(alpha.Get(),nullptr,~0u);
        Check(!stageReplay->DrawPlayer(c.Get(),reinterpret_cast<uintptr_t>(stageZ.Get()),game,draw,false,eye),"alpha stage accepted");
        Check(stageReplay->SameStageReady(),"rejected draw invalidated a matching stage");
        c->OMSetBlendState(nullptr,nullptr,~0u);
        c->ClearRenderTargetView(rtv.Get(),zero); c->ClearRenderTargetView(motionRT.Get(),zero);
        c->ClearDepthStencilView(stageDS.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
        Check(Read(d.Get(),c.Get(),stageReplay->sameStage[1].Get())==snapColor &&
            Read(d.Get(),c.Get(),stageReplay->sameStage[2].Get())==snapMotion &&
            Read(d.Get(),c.Get(),stageReplay->sameStage[0].Get())==snapDepth,"snapshot overwritten by later native rendering");
        // Ordinal guard must reject a mixed-stage private depth snapshot.
        ++stageReplay->draws; Check(!stageReplay->SameStageReady(),"later private draw left stale stage ready"); --stageReplay->draws;
        afw_probe::NativePlayerProbe stageCapture;
        auto stageDirectory=directory/("stage-eye-"+std::to_string(eye)); std::filesystem::create_directory(stageDirectory);
        afw_probe::NativePlayerProbeTestAccess::Arm(stageCapture,c.Get(),reinterpret_cast<uintptr_t>(stageZ.Get()),
            std::move(stageReplay),stageDirectory,eye);
        frame.eye=eye; frame.mainDepthIdentity=reinterpret_cast<uintptr_t>(stageZ.Get());
        frame.colorRect=frame.depthRect={eye*16,0,0,(eye+1)*16,16,1};
        stageCapture.Submit(c.Get(),frame); c->Flush();
        for(unsigned i=0;i<10000 && !afw_probe::NativePlayerProbeTestAccess::Completed(stageCapture);++i) {
            afw_probe::NativePlayerProbeTestAccess::Poll(stageCapture,c.Get()); Sleep(1);
        }
        Check(afw_probe::NativePlayerProbeTestAccess::Completed(stageCapture)==1,"stage bundle writer failed");
        std::ifstream stageMarker(stageDirectory/"sample-0-complete.txt");
        std::string stageInfo((std::istreambuf_iterator<char>(stageMarker)),{});
        Check(stageInfo.find("revision=3")!=std::string::npos && stageInfo.find("same_stage_ready=1")!=std::string::npos &&
            stageInfo.find("same-stage-main-depth=32,16,44,4")!=std::string::npos &&
            stageInfo.find("same-stage-real-eye-mrt1=16,16,34,4")!=std::string::npos,"stage metadata/readiness incorrect");
        std::ifstream stageColorFile(stageDirectory/"sample-0-same-stage-real-eye-mrt0.bin",std::ios::binary);
        std::vector<uint8_t> stageFile((std::istreambuf_iterator<char>(stageColorFile)),{});
        Check(stageFile==snapColor,"writer saved Submit-time buffer instead of frozen stage");
    }
    if (debug) {
        ComPtr<ID3D11InfoQueue> messages; HR(d.As(&messages));
        for (UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i) {
            SIZE_T size=0; messages->GetMessage(i,nullptr,&size); std::vector<uint8_t> bytes(size);
            auto* message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data()); HR(messages->GetMessage(i,message,&size));
            if(message->Severity<=D3D11_MESSAGE_SEVERITY_ERROR) { std::cerr<<message->pDescription<<'\n'; Check(false,"D3D debug-layer error"); }
        }
    }
    MH_DisableHook(table[33]);
    std::cout<<"Native player isolated replay: stereo, discard, missing/EQUAL prepass, rejection, state and scene preservation PASS\n";
    return 0;
} catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
