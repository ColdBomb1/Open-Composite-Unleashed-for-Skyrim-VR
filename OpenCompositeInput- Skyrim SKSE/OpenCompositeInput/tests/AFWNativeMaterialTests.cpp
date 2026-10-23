#define NOMINMAX
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include "../src/AFWNativeMaterialTrial.h"
#include "../src/AFWColorClearObserver.h"
using Microsoft::WRL::ComPtr;
namespace mat=afw_native_material;
unsigned checks=0,calls=0;
mat::ClearTracker* activeClears=nullptr;uint32_t clearSeq=0;unsigned clearCalls=0;
void STDMETHODCALLTYPE ObserveClear(ID3D11DeviceContext* c,ID3D11RenderTargetView* rt,const FLOAT* v){
    if(activeClears){++clearCalls;activeClears->Observe(c,clearSeq,rt,v);}
}
void Check(bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);}
void HR(HRESULT hr){if(FAILED(hr))throw std::runtime_error("D3D failure "+std::to_string(uint32_t(hr)));}
ComPtr<ID3DBlob> Compile(const char* src,const char* entry,const char* profile){
    ComPtr<ID3DBlob>b,e;const auto hr=D3DCompile(src,strlen(src),nullptr,nullptr,nullptr,entry,profile,0,0,&b,&e);
    if(FAILED(hr)&&e)std::cerr<<static_cast<const char*>(e->GetBufferPointer());HR(hr);return b;
}
std::vector<uint8_t> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t,unsigned bpp){
    D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);td.BindFlags=td.MiscFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D>copy;HR(d->CreateTexture2D(&td,nullptr,&copy));c->CopyResource(copy.Get(),t);
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(copy.Get(),0,D3D11_MAP_READ,0,&m));std::vector<uint8_t> b(td.Width*td.Height*bpp);
    for(UINT y=0;y<td.Height;++y)memcpy(b.data()+y*td.Width*bpp,static_cast<const char*>(m.pData)+y*m.RowPitch,td.Width*bpp);
    c->Unmap(copy.Get(),0);return b;
}
void STDMETHODCALLTYPE SetRS(ID3D11DeviceContext*c,ID3D11RasterizerState*s){c->RSSetState(s);}
void STDMETHODCALLTYPE SetSC(ID3D11DeviceContext*c,UINT n,const D3D11_RECT*r){c->RSSetScissorRects(n,r);}
void STDMETHODCALLTYPE Original(ID3D11DeviceContext*c,UINT n,UINT i,UINT s,INT b,UINT f){
    Check(afw_probe::nativeSceneDepthIssuing==1,"missing recursion guard");
    Check(afw_probe::drawObserverDepth>0,"missing observer guard");
    Check(n==3&&i==2&&s==1&&b==0&&f==0,"original draw arguments changed");++calls;c->DrawIndexedInstanced(n,i,s,b,f);
}
mat::Epoch epoch;unsigned worldEye=0;
HRESULT __cdecl Route(ID3D11DeviceContext*c,const mat::RequestV1*r){
    mat::Targets t;if(mat::Classify(c,r->mainDepthIdentity,t)!=mat::Reject::None)return S_FALSE;
    const auto hr=epoch.Prepare(c,*r,worldEye,t);if(hr!=S_OK)return hr;
    return afw_scene_depth::Issue(c,*r,nullptr,0,nullptr,SetRS,SetSC);
}
namespace afw_probe {struct NativeMaterialTrialTestAccess {
    static void TechniqueMode(NativeMaterialTrial&t,bool requested,bool visible,bool capture,DepthTrial::Phase phase){
        t.requested_=requested;t.visible_=visible;t.finalColorCapture_=capture;t.timing.phase=phase;
    }
    static void Init(NativeMaterialTrial&t,uint32_t seq){t.requested_=true;t.sequence_=seq;t.draw_=Route;t.frameDepthStart_=10;t.timing.phase=DepthTrial::StereoDepth;}
    static void Shadow(NativeMaterialTrial&t,afw_native_shadow::DrawFn fn){t.shadowDraw_=fn;}
    static bool LearnShadow(NativeMaterialTrial&t,ID3D11DeviceContext*c,uint32_t seq,uint64_t id,UINT w,UINT h){return t.shadowReader_.Observe(c,seq,id,w,h);}
    static void NoDrawBenchmark(NativeMaterialTrial&t,const std::filesystem::path& p,uint64_t identity){
        t.checked_=t.requested_=true;t.directory_=p;t.identity_=identity;
        const auto now=DepthTrial::Clock::now();
        t.timing.Tick(1,true,identity,0,0,0,now-std::chrono::seconds(27));
        t.timing.Tick(2,true,identity,0,0,0,now-std::chrono::seconds(8));
    }
    static void VisibleFinalColor(NativeMaterialTrial&t,const std::filesystem::path& p,uint64_t identity,bool candidate){
        t.checked_=t.requested_=t.visible_=t.finalColorCapture_=true;t.directory_=p;t.identity_=identity;
        t.timing.VisibleHands(true);
        const auto now=DepthTrial::Clock::now();
        // Begin at real relative times without sleeping. Control's ordinary
        // clock stays well inside baseline or the 120-second candidate window.
        t.timing.Tick(1,true,identity,0,0,0,now-std::chrono::seconds(candidate?30:12));
        t.timing.Tick(2,true,identity,0,0,0,now-std::chrono::seconds(1));
    }
};}
#include "AFWNativeShadowTests.h"
#include "AFWNativeCoverageTests.h"
int main(int argc,char**argv)try{
    // Request consumption/capture arming must not claim a startup thread.
    // The same gate surrounds BOTH Attach and even inactive lease SetFrame.
    for(unsigned requested=0;requested<2;++requested)for(unsigned visible=0;visible<2;++visible)
    for(unsigned capture=0;capture<2;++capture)for(unsigned gameplay=0;gameplay<2;++gameplay)
    for(unsigned phase=afw_probe::DepthTrial::Waiting;phase<=afw_probe::DepthTrial::Aborted;++phase){
        afw_probe::NativeMaterialTrial trial;
        afw_probe::NativeMaterialTrialTestAccess::TechniqueMode(trial,requested,visible,capture,afw_probe::DepthTrial::Phase(phase));
        const bool ready=requested && gameplay && (visible || capture) &&
            (phase==afw_probe::DepthTrial::Baseline || phase==afw_probe::DepthTrial::StereoDepth || phase==afw_probe::DepthTrial::Diagnostics);
        Check(trial.TechniqueHooksReady(gameplay)==ready,"technique stable-gameplay ownership gate");
    }
    bool hw=false,debug=false;for(int i=1;i<argc;++i){hw|=std::string(argv[i])=="--hardware";debug|=std::string(argv[i])=="--debug";}
    ComPtr<ID3D11Device>d;ComPtr<ID3D11DeviceContext>c;
    HR(D3D11CreateDevice(nullptr,hw?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,debug?D3D11_CREATE_DEVICE_DEBUG:0,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));ComPtr<ID3D11InfoQueue> messages;if(debug)HR(d.As(&messages));
    ComPtr<ID3D11DeviceContext1>c1;HR(c.As(&c1));
    constexpr UINT W=64,H=32;
    const char* src=R"(
float4 VS(uint v:SV_VertexID,uint i:SV_InstanceID):SV_Position {
 float2 p[3]={float2(-.85,-.8),float2(-.5,.85),float2(-.15,-.8)};return float4(p[v]+float2(i,0),.5,1);
}
void Z(float4 p:SV_Position){clip(p.y-4);clip(abs(p.y-13)-1.2);}
struct O {float3 a:SV_Target0;float2 b:SV_Target1;float4 c:SV_Target2;float4 d:SV_Target3;
float3 e:SV_Target4;float4 f:SV_Target5;float3 g:SV_Target6;float h:SV_Target7;};
O PS(float4 p:SV_Position){Z(p);O o;o.a=float3(.8,.4,.2);o.b=float2(.03,-.02);o.c=float4(.6,.7,.8,1);
o.d=float4(.4,.7,.8,1);o.e=float3(.02,.03,.04);o.f=float4(.1,.2,.3,1);o.g=float3(1,1,.2);o.h=.5;return o;}
)";
    auto vb=Compile(src,"VS","vs_5_0"),pb=Compile(src,"PS","ps_5_0"),zb=Compile(src,"Z","ps_5_0");
    ComPtr<ID3D11VertexShader>vs;ComPtr<ID3D11PixelShader>ps,zps;
    HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));
    HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
    HR(d->CreatePixelShader(zb->GetBufferPointer(),zb->GetBufferSize(),nullptr,&zps));
    c->VSSetShader(vs.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const uint32_t indices[]{99,0,1,2};D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(indices);bd.BindFlags=D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA id{indices};ComPtr<ID3D11Buffer>ib;HR(d->CreateBuffer(&bd,&id,&ib));c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);
    D3D11_VIEWPORT vp{0,0,W,H,0,1};c->RSSetViewports(1,&vp);
    D3D11_TEXTURE2D_DESC td{};td.Width=W;td.Height=H;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D>depth;ComPtr<ID3D11DepthStencilView>ds;HR(d->CreateTexture2D(&td,nullptr,&depth));
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    HR(d->CreateDepthStencilView(depth.Get(),&dv,&ds));const auto identity=reinterpret_cast<uint64_t>(depth.Get());
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_EQUAL;
    ComPtr<ID3D11DepthStencilState>equal;HR(d->CreateDepthStencilState(&dd,&equal));
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.DepthClipEnable=TRUE;rd.ScissorEnable=TRUE;
    ComPtr<ID3D11RasterizerState>clip;HR(d->CreateRasterizerState(&rd,&clip));
    std::array<ComPtr<ID3D11Texture2D>,8>texture;std::array<ComPtr<ID3D11RenderTargetView>,8>rt;ID3D11RenderTargetView* raw[8]{};
    td.BindFlags=D3D11_BIND_RENDER_TARGET;
    for(unsigned i=0;i<8;++i){td.Format=mat::Formats[i];HR(d->CreateTexture2D(&td,nullptr,&texture[i]));HR(d->CreateRenderTargetView(texture[i].Get(),nullptr,&rt[i]));raw[i]=rt[i].Get();}
    const float sentinel[]{.125f,.25f,.375f,.5f};
    // Match the captured game's RGB-only albedo/reflectance writes. Their
    // alpha must remain the original game-clear alpha, NOT a guessed zero.
    D3D11_BLEND_DESC nativeBlend{};nativeBlend.IndependentBlendEnable=TRUE;
    const UINT masks[]{7,15,15,7,7,7,7,7};
    for(unsigned i=0;i<8;++i)nativeBlend.RenderTarget[i].RenderTargetWriteMask=UINT8(masks[i]);
    ComPtr<ID3D11BlendState> nativeState;HR(d->CreateBlendState(&nativeBlend,&nativeState));c->OMSetBlendState(nativeState.Get(),nullptr,UINT_MAX);
    afw_probe::ObservedDraw draw{.kind=afw_probe::ObservedDraw::Kind::IndexedInstanced,.original=reinterpret_cast<uintptr_t>(Original),.count=3,.instances=2,.start=1};
    for(unsigned clearMV=0;clearMV<2;++clearMV)for(worldEye=0;worldEye<2;++worldEye){
        const uint32_t sequence=31+worldEye+clearMV*2;
        c->OMSetRenderTargets(0,nullptr,ds.Get());c->OMSetDepthStencilState(nullptr,0);c->RSSetState(nullptr);c->PSSetShader(zps.Get(),nullptr,0);
        c->ClearDepthStencilView(ds.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);c->DrawIndexedInstanced(3,2,1,0,0);
        const auto depthBefore=Read(d.Get(),c.Get(),depth.Get(),4);
        c->OMSetRenderTargets(8,raw,ds.Get());c->OMSetDepthStencilState(equal.Get(),0);c->PSSetShader(ps.Get(),nullptr,0);
        std::array<std::vector<uint8_t>,8>before,reference;
        for(unsigned i=0;i<8;++i){c->ClearRenderTargetView(rt[i].Get(),sentinel);before[i]=Read(d.Get(),c.Get(),texture[i].Get(),i==7?2:4);}
        c->DrawIndexedInstanced(3,2,1,0,0);
        for(unsigned i=0;i<8;++i){reference[i]=Read(d.Get(),c.Get(),texture[i].Get(),i==7?2:4);c->ClearRenderTargetView(rt[i].Get(),sentinel);}
        const D3D11_RECT sc{LONG(worldEye*W/2),0,LONG((worldEye+1)*W/2),H};c->RSSetState(clip.Get());c->RSSetScissorRects(1,&sc);
        afw_probe::NativeMaterialTrial trial;afw_probe::NativeMaterialTrialTestAccess::Init(trial,sequence);
        auto& z=afw_probe::nativeSceneDepth;z.enabled=true;z.observerFailed=false;z.issued=11;
        z.clearSequence=sequence;z.clearIdentity=identity;z.clearContext=c.Get();
        Check(!trial.Try(c.Get(),sequence,identity,false,draw),"world draw retained");
        Check(!trial.Try(c.Get(),sequence-1,identity,true,draw),"wrong sequence retained");
        z.issued=10;Check(!trial.Try(c.Get(),sequence,identity,true,draw),"missing stereo depth retained");z.issued=11;
        z.clearSequence=0;Check(!trial.Try(c.Get(),sequence,identity,true,draw),"stale clear retained");z.clearSequence=sequence;
        auto single=draw;single.instances=1;Check(!trial.Try(c.Get(),sequence,identity,true,single),"single instance expanded");
        Check(!trial.Try(c.Get(),sequence,identity,true,draw),"missing material clears accepted");
        for(unsigned missing=0;missing<8;++missing){if(missing==1)continue;
            afw_probe::NativeMaterialTrial incomplete;afw_probe::NativeMaterialTrialTestAccess::Init(incomplete,sequence);
            for(unsigned i=0;i<8;++i)if(i!=missing)incomplete.materialClears.Observe(c.Get(),sequence,rt[i].Get(),sentinel);
            const auto oldCalls=calls;
            Check(!incomplete.Try(c.Get(),sequence,identity,true,draw) && calls==oldCalls,"required shading clear bypassed");
            Check(incomplete.CaptureStatus(worldEye).find("_game_clear")==std::string::npos,"rejected draw published clear values");
        }
        activeClears=&trial.materialClears;clearSeq=sequence;
        Check(afw_probe::ColorClearObserver<>::Attach(c.Get(),ObserveClear),"color clear hook unavailable");
        const auto oldClears=clearCalls;
        // With no observed MRT1 clear, nonzero dirty motion survives outside
        // the original hand coverage, including alpha-discard holes. The trial
        // must generate exact RG inside coverage without adding any GPU clear.
        for(unsigned i=0;i<8;++i)if(i!=1 || clearMV)c->ClearRenderTargetView(rt[i].Get(),sentinel);
        Check(clearCalls==oldClears+7+clearMV,"clear callback not exactly once");
        Check(trial.Try(c.Get(),sequence,identity,true,draw),"valid original material draw rejected");
        Check(clearCalls==oldClears+7+clearMV,"trial inserted extra GPU clear");activeClears=nullptr;
        const auto status=trial.CaptureStatus(worldEye);
        Check(status.find("_candidate_required_clear_values_verified=1")!=std::string::npos,"required clear evidence lost");
        Check(status.find(clearMV?"_candidate_observed_clear_mask=255":"_candidate_observed_clear_mask=253")!=std::string::npos,"observed clear mask incorrect");
        Check(status.find(clearMV?"_candidate_clear_values_verified=1":"_candidate_clear_values_verified=0")!=std::string::npos,"all-clear evidence fabricated");
        Check((status.find("_game_clear1=")!=std::string::npos)==bool(clearMV),"unobserved motion clear fabricated");
        Check(status.find("_candidate_background_motion_validated=0")!=std::string::npos,"background motion incorrectly certified");
        ComPtr<ID3D11RasterizerState>rs;c->RSGetState(&rs);Check(rs==clip,"AFW raster not restored");
        UINT count=1;D3D11_RECT actual{};c->RSGetScissorRects(&count,&actual);Check(count==1&&!memcmp(&actual,&sc,sizeof(sc)),"AFW scissor not restored");
        unsigned covered=0;
        for(unsigned i=0;i<8;++i){const unsigned bpp=i==7?2:4;const auto result=Read(d.Get(),c.Get(),texture[i].Get(),bpp);
            for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){const size_t pixel=y*W+x;
                const bool hand=memcmp(reference[0].data()+pixel*4,before[0].data()+pixel*4,4)!=0;
                if(i==0&&hand)++covered;
                const auto* expected=reference[i].data()+pixel*bpp;
                Check(!memcmp(result.data()+pixel*bpp,expected,bpp),"native material mismatch or real-eye/stale-half corruption");}
            mat::Targets targets;Check(mat::Classify(c.Get(),identity,targets)==mat::Reject::None,"classifier changed");
            mat::RequestV1 request;request.sequence=sequence;request.mainDepthIdentity=identity;request.draw=[](void*){};
            HR(epoch.Prepare(c.Get(),request,worldEye,targets));Check(Read(d.Get(),c.Get(),texture[i].Get(),bpp)==result,"second draw cleared first hand");
        }
        Check(covered>100,"empty reference draw");Check(depthBefore==Read(d.Get(),c.Get(),depth.Get(),4),"material route changed prepass depth");
        trial.timing.phase=afw_probe::DepthTrial::Recovery;Check(!trial.Try(c.Get(),sequence,identity,true,draw),"recovery retained draws");
    }
    mat::Targets targets;Check(mat::Classify(c.Get(),identity+1,targets)==mat::Reject::Target,"wrong main target accepted");
    c->PSSetShader(nullptr,nullptr,0);Check(mat::Classify(c.Get(),identity,targets)==mat::Reject::Shader,"null original PS accepted");c->PSSetShader(ps.Get(),nullptr,0);
    for(unsigned slot=0;slot<8;++slot){auto* p=raw[slot];raw[slot]=nullptr;c->OMSetRenderTargets(8,raw,ds.Get());
        Check(mat::Classify(c.Get(),identity,targets)==mat::Reject::Layout,"missing MRT accepted");raw[slot]=p;}
    c->OMSetRenderTargets(8,raw,ds.Get());
    D3D11_BLEND_DESC blend{};for(auto& b:blend.RenderTarget)b.RenderTargetWriteMask=15;
    for(unsigned slot=0;slot<8;++slot){blend.IndependentBlendEnable=TRUE;blend.RenderTarget[slot].RenderTargetWriteMask=0;
        ComPtr<ID3D11BlendState>b;HR(d->CreateBlendState(&blend,&b));c->OMSetBlendState(b.Get(),nullptr,UINT_MAX);
        Check(mat::Classify(c.Get(),identity,targets)==mat::Reject::Blend,"partial material writes accepted");blend.RenderTarget[slot].RenderTargetWriteMask=15;}
    for(unsigned partialRG:{1u,2u}){blend.RenderTarget[1].RenderTargetWriteMask=UINT8(partialRG);
        ComPtr<ID3D11BlendState>b;HR(d->CreateBlendState(&blend,&b));c->OMSetBlendState(b.Get(),nullptr,UINT_MAX);
        Check(mat::Classify(c.Get(),identity,targets)==mat::Reject::Blend,"partial motion RG accepted");}
    blend.RenderTarget[1].RenderTargetWriteMask=3;blend.RenderTarget[1].BlendEnable=TRUE;
    blend.RenderTarget[1].SrcBlend=blend.RenderTarget[1].SrcBlendAlpha=D3D11_BLEND_ONE;
    blend.RenderTarget[1].DestBlend=blend.RenderTarget[1].DestBlendAlpha=D3D11_BLEND_ZERO;
    blend.RenderTarget[1].BlendOp=blend.RenderTarget[1].BlendOpAlpha=D3D11_BLEND_OP_ADD;
    {ComPtr<ID3D11BlendState>b;HR(d->CreateBlendState(&blend,&b));c->OMSetBlendState(b.Get(),nullptr,UINT_MAX);
        Check(mat::Classify(c.Get(),identity,targets)==mat::Reject::Blend,"blended motion accepted");}
    c->OMSetBlendState(nullptr,nullptr,UINT_MAX);
    // Domain locking changes no pixels/predication. A predicated game clear
    // cannot certify initialization, nor can evidence from a previous frame.
    D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0};ComPtr<ID3D11Predicate> pred;HR(d->CreatePredicate(&q,&pred));
    const auto beforeLock=Read(d.Get(),c.Get(),texture[0].Get(),4);
    c->Begin(pred.Get());c->End(pred.Get());c->SetPredication(pred.Get(),FALSE);
    mat::RequestV1 r;r.sequence=90;r.mainDepthIdentity=identity;r.draw=[](void*){};
    Check(mat::Classify(c.Get(),identity,targets)==mat::Reject::None,"predicated original draw rejected");HR(epoch.Prepare(c.Get(),r,0,targets));
    ComPtr<ID3D11Predicate> afterPred;BOOL value=TRUE;c->GetPredication(&afterPred,&value);Check(afterPred==pred&&!value,"predication not restored");
    mat::ClearTracker tracker;for(unsigned i=0;i<8;++i)tracker.Observe(c.Get(),90,rt[i].Get(),sentinel);
    Check(!tracker.Matches(c.Get(),90,targets),"predicated clear accepted");
    c->SetPredication(nullptr,FALSE);Check(beforeLock==Read(d.Get(),c.Get(),texture[0].Get(),4),"domain locking changed pixels");
    for(unsigned i=0;i<8;++i)tracker.Observe(c.Get(),90,rt[i].Get(),sentinel);
    Check(tracker.Matches(c.Get(),90,targets),"original full clear evidence lost");
    Check(!tracker.Matches(c.Get(),91,targets),"stale material clear accepted");
    Check(tracker.Value(texture[3].Get())[3]==.5f,"original albedo alpha clear lost");
    c->SetPredication(pred.Get(),FALSE);tracker.Observe(c.Get(),90,rt[3].Get(),sentinel);c->SetPredication(nullptr,FALSE);
    Check(!tracker.Matches(c.Get(),90,targets),"later unsupported clear did not invalidate earlier evidence");
    Check(tracker.ValidMask(c.Get(),90,targets)==(255u^8u),"missing clear slot is not reported exactly");
    Check(tracker.Report(c.Get(),90,targets).find("clear_status=predicated")!=std::string::npos,"clear rejection reason missing");
    Check(tracker.Value(texture[3].Get())[3]==0,"invalid clear exposes old alpha");
    // Regression: repeated unsupported clears of ONE resource must not fill
    // the identity table or reject unrelated valid clears through overflow.
    c->SetPredication(pred.Get(),FALSE);
    for(unsigned i=0;i<100;++i)tracker.Observe(c.Get(),90,rt[3].Get(),sentinel);
    c->SetPredication(nullptr,FALSE);tracker.Observe(c.Get(),90,rt[3].Get(),sentinel);
    Check(tracker.overflows==0 && tracker.Matches(c.Get(),90,targets),"invalid clear identities exhausted tracker");
    const auto old=targets.resources[0];targets.resources[0]=depth;
    Check(epoch.Prepare(c.Get(),r,0,targets)==S_FALSE,"same-frame domain changed");targets.resources[0]=old;
    Check(epoch.Prepare(c.Get(),r,1,targets)==S_FALSE,"same-frame eye changed");
    afw_material::ControlV1 ctl;ctl.eligible=1;afw_material::MaterialLeaseBudget lease;afw_material::OverrideBudget full;
    Check(!full.Accept(ctl,afw_material::NativeMaterialCapture),"candidate disabled world skipping");
    Check(!full.Accept(ctl,afw_material::NativeHandsVisible),"visible hands disabled world skipping");
    afw_material::MaterialLeaseBudget handsLease;
    Check(handsLease.Accept(ctl,afw_material::NativeHandsVisible,100),"visible hands lease rejected");
    ++ctl.sequence;Check(!handsLease.Accept(ctl,afw_material::NativeHandsVisible,150100),"visible hands lease unbounded");
    Check(!lease.Accept(ctl,S_OK,1),"native reference granted material lease");
    Check(lease.Accept(ctl,afw_material::NativeMaterialActive,100),"material lease rejected");
    Check(!lease.Accept(ctl,afw_material::NativeMaterialCapture,100),"duplicate sequence lease");
    ++ctl.sequence;Check(!lease.Accept(ctl,afw_material::NativeMaterialActive,60100),"expired lease renewed");
    afw_material::MaterialLeaseBudget limit;for(unsigned i=0;i<3600;++i){ctl.sequence=i;Check(limit.Accept(ctl,afw_material::NativeMaterialActive,100+i),"early budget exhaustion");}
    ++ctl.sequence;Check(!limit.Accept(ctl,afw_material::NativeMaterialActive,5000),"unbounded draw lease");
    Check(calls==4,"original callback count not exactly once");
    {
        afw_probe::NativeMaterialTrial trial;afw_probe::MaterialOracle oracle;
        const auto path=std::filesystem::temp_directory_path()/("afw-material-no-draw-test-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
        std::filesystem::create_directories(path);
        afw_probe::NativeMaterialTrialTestAccess::NoDrawBenchmark(trial,path,identity);oracle.ArmCandidate(path);
        afw_material::ControlV1 control;control.sequence=3;control.eligible=1;
        Check(trial.Control(control,oracle)==S_FALSE,"zero-draw trial requested native capture");
        Check(trial.timing.phase==afw_probe::DepthTrial::Aborted && !trial.Retain(),"zero-draw benchmark kept retaining depth");
        Check(oracle.saved==0 && !oracle.Armed(),"zero-draw benchmark kept heavy capture armed");
        Check(std::filesystem::file_size(path/"performance.txt")>0,"zero-draw failure report not saved");
    }
    // Final-color diagnostics observe the existing visible-hands candidate;
    // selecting an oracle sample must NOT turn this into a full-world oracle
    // frame or require the older post-benchmark Diagnostics/Observe phase.
    for(unsigned eye=0;eye<2;++eye)for(bool candidate:{false,true}){
        afw_probe::NativeMaterialTrial trial;afw_probe::MaterialOracle oracle;
        const auto path=std::filesystem::temp_directory_path()/("afw-visible-final-color-test-"+
            std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())+"-"+
            std::to_string(eye)+"-"+std::to_string(candidate));
        afw_probe::NativeMaterialTrialTestAccess::VisibleFinalColor(trial,path,identity,candidate);
        oracle.ArmFinalColorCandidate(path);
        afw_material::ControlV1 control;control.sequence=100;control.eligible=1;control.sourceEye=eye;
        Check(oracle.Control(control,std::chrono::steady_clock::now()-std::chrono::seconds(11))==S_FALSE,
            "final-color oracle selected before its warmup");
        Check(!oracle.Selected()&&oracle.Armed(),"final-color oracle was not primed");
        ++control.sequence;
        const auto result=trial.Control(control,oracle);
        Check(trial.FinalColorCapture(),"final-color trial not live after control");
        Check(!trial.timing.Observe(),"fixture accidentally used legacy diagnostic phase");
        Check(trial.timing.phase==(candidate?afw_probe::DepthTrial::StereoDepth:afw_probe::DepthTrial::Baseline),
            "final-color control aborted or changed the candidate phase");
        Check(oracle.failure.empty(),"final-color selection failed phase validation");
        if(candidate){
            Check(oracle.Selected(),"retained final-color sample never selected");
            Check(result==afw_material::NativeHandsVisible,"final-color selection lost visible-hands reply");
            Check(result!=S_OK&&result!=afw_material::NativeMaterialCapture,
                "final-color selection requested native world or legacy material capture");
            afw_material::OverrideBudget fullWorld;afw_material::MaterialLeaseBudget visibleLease;
            Check(!fullWorld.Accept(control,result),"final-color observation disabled world skipping");
            Check(visibleLease.Accept(control,result,100),"selected sample lost visible material lease");
            Check(trial.Control(control,oracle)==S_FALSE&&oracle.Selected()&&oracle.failure.empty(),
                "duplicate control invalidated selected final-color frame");
        }else{
            Check(result==S_FALSE&&!trial.Retain(),"baseline accidentally retained native material");
            Check(!oracle.Selected()&&oracle.Armed(),"final-color capture ignored Retain eligibility");
        }
    }
    c->ClearState();RunShadowTests(d.Get(),c.Get());c->ClearState();RunCoverageTests(d.Get(),c.Get());
    if(messages){const auto n=messages->GetNumStoredMessages();for(UINT64 i=0;i<n;++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<uint8_t>b(size);auto*m=reinterpret_cast<D3D11_MESSAGE*>(b.data());
        HR(messages->GetMessage(i,m,&size));if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D debug warning/error");}}}
    std::cout<<"PASS NativeMaterial "<<checks<<" checks; "<<calls<<" original callbacks; "<<(hw?"hardware":"WARP")<<" debug="<<debug<<'\n';return 0;
}catch(const std::exception&e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
