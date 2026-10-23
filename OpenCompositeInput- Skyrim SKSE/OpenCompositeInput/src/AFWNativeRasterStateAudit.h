#pragma once
#include "AFWCompactSceneInputs.h"
#include <d3d11_1.h>

namespace afw_compact_trial {
// Bounded diagnostic only. Compare the complete graphics bindings and actual
// constant-buffer bytes, including D3D11.1 ranges, across a validation lease.
// Pointer identities are meaningful only within this one immediate-context draw.
class NativeRasterStateAudit {
    static uint64_t Id(const void* p){return uint64_t(reinterpret_cast<uintptr_t>(p));}
    template<class T,size_t N> static JSON Ids(std::array<T*,N>& raw){
        JSON out=JSON::array();for(UINT i=0;i<N;++i)if(raw[i]){
            out.push_back({i,Id(raw[i])});raw[i]->Release();}
        return out;
    }
public:
    static JSON Compare(const JSON& a,const JSON& b){
        JSON changed=JSON::array();
        if(a.contains("state")&&b.contains("state")){
            for(auto it=a["state"].begin();it!=a["state"].end();++it)
                if(!b["state"].contains(it.key())||it.value()!=b["state"][it.key()])changed.push_back(it.key());
            for(auto it=b["state"].begin();it!=b["state"].end();++it)
                if(!a["state"].contains(it.key()))changed.push_back(it.key());
        }
        const bool available=a.value("available",false)&&b.value("available",false);
        return {{"available",available},{"identical",available&&changed.empty()},{"differences",changed}};
    }
    static JSON Capture(ID3D11DeviceContext* c){
        JSON state,answer={{"available",false}};if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return answer;
        Ptr<ID3D11Device> device;c->GetDevice(&device);Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        bool good=true;uint64_t copied=0;std::map<ID3D11Buffer*,JSON> hashes;
        auto content=[&](ID3D11Buffer* buffer)->JSON{
            if(!buffer)return nullptr;if(hashes.contains(buffer))return hashes.at(buffer);
            D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);JSON value={{"bytes",d.ByteWidth}};
            if(!d.ByteWidth||d.ByteWidth>512*1024||copied+d.ByteWidth>4*1024*1024){good=false;return value;}
            d.BindFlags=d.MiscFlags=d.StructureByteStride=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            Ptr<ID3D11Buffer> staging;D3D11_MAPPED_SUBRESOURCE m{};
            if(FAILED(device->CreateBuffer(&d,nullptr,&staging))){good=false;return value;}
            c->CopyResource(staging.Get(),buffer);
            if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m))){good=false;return value;}
            Digest digest{};const bool hashed=afw_compact_shader::Hash({static_cast<const uint8_t*>(m.pData),d.ByteWidth},digest);
            c->Unmap(staging.Get(),0);copied+=d.ByteWidth;
            if(!hashed)good=false;else value["sha256"]=afw_compact_shader::Hex(digest);
            hashes[buffer]=value;return value;
        };
        // All slots are intentional: a lease can incorrectly restore an
        // otherwise unused binding, which must not be hidden by reflection.
#define AFW_AUDIT_STAGE(PREFIX,NAME,TYPE) { \
        Ptr<TYPE> shader;std::array<ID3D11ClassInstance*,256> classes{};UINT n=UINT(classes.size()); \
        c->PREFIX##GetShader(&shader,classes.data(),&n);JSON instances=JSON::array(); \
        for(UINT i=0;i<n;++i){instances.push_back(Id(classes[i]));if(classes[i])classes[i]->Release();} \
        state[NAME "Shader"]={{"identity",Id(shader.Get())},{"classes",instances}}; \
        std::array<ID3D11Buffer*,14> buffers{};std::array<UINT,14> first{},count{};count.fill(4096); \
        if(c1)c1->PREFIX##GetConstantBuffers1(0,14,buffers.data(),first.data(),count.data());else c->PREFIX##GetConstantBuffers(0,14,buffers.data()); \
        JSON constants=JSON::array();for(UINT i=0;i<14;++i)if(buffers[i]){ \
            constants.push_back({{"slot",i},{"identity",Id(buffers[i])},{"first",first[i]},{"count",count[i]},{"content",content(buffers[i])}});buffers[i]->Release();} \
        state[NAME "Constants"]=std::move(constants); \
        std::array<ID3D11ShaderResourceView*,128> resources{};c->PREFIX##GetShaderResources(0,128,resources.data());state[NAME "Resources"]=Ids(resources); \
        std::array<ID3D11SamplerState*,16> samplers{};c->PREFIX##GetSamplers(0,16,samplers.data());state[NAME "Samplers"]=Ids(samplers); }
        AFW_AUDIT_STAGE(VS,"vs",ID3D11VertexShader)
        AFW_AUDIT_STAGE(PS,"ps",ID3D11PixelShader)
        AFW_AUDIT_STAGE(GS,"gs",ID3D11GeometryShader)
        AFW_AUDIT_STAGE(HS,"hs",ID3D11HullShader)
        AFW_AUDIT_STAGE(DS,"ds",ID3D11DomainShader)
#undef AFW_AUDIT_STAGE
        Ptr<ID3D11InputLayout> layout;D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetInputLayout(&layout);c->IAGetPrimitiveTopology(&topology);
        state["layout"]=Id(layout.Get());state["topology"]=topology;
        std::array<ID3D11Buffer*,32> vertices{};std::array<UINT,32> strides{},offsets{};c->IAGetVertexBuffers(0,32,vertices.data(),strides.data(),offsets.data());
        state["vertices"]=JSON::array();for(UINT i=0;i<32;++i)if(vertices[i]){
            state["vertices"].push_back({i,Id(vertices[i]),strides[i],offsets[i]});vertices[i]->Release();}
        Ptr<ID3D11Buffer> index;UINT offset=0;DXGI_FORMAT format{};c->IAGetIndexBuffer(&index,&format,&offset);
        state["index"]={Id(index.Get()),unsigned(format),offset};
        std::array<ID3D11RenderTargetView*,8> targets{};Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(8,targets.data(),&depth);
        state["targets"]=Ids(targets);state["depth"]=Id(depth.Get());
        Ptr<ID3D11DepthStencilState> stencil;UINT ref=0;c->OMGetDepthStencilState(&stencil,&ref);state["stencil"]={Id(stencil.Get()),ref};
        Ptr<ID3D11BlendState> blend;std::array<float,4> factor{};UINT mask=0;c->OMGetBlendState(&blend,factor.data(),&mask);
        state["blend"]={{"identity",Id(blend.Get())},{"factor",factor},{"mask",mask}};
        Ptr<ID3D11RasterizerState> raster;c->RSGetState(&raster);state["raster"]=Id(raster.Get());
        std::array<D3D11_VIEWPORT,16> vp{};UINT n=16;c->RSGetViewports(&n,vp.data());state["viewports"]=JSON::array();
        for(UINT i=0;i<n;++i)state["viewports"].push_back({vp[i].TopLeftX,vp[i].TopLeftY,vp[i].Width,vp[i].Height,vp[i].MinDepth,vp[i].MaxDepth});
        std::array<D3D11_RECT,16> sc{};n=16;c->RSGetScissorRects(&n,sc.data());state["scissors"]=JSON::array();
        for(UINT i=0;i<n;++i)state["scissors"].push_back({sc[i].left,sc[i].top,sc[i].right,sc[i].bottom});
        Ptr<ID3D11Predicate> predicate;BOOL condition=FALSE;c->GetPredication(&predicate,&condition);state["predication"]={Id(predicate.Get()),bool(condition)};
        return {{"available",good},{"constantReadbackBytes",copied},{"state",std::move(state)}};
    }
};
}
