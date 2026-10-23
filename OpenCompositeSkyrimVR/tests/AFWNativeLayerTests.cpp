#include "AFWNativeLayerComposite.h"
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using namespace afw_native_layer;
namespace {
void Require(bool v, const char* why) { if (!v) throw std::runtime_error(why); }
void HR(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("D3D HRESULT " + std::to_string(uint32_t(hr))); }
unsigned contractCases=0, gpuCases=0, pixelChecks=0;
FrameKey Key() {
    FrameKey k;
    k.epoch=4; k.frame=102; k.previousFrame=101; k.view=11; k.previousView=10; k.pipeline=3;
    k.width=19; k.height=13; k.eye=0; k.origin=Origin::TopLeft;
    k.depth=Depth::DeviceZeroToOne; k.motion=Motion::PreviousMinusCurrentUnjitteredEyeUV;
    k.color=Color::Linear; k.jitterX=.125f; k.jitterY=-.25f;
    k.previousJitterX=-.25f; k.previousJitterY=.125f;
    return k;
}
Metadata Ready(const FrameKey& k) {
    return {k,Status::Ready,Stage::ShadedPreTemporal,Visibility::CurrentTargetScene,Content::OpaquePlayer,true};
}
void ContractTests() {
    const auto k=Key();
    auto expect=[&](const FrameKey& target, const Metadata& m, Rejection why) {
        Require(Validate(target,m)==why,"contract accepted incompatible data / wrong rejection"); ++contractCases;
    };
    expect(k,Ready(k),Rejection::None);
    auto badKey=[&](auto edit) {
        auto changed=k; edit(changed);
        expect(k,Ready(changed),Rejection::FrameContract);
        if (!Valid(changed)) expect(changed,Ready(changed),Rejection::FrameContract);
    };
    badKey([](auto& v){v.epoch=0;}); badKey([](auto& v){++v.epoch;});
    badKey([](auto& v){--v.frame;}); badKey([](auto& v){++v.frame;});
    badKey([](auto& v){--v.previousFrame;}); badKey([](auto& v){v.previousFrame=0;});
    badKey([](auto& v){++v.view;}); badKey([](auto& v){v.view=0;});
    badKey([](auto& v){++v.previousView;}); badKey([](auto& v){v.previousView=0;});
    badKey([](auto& v){++v.pipeline;}); badKey([](auto& v){v.pipeline=0;});
    badKey([](auto& v){v.eye=1;}); badKey([](auto& v){v.eye=2;});
    badKey([](auto& v){++v.width;}); badKey([](auto& v){v.width=0;});
    badKey([](auto& v){++v.height;}); badKey([](auto& v){v.height=16385;});
    badKey([](auto& v){v.origin=Origin::BottomLeft;}); badKey([](auto& v){v.origin=Origin::Unknown;});
    badKey([](auto& v){v.depth=Depth::DeviceOneToZero;}); badKey([](auto& v){v.depth=Depth::Unknown;});
    badKey([](auto& v){v.motion=Motion::Unknown;}); badKey([](auto& v){v.color=Color::GammaEncoded;});
    badKey([](auto& v){v.color=Color::Unknown;}); badKey([](auto& v){v.jitterX+=.125f;});
    badKey([](auto& v){v.jitterY+=.125f;}); badKey([](auto& v){v.previousJitterX+=.125f;});
    badKey([](auto& v){v.previousJitterY+=.125f;}); badKey([](auto& v){v.preExposure=2;});
    badKey([](auto& v){v.preExposure=0;}); badKey([](auto& v){v.preExposure=std::numeric_limits<float>::infinity();});
    badKey([](auto& v){v.jitterY=std::numeric_limits<float>::quiet_NaN();});
    badKey([](auto& v){v.previousJitterX=std::numeric_limits<float>::infinity();});
    auto metadata=[&](auto edit, Rejection r) {auto m=Ready(k); edit(m); expect(k,m,r);};
    metadata([](auto& m){m.status=Status::ReadyEmpty;},Rejection::None);
    metadata([](auto& m){m.status=Status::Unavailable;},Rejection::LayerUnavailable);
    metadata([](auto& m){m.status=Status::Partial;},Rejection::LayerUnavailable);
    metadata([](auto& m){m.stage=Stage::RawMaterialMRT;},Rejection::UnfinishedShading);
    metadata([](auto& m){m.stage=Stage::PostTemporal;},Rejection::UnfinishedShading);
    metadata([](auto& m){m.visibility=Visibility::PlayerSelfOnly;},Rejection::UnresolvedSceneVisibility);
    metadata([](auto& m){m.content=Content::TransparentOrHUD;},Rejection::UnsupportedContent);
    metadata([](auto& m){m.motionEndpointsVerified=false;},Rejection::UnverifiedMotion);
    // First/reset history needs a separate explicit initialization path. Two
    // identical but invalid keys must not accidentally satisfy equality checks.
    metadata([](auto& m){m.status=static_cast<Status>(99);},Rejection::LayerUnavailable);
}

struct Surface {
    Ptr<ID3D11Texture2D> texture;
    Ptr<ID3D11ShaderResourceView> view;
    std::vector<uint8_t> bytes;
    uint32_t bpp=0, width=0, height=0;
};
uint32_t Bytes(DXGI_FORMAT f) {
    switch(f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
    case DXGI_FORMAT_R32G32_FLOAT: case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8;
    case DXGI_FORMAT_R8_UINT: return 1;
    default: return 4;
    }
}
Surface Make(ID3D11Device* d, uint32_t w, uint32_t h, DXGI_FORMAT format) {
    Surface s; s.bpp=Bytes(format); s.width=w; s.height=h; s.bytes.resize(size_t(w)*h*s.bpp);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=format; desc.Usage=D3D11_USAGE_DEFAULT;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    HR(d->CreateTexture2D(&desc,nullptr,&s.texture)); HR(d->CreateShaderResourceView(s.texture.Get(),nullptr,&s.view));
    return s;
}
void Upload(ID3D11DeviceContext* c, Surface& s) {
    c->UpdateSubresource(s.texture.Get(),0,nullptr,s.bytes.data(),s.width*s.bpp,0);
}
template<class T> void Store(Surface& s, size_t p, const T& v) {
    Require(sizeof(v)==s.bpp,"bad fixture pixel size"); memcpy(s.bytes.data()+p*s.bpp,&v,sizeof(v));
}
std::vector<uint8_t> Read(ID3D11Device* d, ID3D11DeviceContext* c, ID3D11Texture2D* t, uint32_t bpp) {
    D3D11_TEXTURE2D_DESC desc{}; t->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=desc.MiscFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging; HR(d->CreateTexture2D(&desc,nullptr,&staging)); c->CopyResource(staging.Get(),t);
    D3D11_MAPPED_SUBRESOURCE m{}; HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));
    std::vector<uint8_t> bytes(size_t(desc.Width)*desc.Height*bpp);
    for(uint32_t y=0;y<desc.Height;++y) memcpy(bytes.data()+size_t(y)*desc.Width*bpp,
        static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,size_t(desc.Width)*bpp);
    c->Unmap(staging.Get(),0); return bytes;
}
using Surfaces=std::array<Surface,4>;
PlaneSet Views(const Surfaces& s) {return {{s[0].view.Get(),s[1].view.Get(),s[2].view.Get(),s[3].view.Get()}};}

void NoDebugErrors(ID3D11Device* d) {
    Ptr<ID3D11InfoQueue> queue; if (FAILED(d->QueryInterface(IID_PPV_ARGS(&queue)))) return;
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i) {
        SIZE_T n=0; HR(queue->GetMessage(i,nullptr,&n)); std::vector<uint8_t> bytes(n);
        auto* msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data()); HR(queue->GetMessage(i,msg,&n));
        if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING) throw std::runtime_error(msg->pDescription);
    }
}

// Dirty the immediate context (including base color as an OM output). Execute
// must restore these bindings rather than leaking a private compute stage.
struct StateSentinel {
    Ptr<ID3D11RenderTargetView> rtv;
    Ptr<ID3D11Buffer> cb;
    Ptr<ID3D11ComputeShader> shader;
    Ptr<ID3D11UnorderedAccessView> uav;
    Ptr<ID3D11Texture2D> scratch;
    Ptr<ID3D11SamplerState> sampler;
    Ptr<ID3D11RasterizerState> rasterizer;
    Ptr<ID3D11Predicate> predicate;
    ID3D11ShaderResourceView* srv=nullptr;
    StateSentinel(ID3D11Device* d, ID3D11DeviceContext* c, const Surfaces& base) {
        HR(d->CreateRenderTargetView(base[0].texture.Get(),nullptr,&rtv)); auto* r=rtv.Get(); c->OMSetRenderTargets(1,&r,nullptr);
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth=16; bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        HR(d->CreateBuffer(&bd,nullptr,&cb)); auto* b=cb.Get(); c->CSSetConstantBuffers(0,1,&b); c->VSSetConstantBuffers(5,1,&b);
        const char* text="RWTexture2D<uint> outTex:register(u0); [numthreads(1,1,1)] void Main(){outTex[uint2(0,0)]=7;}";
        Ptr<ID3DBlob> code; HR(D3DCompile(text,strlen(text),nullptr,nullptr,nullptr,"Main","cs_5_0",0,0,&code,nullptr));
        HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader)); c->CSSetShader(shader.Get(),nullptr,0);
        D3D11_TEXTURE2D_DESC td{}; td.Width=td.Height=td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R32_UINT; td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        HR(d->CreateTexture2D(&td,nullptr,&scratch)); HR(d->CreateUnorderedAccessView(scratch.Get(),nullptr,&uav));
        auto* u=uav.Get(); c->CSSetUnorderedAccessViews(0,1,&u,nullptr);
        srv=base[1].view.Get(); c->CSSetShaderResources(0,1,&srv); c->PSSetShaderResources(7,1,&srv);
        D3D11_SAMPLER_DESC sd{}; sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD=D3D11_FLOAT32_MAX;
        HR(d->CreateSamplerState(&sd,&sampler)); auto* s=sampler.Get(); c->CSSetSamplers(0,1,&s);
        D3D11_RASTERIZER_DESC rd{}; rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.ScissorEnable=TRUE;
        HR(d->CreateRasterizerState(&rd,&rasterizer)); c->RSSetState(rasterizer.Get());
        const D3D11_RECT rect{2,3,9,10}; c->RSSetScissorRects(1,&rect);
        const D3D11_VIEWPORT vp{1,2,17,11,.1f,.9f}; c->RSSetViewports(1,&vp);
        // No geometry between begin/end => occlusion predicate is false.
        D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0}; HR(d->CreatePredicate(&q,&predicate));
        c->Begin(predicate.Get()); c->End(predicate.Get()); c->SetPredication(predicate.Get(),FALSE);
    }
    void Verify(ID3D11DeviceContext* c) {
        Ptr<ID3D11RenderTargetView> r; c->OMGetRenderTargets(1,&r,nullptr); Require(r==rtv,"OM binding leaked");
        Ptr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);Require(cs==shader,"CS leaked");
        Ptr<ID3D11UnorderedAccessView> u;c->CSGetUnorderedAccessViews(0,1,&u);Require(u==uav,"UAV leaked");
        Ptr<ID3D11Buffer> b;c->CSGetConstantBuffers(0,1,&b);Require(b==cb,"CS CB leaked");
        b.Reset();c->VSGetConstantBuffers(5,1,&b);Require(b==cb,"VS CB leaked");
        Ptr<ID3D11ShaderResourceView> v;c->CSGetShaderResources(0,1,&v);Require(v.Get()==srv,"CS SRV leaked");
        v.Reset();c->PSGetShaderResources(7,1,&v);Require(v.Get()==srv,"PS SRV leaked");
        Ptr<ID3D11SamplerState> s;c->CSGetSamplers(0,1,&s);Require(s==sampler,"sampler leaked");
        Ptr<ID3D11RasterizerState> rs;c->RSGetState(&rs);Require(rs==rasterizer,"rasterizer leaked");
        UINT n=1;D3D11_RECT rect{};c->RSGetScissorRects(&n,&rect);
        Require(n==1&&rect.left==2&&rect.top==3&&rect.right==9&&rect.bottom==10,"scissor leaked");
        n=1;D3D11_VIEWPORT vp{};c->RSGetViewports(&n,&vp);
        Require(n==1&&vp.TopLeftX==1&&vp.Width==17&&vp.MinDepth==.1f,"viewport leaked");
        Ptr<ID3D11Predicate> p;BOOL value{};c->GetPredication(&p,&value);
        Require(p==predicate&&value==FALSE,"predication leaked");
    }
};

void GpuTests(ID3D11Device* d, ID3D11DeviceContext* c) {
    Composite composite; HR(composite.Initialize(d));
    const auto initialKey=Key(); const auto w=initialKey.width,h=initialKey.height;
    const size_t count=size_t(w)*h;
    // RGBA32F/RG32F precision fixture, plus actual RGBA8/RG16F output types.
    for(bool compact : {false,true}) {
        const auto cf=compact?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R32G32B32A32_FLOAT;
        const auto mf=compact?DXGI_FORMAT_R16G16_FLOAT:DXGI_FORMAT_R32G32_FLOAT;
        Surfaces base{Make(d,w,h,cf),Make(d,w,h,DXGI_FORMAT_R32_FLOAT),Make(d,w,h,mf),Make(d,w,h,DXGI_FORMAT_R32_UINT)};
        Surfaces player{Make(d,w,h,cf),Make(d,w,h,DXGI_FORMAT_R32_FLOAT),Make(d,w,h,mf),Make(d,w,h,DXGI_FORMAT_R8_UINT)};
        for(uint32_t eye=0;eye<2;++eye) for(bool flip : {false,true}) for(bool reversed : {false,true})
        for(unsigned phase=0;phase<4;++phase) {
            auto key=initialKey;key.eye=eye;key.frame+=phase;key.previousFrame+=phase;
            key.view+=phase;key.previousView+=phase;key.origin=flip?Origin::BottomLeft:Origin::TopLeft;
            key.depth=reversed?Depth::DeviceOneToZero:Depth::DeviceZeroToOne;
            key.color=compact?Color::GammaEncoded:Color::Linear;
            // Native target moves 3px at onset, keeps moving, then stops. There
            // is no velocity threshold in the selector. Base MVs intentionally
            // differ, so copying color alone fails these assertions.
            const int offset=phase==0?0:(phase==1?3:5);
            for(uint32_t y=0;y<h;++y) for(uint32_t x=0;x<w;++x) {
                size_t p=y*w+x;
                const uint32_t yy=flip?h-1-y:y;
                bool visible=int(x)>=3+offset&&int(x)<8+offset&&yy>=2&&yy<11;
                if(yy==5 && int(x)==5+offset) visible=false; // 1px hole / world occlusion in resolved coverage
                if(yy==1 && int(x)==4+offset) visible=true; // 1px fingertip must survive
                player[3].bytes[p]=visible?1:0;
                // Include explicit historical-player/HUD provenance outside
                // new coverage: composite must not pretend to remove ghosts/UI.
                Store(base[3],p,uint32_t(x==1?Owner::HistoricalPlayer:(y==12?Owner::HUD:Owner::World)));
                const float bz=reversed?.15f:.85f, pz=reversed?.8f:.2f;
                Store(base[1],p,bz);Store(player[1],p,pz);
                if(compact) {
                    Store(base[0],p,std::array<uint8_t,4>{uint8_t(x*9),uint8_t(y*13),uint8_t(eye*100),255});
                    Store(player[0],p,std::array<uint8_t,4>{uint8_t(200-x*7),uint8_t(177-y*9),uint8_t(100+eye*100),255});
                    Store(base[2],p,std::array<uint16_t,2>{0x3400,0xb800}); // +.25,-.5
                    Store(player[2],p,std::array<uint16_t,2>{uint16_t(phase==0||phase==3?0:0x3000),0x2c00});
                } else {
                    Store(base[0],p,std::array<float,4>{x*.125f,y*.25f,float(eye),1});
                    Store(player[0],p,std::array<float,4>{3+x*.25f,2+y*.125f,2+float(eye),1});
                    Store(base[2],p,std::array<float,2>{.25f,-.5f});
                    Store(player[2],p,std::array<float,2>{phase==0||phase==3?0.f:.125f,.0625f});
                }
            }
            for(auto& s:base) Upload(c,s);for(auto& s:player) Upload(c,s);
            NativeLayer layer{Ready(key),Views(player)};CompositeResult result;
            StateSentinel sentinel(d,c,base);
            HR(composite.Run(c,key,Views(base),layer,result));sentinel.Verify(c);
            Require(result.queued&&result.key==key,"result not stamped");
            // Clear predicate for readbacks/fixture uploads, not for the tested
            // composition. Test proves it didn't inherit the false predicate.
            c->ClearState();
            std::array<std::vector<uint8_t>,5> output;
            for(size_t i=0;i<5;++i) output[i]=Read(d,c,result.textures[i].Get(),i<3?base[i].bpp:4);
            for(size_t p=0;p<count;++p) {
                bool owned=player[3].bytes[p]==1;
                for(size_t i=0;i<3;++i) if(memcmp(output[i].data()+p*base[i].bpp,
                    (owned?player[i]:base[i]).bytes.data()+p*base[i].bpp,base[i].bpp)!=0) {
                    std::cerr<<"mismatch compact="<<compact<<" eye="<<eye<<" flip="<<flip<<" reversed="<<reversed
                             <<" phase="<<phase<<" pixel="<<p<<" plane="<<i<<" owned="<<owned<<" bytes:";
                    for(size_t b=0;b<base[i].bpp;++b) std::cerr<<' '<<unsigned(output[i][p*base[i].bpp+b])
                        <<'/'<<unsigned((owned?player[i]:base[i]).bytes[p*base[i].bpp+b]);
                    std::cerr<<'\n';throw std::runtime_error("color/depth/MV tuple mismatch or filtering");
                }
                uint32_t owner=0,decision=0,expected=0;
                memcpy(&owner,output[3].data()+p*4,4);memcpy(&decision,output[4].data()+p*4,4);
                memcpy(&expected,base[3].bytes.data()+p*4,4);
                Require(owner==(owned?uint32_t(Owner::NativePlayer):expected),"wrong owner");
                Require(decision==uint32_t(owned?Decision::NativePlayer:Decision::Base),"wrong decision");++pixelChecks;
            }
            for(auto* set:{&base,&player}) for(const auto& s:*set)
                Require(Read(d,c,s.texture.Get(),s.bpp)==s.bytes,"input texture modified");
            ++gpuCases;
        }

        auto key=initialKey;NativeLayer layer{Ready(key),Views(player)};CompositeResult result;
        // Unsupported coverage and corrupt native tuples preserve ALL base
        // fields together and make the reason explicit; never half-replace.
        std::fill(player[3].bytes.begin(),player[3].bytes.end(),1);
        player[3].bytes[0]=2;player[3].bytes[1]=255;player[3].bytes[2]=0;
        Store(player[1],3,std::numeric_limits<float>::quiet_NaN());
        Store(player[1],4,-.1f);Store(player[1],5,1.1f);
        if(compact) Store(player[2],6,std::array<uint16_t,2>{0x7c00,0}); // inf
        else {
            Store(player[2],6,std::array<float,2>{0,std::numeric_limits<float>::infinity()});
            Store(player[0],7,std::array<float,4>{0,0,std::numeric_limits<float>::quiet_NaN(),1});
        }
        for(auto& s:player) Upload(c,s);
        HR(composite.Run(c,key,Views(base),layer,result));
        auto decisions=Read(d,c,result.textures[4].Get(),4);
        for(size_t i=0;i<4;++i) {
            auto actual=Read(d,c,result.textures[i].Get(),base[i].bpp);
            for(size_t p=0;p<(compact?7u:8u);++p)
                Require(memcmp(actual.data()+p*base[i].bpp,base[i].bytes.data()+p*base[i].bpp,base[i].bpp)==0,"bad native pixel partly replaced base");
        }
        for(size_t p=0;p<(compact?7u:8u);++p) {
            uint32_t v=0;memcpy(&v,decisions.data()+p*4,4);
            Require(v==uint32_t(p<2?Decision::InvalidCoverage:(p==2?Decision::Base:Decision::InvalidNativeTuple)),"bad rejection decision");
        }
        ++gpuCases;

        // Empty is a positive producer assertion, not an unavailable/partial
        // capture. Empty input cannot expose stale nonempty native textures.
        layer.metadata.status=Status::ReadyEmpty;layer.planes={};
        HR(composite.Run(c,key,Views(base),layer,result));
        for(size_t i=0;i<4;++i) Require(Read(d,c,result.textures[i].Get(),base[i].bpp)==base[i].bytes,"ReadyEmpty changed base");
        decisions=Read(d,c,result.textures[4].Get(),4);
        for(size_t p=0;p<count;++p) {uint32_t v=0;memcpy(&v,decisions.data()+p*4,4);Require(v==uint32_t(Decision::EmptyLayer),"empty decision");}
        ++gpuCases;

        auto reject=[&](const NativeLayer& bad, const PlaneSet& b) {
            // Seed with an actual previous successful result, then require its
            // removal after failure. No texture handle can imply stale success.
            Require(FAILED(composite.Run(c,key,b,bad,result)),"bad GPU request accepted");
            Require(!result.queued&&std::all_of(result.textures.begin(),result.textures.end(),[](const auto& t){return !t;}),"stale result exposed");
            ++gpuCases;
        };
        auto bad=layer;bad.metadata.status=Status::Partial;reject(bad,Views(base));
        bad={Ready(key),Views(player)};bad.metadata.key.eye=1;reject(bad,Views(base));
        bad={Ready(key),Views(player)};bad.metadata.stage=Stage::RawMaterialMRT;reject(bad,Views(base));
        bad={Ready(key),Views(player)};bad.metadata.visibility=Visibility::PlayerSelfOnly;reject(bad,Views(base));
        bad={Ready(key),Views(player)};bad.metadata.motionEndpointsVerified=false;reject(bad,Views(base));
        bad={Ready(key),Views(player)};bad.planes.views[2]=nullptr;reject(bad,Views(base));
        bad={Ready(key),Views(player)};bad.planes.views[1]=player[3].view.Get();reject(bad,Views(base));
        auto shortSurface=Make(d,w-1,h,cf);bad={Ready(key),Views(player)};bad.planes.views[0]=shortSurface.view.Get();reject(bad,Views(base));
        auto missingBase=Views(base);missingBase.views[3]=nullptr;reject(layer,missingBase);
        Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred));
        Require(FAILED(composite.Run(deferred.Get(),key,Views(base),layer,result)),"deferred input accepted");
        Require(!result.queued,"invalid context exposed result");++gpuCases;
    }
    // Half-float scene color must keep its existing precision without an
    // unnecessary conversion through RGBA8 or filtering of a 1px silhouette.
    auto key=Key();key.width=3;key.height=5;
    Surfaces base{Make(d,3,5,DXGI_FORMAT_R16G16B16A16_FLOAT),Make(d,3,5,DXGI_FORMAT_R32_FLOAT),
        Make(d,3,5,DXGI_FORMAT_R16G16_FLOAT),Make(d,3,5,DXGI_FORMAT_R32_UINT)};
    Surfaces player{Make(d,3,5,DXGI_FORMAT_R16G16B16A16_FLOAT),Make(d,3,5,DXGI_FORMAT_R32_FLOAT),
        Make(d,3,5,DXGI_FORMAT_R16G16_FLOAT),Make(d,3,5,DXGI_FORMAT_R8_UINT)};
    for(size_t p=0;p<15;++p) {
        Store(base[0],p,std::array<uint16_t,4>{0x3800,0x3a00,0x3400,0x3c00});
        Store(player[0],p,std::array<uint16_t,4>{uint16_t(0x3c01+p),0x4000,0x3600,0x3c00});
        Store(base[1],p,.8f);Store(player[1],p,.2f);
        Store(base[2],p,std::array<uint16_t,2>{0x3400,0x3400});Store(player[2],p,std::array<uint16_t,2>{0xb000,0x2c00});
        Store(base[3],p,uint32_t(Owner::World));player[3].bytes[p]=uint8_t(p%3==1);
    }
    for(auto& s:base) Upload(c,s);for(auto& s:player) Upload(c,s);
    NativeLayer layer{Ready(key),Views(player)};CompositeResult result;
    HR(composite.Run(c,key,Views(base),layer,result));
    for(size_t i=0;i<3;++i) {
        auto bytes=Read(d,c,result.textures[i].Get(),base[i].bpp);
        for(size_t p=0;p<15;++p) Require(memcmp(bytes.data()+p*base[i].bpp,
            (player[3].bytes[p]?player[i]:base[i]).bytes.data()+p*base[i].bpp,base[i].bpp)==0,"half-color precision loss");
    }
    ++gpuCases;pixelChecks+=15;
    // A later result is independent, not a recycled texture silently mutating
    // a still-owned prior result. Pooling/lifetime fences are future live work.
    auto prior=result;const auto priorBytes=Read(d,c,prior.textures[0].Get(),base[0].bpp);
    layer.metadata.status=Status::ReadyEmpty;HR(composite.Run(c,key,Views(base),layer,result));
    Require(result.textures[0]!=prior.textures[0],"output reused while externally owned");
    Require(Read(d,c,prior.textures[0].Get(),base[0].bpp)==priorBytes,"prior result mutated");++gpuCases;
    Ptr<ID3D11Device> foreign;Ptr<ID3D11DeviceContext> foreignContext;
    HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&foreign,nullptr,&foreignContext));
    Require(FAILED(composite.Run(foreignContext.Get(),key,Views(base),layer,result)),"foreign context accepted");
    auto foreignSurface=Make(foreign.Get(),3,5,DXGI_FORMAT_R16G16B16A16_FLOAT);
    layer={Ready(key),Views(player)};layer.planes.views[0]=foreignSurface.view.Get();
    Require(FAILED(composite.Run(c,key,Views(base),layer,result))&&!result.queued,"foreign SRV accepted");gpuCases+=2;
    // Disallow automatic SRGB view conversions and other unannounced format
    // changes; producer normalization must be explicit before composite.
    auto srgb=Make(d,3,5,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    layer={Ready(key),Views(player)};layer.planes.views[0]=srgb.view.Get();
    Require(FAILED(composite.Run(c,key,Views(base),layer,result)),"implicit sRGB conversion accepted");++gpuCases;
    Require(FAILED(composite.Initialize(nullptr)),"null initialization accepted");
    layer={Ready(key),Views(player)};
    Require(FAILED(composite.Run(c,key,Views(base),layer,result))&&!result.queued,"failed reinitialization kept old device");++gpuCases;
    NoDebugErrors(d);
}
}

int main(int argc,char** argv) try {
    bool hardware=false,debug=false;
    for(int i=1;i<argc;++i) {
        std::string a=argv[i]; if(a=="--hardware") hardware=true;
        else if(a=="--debug") debug=true; else Require(a=="--warp","unknown argument");
    }
    ContractTests();
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    GpuTests(d.Get(),c.Get());
    std::cout<<"PASS native-layer prototype: contract="<<contractCases<<" GPU="<<gpuCases
             <<" exact pixel tuples="<<pixelChecks<<" device="<<(hardware?"hardware":"WARP")<<" debug="<<debug<<"\n"
             <<"Synthetic shaded layers only. No native-game producer, displayed warp or DLSS quality claim.\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<"FAIL: "<<e.what()<<"\n";return 1;}
