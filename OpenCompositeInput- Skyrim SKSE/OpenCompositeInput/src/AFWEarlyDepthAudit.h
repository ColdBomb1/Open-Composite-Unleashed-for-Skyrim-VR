#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <d3d11.h>
#include <wrl/client.h>

namespace afw_engine {
inline constexpr GUID DepthShaderId={0x9ff608d3,0x904c,0x49a3,{0x81,0xf5,0x0c,0x4d,0x73,0x8a,0x42,0x53}};
struct DepthShaderFingerprint {uint64_t hash=0,bytes=0;};
// Capture a compact identity at creation, including disk-cache creations. No
// bytecode retention, shader reflection, or file IO on the render thread.
inline void TagDepthShader(ID3D11DeviceChild* shader,const void* data,SIZE_T size){
    if(!shader||!data||!size)return;
    DepthShaderFingerprint id{14695981039346656037ull,uint64_t(size)};
    for(SIZE_T i=0;i<size;++i){id.hash^=static_cast<const uint8_t*>(data)[i];id.hash*=1099511628211ull;}
    shader->SetPrivateData(DepthShaderId,sizeof(id),&id);
}
inline DepthShaderFingerprint ReadDepthShader(ID3D11DeviceChild* shader){
    DepthShaderFingerprint id;UINT bytes=sizeof(id);
    if(!shader||FAILED(shader->GetPrivateData(DepthShaderId,&bytes,&id))||bytes!=sizeof(id))return {};
    return id;
}
// Read-only sampled audit. Classification is evidence, never permission to
// suppress a draw. In particular Utility also draws shared shadow maps.
class EarlyDepthAudit {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
public:
    struct Key {
        uint64_t vs=0,ps=0,vsBytes=0,psBytes=0,resource=0;
        uint32_t technique=0,flags=0,utility=0,main=0,colors=0,kind=0;
        uint32_t width=0,height=0,array=0,samples=0,format=0,view=0;
        uint32_t depth=0,write=0,comparison=0,stencil=0,geometryShader=0,vsBound=0,psBound=0;
        bool operator==(const Key&)const=default;
    };
    struct Row {Key key;uint32_t indexed=0,instanced=0,other=0;};
    std::array<Row,96> rows{};
    uint32_t count=0,draws=0,overflow=0;
    void Record(ID3D11DeviceContext* context,uint32_t technique,uint32_t flags,bool utility,bool main,uint32_t kind){
        if(!context){++overflow;return;}
        Key k;k.technique=utility?technique:0;k.flags=utility?flags:0;k.utility=utility;k.main=main;k.kind=kind;
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11GeometryShader> gs;
        context->VSGetShader(&vs,nullptr,nullptr);context->PSGetShader(&ps,nullptr,nullptr);context->GSGetShader(&gs,nullptr,nullptr);
        auto v=ReadDepthShader(vs.Get()),p=ReadDepthShader(ps.Get());
        k.vsBound=bool(vs);k.psBound=bool(ps);
        k.vs=v.hash;k.vsBytes=v.bytes;k.ps=p.hash;k.psBytes=p.bytes;k.geometryShader=bool(gs);
        std::array<ID3D11RenderTargetView*,8> colors{};Ptr<ID3D11DepthStencilView> dsv;
        context->OMGetRenderTargets(UINT(colors.size()),colors.data(),&dsv);
        for(auto color:colors)if(color){++k.colors;color->Release();}
        if(dsv){
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};dsv->GetDesc(&vd);k.format=vd.Format;k.view=vd.ViewDimension;
            Ptr<ID3D11Resource> resource;dsv->GetResource(&resource);k.resource=reinterpret_cast<uintptr_t>(resource.Get());
            Ptr<ID3D11Texture2D> texture;
            if(SUCCEEDED(resource.As(&texture))){D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);k.width=d.Width;k.height=d.Height;k.array=d.ArraySize;k.samples=d.SampleDesc.Count;}
        }
        Ptr<ID3D11DepthStencilState> state;UINT ref=0;context->OMGetDepthStencilState(&state,&ref);
        D3D11_DEPTH_STENCIL_DESC desc{};
        if(state)state->GetDesc(&desc);
        else {desc.DepthEnable=TRUE;desc.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;desc.DepthFunc=D3D11_COMPARISON_LESS;}
        k.depth=desc.DepthEnable;k.write=desc.DepthWriteMask;k.comparison=desc.DepthFunc;k.stencil=desc.StencilEnable;
        ++draws;
        uint32_t slot=0;while(slot<count&&!(rows[slot].key==k))++slot;
        if(slot==rows.size()){++overflow;return;}
        if(slot==count){rows[slot].key=k;++count;}
        if(kind==0)++rows[slot].indexed;else if(kind==2)++rows[slot].instanced;else ++rows[slot].other;
    }
};
}
