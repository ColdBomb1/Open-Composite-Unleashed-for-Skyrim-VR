#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <cstring>
#include <vector>
#include "AFWGpuWorkObserver.h"

namespace afw_geometry {
// Retain deformation results while the ORIGINAL draw runs. No additional draw,
// source material replay, Map, GPU readback, or per-frame buffer allocation.
// The caller owns frame/scene/player classification and consumes before Begin.
class Stream {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Shader {std::vector<unsigned char> signature;Ptr<ID3D11GeometryShader> stream;bool rasterize=true;};
    static inline constexpr GUID StreamShaderKey{0x73c83025,0x35ce,0x481a,{0xb4,0x93,0xc1,0x10,0xa2,0x96,0x01,0x02}};
    static inline constexpr GUID NoRasterShaderKey{0x73c83025,0x35ce,0x481a,{0xb4,0x93,0xc1,0x10,0xa2,0x96,0x01,0x03}};
    std::array<Shader,64> shaders_{};
    unsigned shaderCount_=0;
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11Buffer> buffer_;
    UINT capacity_=0,used_=0,draws_=0;
    bool bound_=false;
    static void Require(bool valid,const char* why){if(!valid)throw std::runtime_error(why);}
    static void HR(HRESULT hr,const char* why){Require(SUCCEEDED(hr),why);}
public:
    static constexpr UINT Stride=32,DefaultCapacity=524288;
    static bool Cached(ID3D11VertexShader* shader){if(!shader)return false;Ptr<ID3D11GeometryShader> cached;UINT size=sizeof(ID3D11GeometryShader*);
        return SUCCEEDED(shader->GetPrivateData(StreamShaderKey,&size,cached.GetAddressOf()))&&bool(cached);}
    ~Stream(){EndDraw();}
    void Begin(ID3D11DeviceContext* context,UINT capacity=DefaultCapacity){
        Require(!bound_&&context&&context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE,"stream_frame_context");
        Require(capacity&&capacity<=DefaultCapacity,"stream_capacity");
        Ptr<ID3D11Device> device;context->GetDevice(&device);
        Require(!device_||device_==device,"stream_device_changed");
        Require(!context_||context_.Get()==context,"stream_context_changed");
        if(!buffer_){D3D11_BUFFER_DESC d{};d.ByteWidth=capacity*Stride;
            d.BindFlags=D3D11_BIND_STREAM_OUTPUT|D3D11_BIND_VERTEX_BUFFER;
            HR(device->CreateBuffer(&d,nullptr,&buffer_),"stream_buffer");capacity_=capacity;device_=device;context_=context;}
        Require(capacity==capacity_,"stream_capacity_changed");used_=draws_=0;
    }
    UINT BeginDraw(ID3D11VertexShader* original,const void* code,SIZE_T bytes,UINT count,UINT instances,bool rasterize=true){
        Require(buffer_&&!bound_&&original,"stream_draw_state");
        Require(count&&count%3==0&&instances&&instances<=2,"stream_draw_layout");
        const uint64_t vertices=uint64_t(count)*instances;
        Require(vertices<=capacity_-used_,"stream_frame_budget");
        auto* c=context_.Get();D3D11_PRIMITIVE_TOPOLOGY topology;c->IAGetPrimitiveTopology(&topology);
        Require(topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,"stream_topology");
        Ptr<ID3D11VertexShader> current;UINT classes=0;c->VSGetShader(&current,nullptr,&classes);
        Require(current.Get()==original&&!classes,"stream_vertex_identity_or_linkage");
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        Require(!gs&&!hs&&!ds,"stream_existing_geometry_stage");
        Ptr<ID3D11Predicate> predicate;BOOL predicateValue;c->GetPredication(&predicate,&predicateValue);
        Require(!predicate,"stream_predication");
        ID3D11Buffer* targets[4]{};c->SOGetTargets(4,targets);bool occupied=false;
        for(auto* target:targets)if(target){occupied=true;target->Release();}
        Require(!occupied,"stream_existing_output");
        Ptr<ID3D11GeometryShader> cached;UINT cachedSize=sizeof(ID3D11GeometryShader*);
        const auto& key=rasterize?StreamShaderKey:NoRasterShaderKey;
        const auto found=original->GetPrivateData(key,&cachedSize,cached.GetAddressOf());
        if(FAILED(found)||!cached){
            Require(code&&bytes,"stream_shader_metadata");
            Ptr<ID3DBlob> signature;HR(D3DGetOutputSignatureBlob(code,bytes,&signature),"stream_output_signature");
            const auto* data=static_cast<const unsigned char*>(signature->GetBufferPointer());const auto size=signature->GetBufferSize();
            unsigned index=0;for(;index<shaderCount_;++index)if(shaders_[index].rasterize==rasterize&&shaders_[index].signature.size()==size&&!memcmp(shaders_[index].signature.data(),data,size))break;
            if(index==shaderCount_){
            Require(index<shaders_.size(),"stream_shader_budget");
            Ptr<ID3D11ShaderReflection> reflection;HR(D3DReflect(code,bytes,IID_PPV_ARGS(&reflection)),"stream_reflection");
            D3D11_SHADER_DESC desc{};HR(reflection->GetDesc(&desc),"stream_signature");unsigned positions=0;
            for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};HR(reflection->GetOutputParameterDesc(i,&p),"stream_output");
                if(!strcmp(p.SemanticName,"POSITION")&&(p.SemanticIndex==1||p.SemanticIndex==2)){
                    Require(p.Mask==15&&p.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32,"stream_position_format");positions|=1u<<(p.SemanticIndex-1);}}
            Require(positions==3,"stream_animated_positions_missing");
            const D3D11_SO_DECLARATION_ENTRY so[]{{0,"POSITION",1,0,4,0},{0,"POSITION",2,0,4,0}};const UINT stride=Stride;
            Ptr<ID3D11GeometryShader> shader;
            // Stream zero still rasterizes with the full original VS signature.
            // The original pixel shader, constants and render targets stay bound.
            HR(device_->CreateGeometryShaderWithStreamOutput(code,bytes,so,2,&stride,1,rasterize?0:D3D11_SO_NO_RASTERIZED_STREAM,nullptr,&shader),"stream_shader_creation");
            shaders_[index]={{data,data+size},shader,rasterize};++shaderCount_;
            }
            cached=shaders_[index].stream;
            // D3D may create distinct VS objects with the same output contract.
            // Cache by exact signature; object-owned lookup avoids retaining
            // every recreated original shader or reflecting on each draw.
            HR(original->SetPrivateDataInterface(key,cached.Get()),"stream_shader_cache");
        }
        const UINT start=used_,offset=start*Stride;
        c->GSSetShader(cached.Get(),nullptr,0);c->SOSetTargets(1,buffer_.GetAddressOf(),&offset);
        afw_gpu_replay::KnownStreamTargets(c,1,buffer_.GetAddressOf(),&offset);
        used_+=UINT(vertices);++draws_;bound_=true;return start;
    }
    void EndDraw()noexcept{
        if(!bound_)return;
        context_->SOSetTargets(0,nullptr,nullptr);context_->GSSetShader(nullptr,nullptr,0);bound_=false;
        afw_gpu_replay::KnownStreamTargets(context_.Get(),0,nullptr,nullptr);
    }
    ID3D11Buffer* Vertices()const{return buffer_.Get();}
    UINT Count()const{return used_;}
    UINT Draws()const{return draws_;}
    UINT Shaders()const{return shaderCount_;}
    bool Bound()const{return bound_;}
};
}
