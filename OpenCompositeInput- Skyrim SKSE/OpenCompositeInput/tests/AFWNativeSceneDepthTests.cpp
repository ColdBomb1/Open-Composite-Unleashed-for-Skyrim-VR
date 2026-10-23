#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <stdexcept>
#include <string>
#include <iostream>
#include <vector>
#include <cstring>
#include "../src/AFWNativeSceneDepthClient.h"

using Microsoft::WRL::ComPtr;
namespace depth = afw_scene_depth;
unsigned checks=0, issued=0, pixelChecks=0;
void Check(bool v,const char* message) { ++checks; if(!v) throw std::runtime_error(message); }
void HR(HRESULT hr) { if(FAILED(hr)) throw std::runtime_error("D3D operation failed: "+std::to_string(uint32_t(hr))); }
void STDMETHODCALLTYPE SetRS(ID3D11DeviceContext* c,ID3D11RasterizerState* s) { c->RSSetState(s); }
void STDMETHODCALLTYPE SetSc(ID3D11DeviceContext* c,UINT n,const D3D11_RECT* r) { c->RSSetScissorRects(n,r); }
ID3D11RasterizerState* gameRaster=nullptr;
UINT gameCount=0;
D3D11_RECT gameRects[16]{};
uint32_t expectedSequence=31;
bool routeEnabled=true;
afw_probe::NativeSceneDepthClient* observerClient=nullptr;
uint64_t observerIdentity=0;
unsigned beforeCalls=0,afterCalls=0;
bool Before(ID3D11DeviceContext* c,const afw_probe::ObservedDraw& draw) {
    ++beforeCalls; return observerClient->Try(c,expectedSequence,observerIdentity,draw);
}
void After(ID3D11DeviceContext*,const afw_probe::ObservedDraw&) { ++afterCalls; }
bool __cdecl Enabled() { return routeEnabled; }
HRESULT __cdecl Route(ID3D11DeviceContext* c,const depth::RequestV1* r) {
    if (!r || !depth::Valid(*r)) return E_INVALIDARG;
    if (!routeEnabled || r->sequence != expectedSequence || depth::Classify(c,r->mainDepthIdentity) != depth::Reject::None) return S_FALSE;
    return depth::Issue(c,*r,gameRaster,gameCount,gameRects,SetRS,SetSc);
}
void STDMETHODCALLTYPE OriginalDII(ID3D11DeviceContext* c,UINT n,UINT i,UINT s,INT b,UINT f) {
    Check(afw_probe::nativeSceneDepthIssuing==1,"original draw lacks recursion guard");
    Check(afw_probe::drawObserverDepth>0,"original draw lacks observer guard");
    ++issued; c->DrawIndexedInstanced(n,i,s,b,f);
}
std::vector<uint32_t> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t) {
    D3D11_TEXTURE2D_DESC desc{}; t->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=desc.MiscFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> copy; HR(d->CreateTexture2D(&desc,nullptr,&copy)); c->CopyResource(copy.Get(),t);
    D3D11_MAPPED_SUBRESOURCE m{}; HR(c->Map(copy.Get(),0,D3D11_MAP_READ,0,&m));
    std::vector<uint32_t> bytes(desc.Width*desc.Height);
    for(UINT y=0;y<desc.Height;++y) memcpy(bytes.data()+y*desc.Width,static_cast<const char*>(m.pData)+y*m.RowPitch,desc.Width*4);
    c->Unmap(copy.Get(),0); return bytes;
}
ComPtr<ID3DBlob> Compile(const char* source,const char* entry,const char* profile) {
    ComPtr<ID3DBlob> b,error;
    const auto hr=D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_ENABLE_STRICTNESS,0,&b,&error);
    if (FAILED(hr) && error) std::cerr<<static_cast<const char*>(error->GetBufferPointer());
    HR(hr); return b;
}
#include "AFWDepthTrialTests.h"
int main(int argc,char** argv) try {
    bool hardware=false,debug=false;
    for(int i=1;i<argc;++i) { hardware|=std::string(argv[i])=="--hardware"; debug|=std::string(argv[i])=="--debug"; }
    ComPtr<ID3D11Device> d; ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> queue; if(debug) HR(d.As(&queue));
    const char* source=R"(
cbuffer Scene : register(b0) { float z; float scale; float pad1; float pad2; };
float4 VS(uint v:SV_VertexID,uint i:SV_InstanceID):SV_Position {
    float2 p[3]={float2(-.95,-.9),float2(-.05,-.9),float2(-.5,.9)};
    p[v].x=(p[v].x+.5)*scale-.5;
    return float4(p[v]+float2(i,0),z,1);
}
float4 PS(float4 p:SV_Position):SV_Target0 {
    // Original material alpha holes must survive a depth-only draw.
    clip(p.y-3); clip(abs(p.y-9)-.7); return float4(1,.25,.5,1);
}
void DepthPS(float4 p:SV_Position) { clip(p.y-3); clip(abs(p.y-9)-.7); }
)";
    auto vb=Compile(source,"VS","vs_5_0"),pb=Compile(source,"PS","ps_5_0");
    auto dp=Compile(source,"DepthPS","ps_5_0");
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps,depthPS;
    HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));
    HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
    HR(d->CreatePixelShader(dp->GetBufferPointer(),dp->GetBufferSize(),nullptr,&depthPS));
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth=16; bd.Usage=D3D11_USAGE_DEFAULT; bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> cb,ib; HR(d->CreateBuffer(&bd,nullptr,&cb));
    const uint32_t indices[]{99,0,2,1}; D3D11_SUBRESOURCE_DATA data{indices};
    bd.BindFlags=D3D11_BIND_INDEX_BUFFER; HR(d->CreateBuffer(&bd,&data,&ib));
    c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs.Get(),nullptr,0); c->PSSetShader(depthPS.Get(),nullptr,0);
    auto* cbptr=cb.Get(); c->VSSetConstantBuffers(0,1,&cbptr);
    const auto scene=[&](float z,float scale=1.f) { const float v[]{z,scale,0,0}; c->UpdateSubresource(cb.Get(),0,nullptr,v,0,0); };
    D3D11_VIEWPORT vp{0,0,38,19,0,1}; c->RSSetViewports(1,&vp);
    D3D11_RASTERIZER_DESC rd{}; rd.FillMode=D3D11_FILL_SOLID; rd.CullMode=D3D11_CULL_NONE; rd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> full,clipped;
    HR(d->CreateRasterizerState(&rd,&full)); rd.ScissorEnable=TRUE; HR(d->CreateRasterizerState(&rd,&clipped));
    D3D11_DEPTH_STENCIL_DESC dd{}; dd.DepthEnable=TRUE; dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    ComPtr<ID3D11DepthStencilState> write,equal,bad;
    HR(d->CreateDepthStencilState(&dd,&write)); dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO; dd.DepthFunc=D3D11_COMPARISON_EQUAL;
    HR(d->CreateDepthStencilState(&dd,&equal));
    D3D11_TEXTURE2D_DESC td{}; td.Width=38; td.Height=19; td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM; td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> color; ComPtr<ID3D11RenderTargetView> rtv;
    HR(d->CreateTexture2D(&td,nullptr,&color)); HR(d->CreateRenderTargetView(color.Get(),nullptr,&rtv));
    const float sentinel[]{.125f,.5f,.875f,1}; c->ClearRenderTargetView(rtv.Get(),sentinel);
    const auto beforeColor=Read(d.Get(),c.Get(),color.Get());
    auto* rt=rtv.Get();
    afw_probe::ObservedDraw draw{.kind=afw_probe::ObservedDraw::Kind::IndexedInstanced,
        .original=reinterpret_cast<uintptr_t>(&OriginalDII),.count=3,.instances=2,.start=1};

    for (const auto format : {DXGI_FORMAT_R32_TYPELESS,DXGI_FORMAT_R24G8_TYPELESS}) {
        td.Format=format; td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> z,reference; HR(d->CreateTexture2D(&td,nullptr,&z)); HR(d->CreateTexture2D(&td,nullptr,&reference));
        D3D11_DEPTH_STENCIL_VIEW_DESC vd{}; vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        vd.Format=format==DXGI_FORMAT_R32_TYPELESS?DXGI_FORMAT_D32_FLOAT:DXGI_FORMAT_D24_UNORM_S8_UINT;
        ComPtr<ID3D11DepthStencilView> ds,ref; HR(d->CreateDepthStencilView(z.Get(),&vd,&ds)); HR(d->CreateDepthStencilView(reference.Get(),&vd,&ref));
        const auto identity=reinterpret_cast<uint64_t>(z.Get());
        const UINT clearFlags=D3D11_CLEAR_DEPTH|(format==DXGI_FORMAT_R24G8_TYPELESS?D3D11_CLEAR_STENCIL:0);
        for(UINT eye=0;eye<2;++eye) for(UINT scissorMode=0;scissorMode<3;++scissorMode) {
            // Original game full/default or enabled subrectangle, followed by
            // AFW's effective eye clip. Exercise stale disabled scissors too.
            gameRaster=scissorMode==2?clipped.Get():(scissorMode==1?nullptr:full.Get());
            gameCount=1; gameRects[0]=scissorMode==2?D3D11_RECT{2,5,36,18}:D3D11_RECT{0,0,1,1};
            const D3D11_RECT eyeRect{LONG(eye*19),0,LONG((eye+1)*19),19};
            const auto clip=[&] { c->RSSetState(clipped.Get()); c->RSSetScissorRects(1,&eyeRect); };
            afw_probe::NativeSceneDepthClient client; client.enabledFn=Enabled; client.drawFn=Route; client.Refresh(); client.utility=true;
            scene(.4f,.55f); c->OMSetRenderTargets(0,nullptr,ds.Get()); c->OMSetDepthStencilState(write.Get(),0); clip();
            c->PSSetShader(depthPS.Get(),nullptr,0);
            c->ClearDepthStencilView(ds.Get(),clearFlags,1,0);
            Check(!client.Try(c.Get(),31,identity,draw),"missing current clear accepted");
            client.ObserveClear(c.Get(),ds.Get(),31,identity,clearFlags,1);
            const auto oldIssued=issued;
            Check(client.Try(c.Get(),31,identity,draw),"depth draw not issued");
            Check(issued==oldIssued+1,"original draw not issued exactly once");
            Check(!client.Try(c.Get(),32,identity,draw),"old frame clear accepted");
            Check(!client.Try(c.Get(),31,reinterpret_cast<uint64_t>(reference.Get()),draw),"different main depth accepted");
            ComPtr<ID3D11RasterizerState> got; c->RSGetState(&got); Check(got==clipped,"AFW raster state not restored");
            D3D11_RECT gotRect{}; UINT n=1; c->RSGetScissorRects(&n,&gotRect);
            Check(n==1 && memcmp(&gotRect,&eyeRect,sizeof(gotRect))==0,"AFW eye scissor not restored");
            ComPtr<ID3D11PixelShader> gotPS; c->PSGetShader(&gotPS,nullptr,nullptr); Check(gotPS==depthPS,"original alpha/discard PS changed");
            scene(.65f,1.f); Check(client.Try(c.Get(),31,identity,draw),"second native depth draw rejected");
            auto actual=Read(d.Get(),c.Get(),z.Get());
            c->OMSetRenderTargets(0,nullptr,ref.Get()); c->ClearDepthStencilView(ref.Get(),clearFlags,1,0);
            c->RSSetState(gameRaster); c->RSSetScissorRects(gameCount,gameRects);
            scene(.4f,.55f); c->DrawIndexedInstanced(3,2,1,0,0);
            scene(.65f,1.f); c->DrawIndexedInstanced(3,2,1,0,0);
            const auto expected=Read(d.Get(),c.Get(),reference.Get());
            unsigned l=0,r=0;
            for(size_t i=0;i<actual.size();++i) {
                ++pixelChecks; Check(actual[i]==expected[i],"native scene-depth differs from original stereo depth");
                const bool covered=format==DXGI_FORMAT_R24G8_TYPELESS?(actual[i]&0xffffff)!=0xffffff:actual[i]!=0x3f800000;
                if(covered) (i%38<19?l:r)++;
                if(i/38<3) Check(!covered,"original alpha discard lost");
            }
            if (!l || !r) std::cerr<<"coverage format="<<format<<" eye="<<eye<<" scissorMode="<<scissorMode<<" left="<<l<<" right="<<r<<'\n';
            Check(l && r,"omitted eye still empty");
            // Demonstrate downstream original EQUAL player shading sees the
            // CURRENT nearer occluder in both eyes. No reconstructed color,
            // HUD or deferred material fidelity is claimed by this fixture.
            c->OMSetDepthStencilState(equal.Get(),0); scene(.65f);
            const auto light=[&](ID3D11DepthStencilView* view) {
                c->ClearRenderTargetView(rtv.Get(),sentinel); c->OMSetRenderTargets(1,&rt,view);
                c->PSSetShader(ps.Get(),nullptr,0);
                c->RSSetState(gameRaster); c->RSSetScissorRects(gameCount,gameRects);
                c->DrawIndexedInstanced(3,2,1,0,0); return Read(d.Get(),c.Get(),color.Get());
            };
            Check(light(ds.Get())==light(ref.Get()),"native EQUAL visibility differs from original scene prepass");
            c->ClearRenderTargetView(rtv.Get(),sentinel); c->OMSetRenderTargets(1,&rt,ds.Get());
            c->OMSetDepthStencilState(write.Get(),0); clip();
            const auto prior=issued;
            Check(!client.Try(c.Get(),31,identity,draw),"color shading was expanded to both eyes");
            Check(issued==prior,"rejected color pass invoked original callback");
            Check(Read(d.Get(),c.Get(),color.Get())==beforeColor,"depth route modified color");
            c->OMSetRenderTargets(0,nullptr,ds.Get());
            c->PSSetShader(depthPS.Get(),nullptr,0);
            client.utility=false; Check(!client.Try(c.Get(),31,identity,draw),"non-Utility pass routed"); client.utility=true;
            client.observerFailed=true; Check(!client.Try(c.Get(),31,identity,draw),"incomplete draw observer accepted"); client.observerFailed=false;
            client.ObserveClear(c.Get(),ds.Get(),31,identity,D3D11_CLEAR_STENCIL,0);
            Check(client.Try(c.Get(),31,identity,draw),"stencil-only clear erased valid depth epoch");
            client.ObserveClear(c.Get(),ds.Get(),31,identity,D3D11_CLEAR_DEPTH,0);
            Check(!client.Try(c.Get(),31,identity,draw),"unsupported reverse clear accepted");
            client.ObserveClear(c.Get(),ds.Get(),31,identity,clearFlags,1);
            routeEnabled=false; client.Refresh(); Check(!client.Try(c.Get(),31,identity,draw),"disabled experiment issued draw");
            routeEnabled=true; client.Refresh(); client.utility=true;
            Check(!client.Try(c.Get(),31,identity,draw),"re-enable reused old clear");
        }

        c->OMSetRenderTargets(0,nullptr,ds.Get()); c->OMSetDepthStencilState(write.Get(),0); c->OMSetBlendState(nullptr,nullptr,~0u);
        Check(depth::Classify(c.Get(),identity)==depth::Reject::None,"no RTV depth pass rejected");
        Check(depth::Classify(c.Get(),identity+1)==depth::Reject::Target,"non-main target accepted");
        c->OMSetDepthStencilState(equal.Get(),0); Check(depth::Classify(c.Get(),identity)==depth::Reject::DepthState,"EQUAL/read-only stage accepted");
        for(const auto func : {D3D11_COMPARISON_ALWAYS,D3D11_COMPARISON_GREATER,D3D11_COMPARISON_EQUAL}) {
            dd.DepthEnable=TRUE; dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc=func;
            bad.Reset(); HR(d->CreateDepthStencilState(&dd,&bad)); c->OMSetDepthStencilState(bad.Get(),0);
            Check(depth::Classify(c.Get(),identity)==depth::Reject::DepthState,"unsafe depth function accepted");
        }
        dd.DepthFunc=D3D11_COMPARISON_LESS; dd.StencilEnable=TRUE;
        dd.FrontFace.StencilFunc=dd.BackFace.StencilFunc=D3D11_COMPARISON_ALWAYS;
        dd.FrontFace.StencilFailOp=dd.FrontFace.StencilDepthFailOp=dd.FrontFace.StencilPassOp=D3D11_STENCIL_OP_KEEP;
        dd.BackFace=dd.FrontFace;
        bad.Reset(); HR(d->CreateDepthStencilState(&dd,&bad)); c->OMSetDepthStencilState(bad.Get(),0);
        Check(depth::Classify(c.Get(),identity)==depth::Reject::DepthState,"stencil pass accepted"); dd.StencilEnable=FALSE;
        c->OMSetDepthStencilState(nullptr,0); Check(depth::Classify(c.Get(),identity)==depth::Reject::None,"default depth state rejected");
        c->OMSetDepthStencilState(write.Get(),0);
        ID3D11RenderTargetView* mrt[3]{nullptr,nullptr,rt}; c->OMSetRenderTargets(3,mrt,ds.Get());
        Check(depth::Classify(c.Get(),identity)==depth::Reject::ColorWrites,"higher MRT writer missed");
        D3D11_BLEND_DESC blend{}; blend.IndependentBlendEnable=TRUE;
        for(auto& b:blend.RenderTarget) { b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE; b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ZERO;
            b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD; }
        ComPtr<ID3D11BlendState> bs;
        const auto setBlend=[&] { bs.Reset(); HR(d->CreateBlendState(&blend,&bs)); c->OMSetBlendState(bs.Get(),nullptr,~0u); };
        setBlend(); Check(depth::Classify(c.Get(),identity)==depth::Reject::None,"masked MRT pass rejected");
        blend.RenderTarget[2].RenderTargetWriteMask=1; setBlend();
        Check(depth::Classify(c.Get(),identity)==depth::Reject::ColorWrites,"independent higher MRT channel missed");
        blend.IndependentBlendEnable=FALSE; blend.RenderTarget[0].RenderTargetWriteMask=1; setBlend();
        Check(depth::Classify(c.Get(),identity)==depth::Reject::ColorWrites,"non-independent MRT write mask missed");
        blend.RenderTarget[0].RenderTargetWriteMask=0; blend.AlphaToCoverageEnable=TRUE; setBlend();
        Check(depth::Classify(c.Get(),identity)==depth::Reject::AlphaToCoverage,"alpha-to-coverage accepted");
        c->OMSetBlendState(nullptr,nullptr,~0u); c->OMSetRenderTargets(0,nullptr,ds.Get());
        D3D11_BUFFER_DESC soDesc{}; soDesc.ByteWidth=64; soDesc.BindFlags=D3D11_BIND_STREAM_OUTPUT;
        ComPtr<ID3D11Buffer> so; HR(d->CreateBuffer(&soDesc,nullptr,&so)); auto* soptr=so.Get(); UINT offset=0;
        c->SOSetTargets(1,&soptr,&offset); Check(depth::Classify(c.Get(),identity)==depth::Reject::SideEffects,"SO side effect accepted");
        c->SOSetTargets(0,nullptr,nullptr);
        D3D11_TEXTURE2D_DESC ud=td; ud.Format=DXGI_FORMAT_R32_UINT; ud.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Texture2D> ut; ComPtr<ID3D11UnorderedAccessView> uv;
        HR(d->CreateTexture2D(&ud,nullptr,&ut)); HR(d->CreateUnorderedAccessView(ut.Get(),nullptr,&uv)); auto* uptr=uv.Get();
        c->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,ds.Get(),0,1,&uptr,nullptr);
        Check(depth::Classify(c.Get(),identity)==depth::Reject::SideEffects,"UAV side effect accepted");
        uptr=nullptr; c->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,ds.Get(),0,1,&uptr,nullptr);
        ComPtr<ID3D11DeviceContext> deferred; HR(d->CreateDeferredContext(0,&deferred));
        Check(depth::Classify(deferred.Get(),identity)==depth::Reject::Context,"deferred context accepted");
        // No turning a suppressed original draw into a depth contributor:
        // predication remains set during Issue(), unlike private compute work.
        D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE,0}; ComPtr<ID3D11Predicate> pred;
        HR(d->CreatePredicate(&qd,&pred)); c->Begin(pred.Get()); c->End(pred.Get());
        c->ClearDepthStencilView(ds.Get(),clearFlags,1,0); const auto empty=Read(d.Get(),c.Get(),z.Get());
        c->SetPredication(pred.Get(),FALSE);
        afw_probe::NativeSceneDepthClient client; client.enabledFn=Enabled; client.drawFn=Route; client.Refresh(); client.utility=true;
        client.ObserveClear(c.Get(),ds.Get(),31,identity,clearFlags,1);
        Check(client.Try(c.Get(),31,identity,draw),"predicated original call rejected");
        ComPtr<ID3D11Predicate> gotPred; BOOL predicateValue=TRUE; c->GetPredication(&gotPred,&predicateValue);
        Check(gotPred==pred && predicateValue==FALSE,"predication was changed");
        c->SetPredication(nullptr,FALSE); Check(Read(d.Get(),c.Get(),z.Get())==empty,"suppressed depth draw was forced to execute");

        // Exercise the actual public D3D draw observer's BEFORE -> original ->
        // AFTER path. The replacement must not issue the ordinary draw again.
        // Only one format needs hook installation (one-shot process lifetime).
        if(format==DXGI_FORMAT_R24G8_TYPELESS) {
            gameRaster=full.Get(); gameCount=0;
            const D3D11_RECT leftEye{0,0,19,19};
            c->ClearDepthStencilView(ds.Get(),clearFlags,1,0);
            c->RSSetState(clipped.Get()); c->RSSetScissorRects(1,&leftEye);
            scene(.5f);
            observerClient=&client; observerIdentity=identity;
            Check(afw_probe::DrawObserver::Attach(c.Get(),After),"draw observer attach failed");
            afw_probe::DrawObserver::SetBeforeCallback(Before);
            const auto b=beforeCalls,a=afterCalls;
            c->DrawIndexedInstanced(3,2,1,0,0);
            Check(beforeCalls==b+1 && afterCalls==a+1,"native routing recursed or lost post-draw callback");
            auto routed=Read(d.Get(),c.Get(),z.Get());
            c->RSSetState(full.Get()); c->OMSetRenderTargets(0,nullptr,ref.Get());
            c->ClearDepthStencilView(ref.Get(),clearFlags,1,0);
            afw_probe::DrawObserver::SetBeforeCallback(nullptr);
            c->DrawIndexedInstanced(3,2,1,0,0);
            Check(routed==Read(d.Get(),c.Get(),reference.Get()),"observer routed depth incorrectly");
            c->OMSetRenderTargets(1,&rt,ds.Get()); c->OMSetDepthStencilState(nullptr,0);
            c->PSSetShader(ps.Get(),nullptr,0);
            c->RSSetState(clipped.Get()); c->RSSetScissorRects(1,&leftEye);
            c->ClearDepthStencilView(ds.Get(),clearFlags,1,0); c->ClearRenderTargetView(rtv.Get(),sentinel);
            const auto b2=beforeCalls,a2=afterCalls;
            afw_probe::DrawObserver::SetBeforeCallback(Before);
            c->DrawIndexedInstanced(3,2,1,0,0); // Writable MRT: ordinary one-eye draw.
            Check(beforeCalls==b2+1 && afterCalls==a2+1,"fallback draw recursed or was omitted");
            const auto fallback=Read(d.Get(),c.Get(),color.Get());
            bool leftChanged=false;
            for(unsigned y=0;y<19;++y) for(unsigned x=0;x<38;++x) {
                if(x>=19) Check(fallback[y*38+x]==beforeColor[y*38+x],"color exception leaked into skipped eye");
                else leftChanged|=fallback[y*38+x]!=beforeColor[y*38+x];
            }
            Check(leftChanged,"ordinary color draw was swallowed by rejection");
            afw_probe::DrawObserver::Detach();
            observerClient=nullptr;
        }
    }
    depth::RequestV1 invalid;
    Check(!depth::Valid(invalid),"empty request accepted"); invalid.mainDepthIdentity=1; invalid.draw=[](void*){};
    Check(depth::Valid(invalid),"valid request rejected"); invalid.reserved=1; Check(!depth::Valid(invalid),"future flags accepted");
    invalid.reserved=0; invalid.version=2; Check(!depth::Valid(invalid),"future version accepted");
    RunDepthTrialTests(d.Get(),c.Get());
    c->ClearState(); c->Flush();
    if(queue) for(UINT64 i=0;i<queue->GetNumStoredMessages();++i) {
        SIZE_T n=0; queue->GetMessage(i,nullptr,&n); std::vector<char> bytes(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data()); HR(queue->GetMessage(i,m,&n));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING) { std::cerr<<m->pDescription<<'\n'; Check(false,"debug layer warning/error"); }
    }
    std::cout<<"PASS native scene depth: "<<checks<<" checks, "<<pixelChecks<<" exact depth pixels, "<<issued<<" original draw callbacks; "
        <<(hardware?"hardware":"WARP")<<(debug?" debug":"")<<'\n';
    return 0;
} catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1; }
