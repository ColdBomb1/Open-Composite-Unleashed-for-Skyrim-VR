#pragma once
#include "AFWCopyLedger.h"
#include "AFWRenderDetail.h"
#include <type_traits>
#include <string>
#include <d3dcompiler.h>

// Passive V85 context for small direct draws. These are candidates, NOT a
// fullscreen classification. Shared resource IDs join the copy/compute ledger.
// No Map, reflection, GPU commands, state changes or log IO during capture.
namespace afw_post_draw {
using Microsoft::WRL::ComPtr;
using Method=uint32_t(*)();
inline thread_local Method method=nullptr;
inline constexpr GUID UsageId={0x71596785,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x85}};
struct Usage {std::array<uint32_t,4> reads{};uint32_t samplers=0,known=0,otherWrites=0;};
// Creation-time metadata, including shaders loaded from disk cache. Only
// declared PS slots are inventoried; stale, unused material slots must not
// create spurious dependencies or exhaust the shared resource catalog.
inline void TagUsage(ID3D11PixelShader* shader,const void* code,SIZE_T bytes){
    if(!shader||!code||!bytes)return;
    ComPtr<ID3D11ShaderReflection> reflection;Usage usage;
    if(FAILED(D3DReflect(code,bytes,IID_PPV_ARGS(&reflection))))return;
    D3D11_SHADER_DESC desc{};if(FAILED(reflection->GetDesc(&desc)))return;
    for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};
        if(FAILED(reflection->GetResourceBindingDesc(i,&b)))return;
        if(b.Type==D3D_SIT_CBUFFER)continue;
        if(b.Type==D3D_SIT_SAMPLER){if(b.BindPoint>=16||b.BindCount>16-b.BindPoint)return;for(UINT n=0;n<b.BindCount;++n)usage.samplers|=1u<<(b.BindPoint+n);}
        else if(b.Type==D3D_SIT_TEXTURE||b.Type==D3D_SIT_STRUCTURED||b.Type==D3D_SIT_BYTEADDRESS||b.Type==D3D_SIT_TBUFFER){
            if(b.BindPoint>=128||b.BindCount>128-b.BindPoint)return;
            for(UINT n=0;n<b.BindCount;++n){auto slot=b.BindPoint+n;usage.reads[slot/32]|=1u<<(slot%32);}
        }else ++usage.otherWrites; // UAV/counter bindings need another contract.
    }
    usage.known=1;shader->SetPrivateData(UsageId,sizeof(usage),&usage);
}
inline Usage ReadUsage(ID3D11PixelShader* shader){
    Usage u;UINT bytes=sizeof(u);if(!shader||FAILED(shader->GetPrivateData(UsageId,&bytes,&u))||bytes!=sizeof(u))return {};return u;
}
struct View {
    uint32_t resource=0,format=0,dimension=0,flags=0;
    std::array<uint32_t,6> range{};
};
struct State {
    uint32_t draw=0,method=0,topology=0,viewportCount=0,scissorCount=0,stencilRef=0,sampleMask=0;
    std::array<D3D11_VIEWPORT,16> viewports{};
    std::array<D3D11_RECT,16> scissors{};
    D3D11_RASTERIZER_DESC raster{};
    D3D11_DEPTH_STENCIL_DESC depth{};
    D3D11_BLEND_DESC blend{};
    std::array<float,4> blendFactor{};
    std::array<View,128> reads{};
    std::array<View,8> colors{};
    View depthView{};
    std::array<D3D11_SAMPLER_DESC,16> samplers{};
    uint32_t samplerMask=0;
    Usage usage{};
};
struct Row {State state{};uint64_t hash=0,calls=0;};
struct Frame {uint32_t sequence=0,eye=2,events=0;};
struct Event {uint32_t frame=0,ordinal=0,stage=0,id=0,state=0;};
class Catalog {
    static constexpr uint32_t StateCapacity=1024,FrameCapacity=128,EventCapacity=32768;
    std::array<Row,StateCapacity> rows_{};
    std::array<Frame,FrameCapacity> frames_{};
    std::array<Event,EventCapacity> events_{};
    uint32_t states_=0,framesUsed_=0,eventsUsed_=0,frame_=0,ordinal_=0,lastState_=0;
    uint64_t calls_=0,failures_=0;
    afw_copy_ledger::Catalog& resources_;
    template<class V,class D> View ReadView(V* v,D desc,size_t offset,uint32_t flags=0){
        View out;if(!v)return out;
        v->GetDesc(&desc);ComPtr<ID3D11Resource> r;v->GetResource(&r);
        out.resource=resources_.ResourceId(r.Get());if(!out.resource)++failures_;
        out.format=desc.Format;out.dimension=desc.ViewDimension;out.flags=flags;
        if constexpr(std::is_same_v<D,D3D11_DEPTH_STENCIL_VIEW_DESC>)out.flags=desc.Flags;
        if(sizeof(desc)-offset>sizeof(out.range)){++failures_;return out;}
        std::memcpy(out.range.data(),reinterpret_cast<const char*>(&desc)+offset,sizeof(desc)-offset);return out;
    }
public:
    explicit Catalog(afw_copy_ledger::Catalog& resources):resources_(resources){}
    static bool Eligible(uint32_t kind,UINT count){return kind<4&&count>0&&count<=6;}
    void BeginFrame(){
        frame_=0;ordinal_=0;lastState_=0;
        if(framesUsed_==FrameCapacity){++failures_;return;}
        frame_=++framesUsed_;
    }
    void BindFrame(uint32_t sequence,uint32_t eye){
        if(!frame_||!sequence||eye>1||frames_[frame_-1].sequence){++failures_;return;}
        frames_[frame_-1].sequence=sequence;frames_[frame_-1].eye=eye;
    }
    void EndFrame(){if(frame_&&!frames_[frame_-1].sequence)++failures_;frame_=0;lastState_=0;}
    // Called immediately before the corresponding GameDraws marker. Reset even
    // for large/indirect draws so they can never inherit a prior small draw.
    void Capture(ID3D11DeviceContext* c,uint32_t draw,uint32_t kind,UINT count){
        lastState_=0;
        if(!Eligible(kind,count))return;
        ++calls_;if(!c||!draw){++failures_;return;}
        State s{};s.draw=draw;s.method=method?method():0;
        ComPtr<ID3D11PixelShader> ps;c->PSGetShader(&ps,nullptr,nullptr);s.usage=ReadUsage(ps.Get());
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);s.topology=topology;
        s.viewportCount=UINT(s.viewports.size());c->RSGetViewports(&s.viewportCount,s.viewports.data());
        s.scissorCount=UINT(s.scissors.size());c->RSGetScissorRects(&s.scissorCount,s.scissors.data());
        ComPtr<ID3D11RasterizerState> rs;c->RSGetState(&rs);
        if(rs)rs->GetDesc(&s.raster);else {s.raster.FillMode=D3D11_FILL_SOLID;s.raster.CullMode=D3D11_CULL_BACK;s.raster.DepthClipEnable=TRUE;}
        ComPtr<ID3D11DepthStencilState> ds;c->OMGetDepthStencilState(&ds,&s.stencilRef);
        if(ds)ds->GetDesc(&s.depth);else {s.depth.DepthEnable=TRUE;s.depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;s.depth.DepthFunc=D3D11_COMPARISON_LESS;
            s.depth.StencilReadMask=s.depth.StencilWriteMask=255;s.depth.FrontFace=s.depth.BackFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_COMPARISON_ALWAYS};}
        ComPtr<ID3D11BlendState> bs;c->OMGetBlendState(&bs,s.blendFactor.data(),&s.sampleMask);
        if(bs)bs->GetDesc(&s.blend);else for(auto& t:s.blend.RenderTarget){t.SrcBlend=t.SrcBlendAlpha=D3D11_BLEND_ONE;t.DestBlend=t.DestBlendAlpha=D3D11_BLEND_ZERO;t.BlendOp=t.BlendOpAlpha=D3D11_BLEND_OP_ADD;t.RenderTargetWriteMask=15;}
        std::array<ID3D11RenderTargetView*,8> rt{};ComPtr<ID3D11DepthStencilView> dv;
        c->OMGetRenderTargets(UINT(rt.size()),rt.data(),&dv);
        for(size_t i=0;i<rt.size();++i)if(rt[i]){ComPtr<ID3D11RenderTargetView> v;v.Attach(rt[i]);s.colors[i]=ReadView(v.Get(),D3D11_RENDER_TARGET_VIEW_DESC{},offsetof(D3D11_RENDER_TARGET_VIEW_DESC,Buffer));}
        s.depthView=ReadView(dv.Get(),D3D11_DEPTH_STENCIL_VIEW_DESC{},offsetof(D3D11_DEPTH_STENCIL_VIEW_DESC,Texture1D));
        std::array<ID3D11ShaderResourceView*,128> srv{};c->PSGetShaderResources(0,UINT(srv.size()),srv.data());
        for(size_t i=0;i<srv.size();++i)if(srv[i]){ComPtr<ID3D11ShaderResourceView> v;v.Attach(srv[i]);if(!s.usage.known||(s.usage.reads[i/32]&(1u<<(i%32))))s.reads[i]=ReadView(v.Get(),D3D11_SHADER_RESOURCE_VIEW_DESC{},offsetof(D3D11_SHADER_RESOURCE_VIEW_DESC,Buffer));}
        std::array<ID3D11SamplerState*,16> samplers{};c->PSGetSamplers(0,UINT(samplers.size()),samplers.data());
        for(size_t i=0;i<samplers.size();++i)if(samplers[i]){ComPtr<ID3D11SamplerState> v;v.Attach(samplers[i]);if(!s.usage.known||(s.usage.samplers&(1u<<i))){v->GetDesc(&s.samplers[i]);s.samplerMask|=1u<<i;}}
        uint64_t hash=14695981039346656037ull;for(size_t i=0;i<sizeof(s);++i){hash^=reinterpret_cast<const uint8_t*>(&s)[i];hash*=1099511628211ull;}
        // Hash accelerates lookup; exact initialized state bytes decide equality.
        for(uint32_t i=0;i<states_;++i)if(rows_[i].hash==hash&&!std::memcmp(&rows_[i].state,&s,sizeof(s))){++rows_[i].calls;lastState_=i+1;return;}
        if(states_==StateCapacity){++failures_;return;}
        rows_[states_]={s,hash,1};lastState_=++states_;
    }
    // Order is a filtered event stream, not a whole-frame liveness proof.
    // Ordinal gaps include other draws and markers. Compute IDs/bindings describe
    // the requested dispatch before any existing accepted substitution.
    void Mark(afw_runtime::Stage stage,uint32_t id){
        const auto ordinal=++ordinal_;
        const bool draw=stage==afw_runtime::GameDraws;
        if(draw&&!lastState_)return;
        if(!draw&&stage!=afw_runtime::GameTransfers&&stage!=afw_runtime::GameDeferred&&stage!=afw_runtime::GameBurley&&stage!=afw_runtime::GameShadowRaymarch&&stage!=afw_runtime::GameOtherCompute)return;
        if(!frame_||eventsUsed_==EventCapacity){++failures_;return;}
        events_[eventsUsed_++]={frame_,ordinal,uint32_t(stage),id,draw?lastState_:0};++frames_[frame_-1].events;
    }
    template<class S,class F,class E>void Emit(S state,F frame,E event)const{
        for(uint32_t i=0;i<states_;++i)state(i+1,rows_[i]);
        for(uint32_t i=0;i<framesUsed_;++i)frame(i+1,frames_[i]);
        for(uint32_t i=0;i<eventsUsed_;++i)event(i+1,events_[i]);
    }
    uint64_t Failures()const{return failures_;}uint64_t Calls()const{return calls_;}
    uint32_t States()const{return states_;}uint32_t Frames()const{return framesUsed_;}uint32_t Events()const{return eventsUsed_;}
};
inline Catalog catalog(afw_copy_ledger::catalog);
template<class T>std::string Words(const T& value){
    static_assert(sizeof(T)%sizeof(uint32_t)==0);
    std::array<uint32_t,sizeof(T)/sizeof(uint32_t)> words{};std::memcpy(words.data(),&value,sizeof(value));
    std::string out;for(auto x:words){if(!out.empty())out+=',';out+=std::to_string(x);}return out;
}
// Logging is deferred until the comparison is complete, outside timed frames.
template<class Log>void EmitReport(Log log){
    catalog.Emit([&](uint32_t id,const Row& r){const auto& s=r.state;
        log("AFW PostState V85 id={} draw={} method={} observed={} topology={} viewports={} scissors={} stencilRef={} sampleMask={} samplerMask={} raster={} depth={} blend={} factor={} usage={}",
            id,s.draw,s.method,r.calls,s.topology,s.viewportCount,s.scissorCount,s.stencilRef,s.sampleMask,s.samplerMask,Words(s.raster),Words(s.depth),Words(s.blend),Words(s.blendFactor),Words(s.usage));
        for(uint32_t i=0;i<s.viewportCount;++i)log("AFW PostViewport V85 state={} slot={} words={}",id,i,Words(s.viewports[i]));
        for(uint32_t i=0;i<s.scissorCount;++i)log("AFW PostScissor V85 state={} slot={} words={}",id,i,Words(s.scissors[i]));
        auto binding=[&](uint32_t kind,uint32_t slot,const View& v){if(v.resource)log("AFW PostBinding V85 state={} kind={} slot={} resource={} format={} dimension={} flags={} range={}",id,kind,slot,v.resource,v.format,v.dimension,v.flags,Words(v.range));};
        for(uint32_t i=0;i<s.reads.size();++i)binding(0,i,s.reads[i]);
        for(uint32_t i=0;i<s.colors.size();++i)binding(1,i,s.colors[i]);binding(2,0,s.depthView);
        for(uint32_t i=0;i<s.samplers.size();++i)if(s.samplerMask&(1u<<i))log("AFW PostSampler V85 state={} slot={} words={}",id,i,Words(s.samplers[i]));
    },[&](uint32_t id,const Frame& f){log("AFW PostFrame V85 id={} seq={} eye={} events={}",id,f.sequence,f.eye,f.events);},
    [&](uint32_t id,const Event& e){log("AFW PostEvent V85 id={} frame={} ordinal={} stage={} key={} state={}",id,e.frame,e.ordinal,e.stage,e.id,e.state);});
    log("AFW PostLedger V85 states={} frames={} events={} calls={} failures={} complete=1",catalog.States(),catalog.Frames(),catalog.Events(),catalog.Calls(),catalog.Failures());
}
}
