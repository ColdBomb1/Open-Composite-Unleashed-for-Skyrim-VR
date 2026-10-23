#pragma once
#include "AFWEarlyDepthAudit.h"
#include <algorithm>
#include <cmath>

namespace afw_engine {
// Read-only census of issued world draws. It never authorizes suppression.
// Capture only on separate diagnostic frames; no Map, query, or shader
// reflection in Record. Indirect argument counts stay explicitly unknown.
class WorldWorkAudit {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    static uint64_t Hash(const void* data,size_t size){
        uint64_t h=14695981039346656037ull;
        for(size_t i=0;i<size;++i){h^=static_cast<const uint8_t*>(data)[i];h*=1099511628211ull;}return h;
    }
public:
    static constexpr size_t Capacity=2048;
    struct Key {
        uint64_t vs=0,ps=0,vsBytes=0,psBytes=0,target=0,depthTarget=0,targets=0,viewports=0,scissors=0;
        uint32_t kind=0,stereo=0,scene=0,qualified=0,mono=0,utility=0,technique=0;
        uint32_t vsBound=0,psBound=0,gs=0,colors=0,width=0,height=0,format=0,samples=0,mip=0,view=0;
        uint32_t depth=0,write=0,comparison=0,stencil=0,blend=0,writeMasks=0;
        uint32_t viewportCount=0,scissorCount=0,scissorEnabled=0,topology=0;
        float viewportX=0,viewportY=0,viewportWidth=0,viewportHeight=0;
        bool operator==(const Key&)const=default;
    };
    struct Row {Key key;uint64_t draws=0,indexWork=0,vertexWork=0,unknown=0,smallDraws=0;uint32_t first=0,last=0;};
    std::array<Row,Capacity> rows{};
    uint32_t count=0,draws=0,overflow=0,unknownShaders=0;
    void Reset(){count=draws=overflow=unknownShaders=0;} // inactive rows overwritten on reuse
    void Add(const Key& key,uint32_t elements,uint32_t instances){
        const auto ordinal=++draws;
        if((key.vsBound&&!key.vs)||(key.psBound&&!key.ps))++unknownShaders;
        uint32_t i=0;while(i<count&&!(rows[i].key==key))++i;
        if(i==Capacity){++overflow;return;}
        if(i==count){rows[i]={};rows[i].key=key;rows[i].first=ordinal;++count;}
        auto& r=rows[i];++r.draws;r.last=ordinal;
        if(key.kind>=4){++r.unknown;return;}
        const uint64_t work=uint64_t(elements)*instances;
        if(key.kind==0||key.kind==2)r.indexWork+=work;else r.vertexWork+=work;
        if(elements>0&&elements<=6)++r.smallDraws; // small primitive count is NOT proof of fullscreen work
    }
    void Record(ID3D11DeviceContext* c,uint32_t kind,uint32_t elements,uint32_t instances,
        bool stereo,bool scene,bool qualified,bool mono,bool utility,uint32_t technique){
        if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||kind>5){++overflow;return;}
        Key k;k.kind=kind;k.stereo=stereo;k.scene=scene;k.qualified=qualified;k.mono=mono;
        k.utility=utility;k.technique=utility?technique:0;
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11GeometryShader> gs;
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);
        const auto v=ReadDepthShader(vs.Get()),p=ReadDepthShader(ps.Get());
        k.vs=v.hash;k.ps=p.hash;k.vsBytes=v.bytes;k.psBytes=p.bytes;k.vsBound=bool(vs);k.psBound=bool(ps);k.gs=bool(gs);
        std::array<ID3D11RenderTargetView*,8> targets{};Ptr<ID3D11DepthStencilView> dsv;
        c->OMGetRenderTargets(UINT(targets.size()),targets.data(),&dsv);
        // View identity distinguishes array slices/mips even when resources match.
        k.targets=Hash(targets.data(),sizeof(targets));
        for(uint32_t i=0;i<targets.size();++i)if(auto* rtv=targets[i]){
            k.colors|=1u<<i;
            if(i==0){
                Ptr<ID3D11Resource> resource;rtv->GetResource(&resource);k.target=reinterpret_cast<uintptr_t>(resource.Get());
                D3D11_RENDER_TARGET_VIEW_DESC view{};rtv->GetDesc(&view);k.format=view.Format;k.view=view.ViewDimension;
                k.mip=view.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D?view.Texture2D.MipSlice:0;
                Ptr<ID3D11Texture2D> tex;if(SUCCEEDED(resource.As(&tex))){D3D11_TEXTURE2D_DESC d{};tex->GetDesc(&d);
                    k.width=(std::max)(1u,d.Width>>k.mip);k.height=(std::max)(1u,d.Height>>k.mip);k.samples=d.SampleDesc.Count;}
            }
            rtv->Release();
        }
        if(dsv){Ptr<ID3D11Resource> r;dsv->GetResource(&r);k.depthTarget=reinterpret_cast<uintptr_t>(r.Get());}
        Ptr<ID3D11DepthStencilState> ds;UINT ref=0;c->OMGetDepthStencilState(&ds,&ref);D3D11_DEPTH_STENCIL_DESC dd{};
        if(ds)ds->GetDesc(&dd);else{dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_LESS;}
        k.depth=dd.DepthEnable;k.write=dd.DepthWriteMask;k.comparison=dd.DepthFunc;k.stencil=dd.StencilEnable;
        Ptr<ID3D11BlendState> bs;c->OMGetBlendState(&bs,nullptr,nullptr);D3D11_BLEND_DESC bd{};
        if(bs)bs->GetDesc(&bd);else for(auto& rt:bd.RenderTarget)rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        for(uint32_t i=0;i<8;++i)if(k.colors&(1u<<i)){const auto& rt=bd.RenderTarget[bd.IndependentBlendEnable?i:0];
            k.writeMasks|=uint32_t(rt.RenderTargetWriteMask)<<(4*i);if(rt.BlendEnable)k.blend|=1u<<i;}
        std::array<D3D11_VIEWPORT,16> vp{};UINT n=UINT(vp.size());c->RSGetViewports(&n,vp.data());k.viewportCount=n;
        if(n>vp.size()){++overflow;return;}k.viewports=Hash(vp.data(),n*sizeof(vp[0]));
        if(n){k.viewportX=vp[0].TopLeftX;k.viewportY=vp[0].TopLeftY;k.viewportWidth=vp[0].Width;k.viewportHeight=vp[0].Height;
            if(!std::isfinite(k.viewportX)||!std::isfinite(k.viewportY)||!std::isfinite(k.viewportWidth)||!std::isfinite(k.viewportHeight)){++overflow;return;}}
        std::array<D3D11_RECT,16> sc{};n=UINT(sc.size());c->RSGetScissorRects(&n,sc.data());k.scissorCount=n;
        if(n>sc.size()){++overflow;return;}k.scissors=Hash(sc.data(),n*sizeof(sc[0]));
        Ptr<ID3D11RasterizerState> rs;c->RSGetState(&rs);if(rs){D3D11_RASTERIZER_DESC rd{};rs->GetDesc(&rd);k.scissorEnabled=rd.ScissorEnable;}
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);k.topology=topology;
        Add(k,elements,instances);
    }
};
}
