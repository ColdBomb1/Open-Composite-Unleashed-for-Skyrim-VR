#pragma once
#include "AFWDeferredEye.h"

namespace afw_burley {
using afw_deferred::Ptr;
using afw_deferred::TextureDesc;
inline constexpr GUID Contract={0x71596742,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x42}};
inline bool Supports(ID3D11ComputeShader* shader){
    UINT size=4;uint32_t version=0;
    return shader&&SUCCEEDED(shader->GetPrivateData(Contract,&size,&version))&&size==4&&version==1;
}
inline bool TagShader(ID3D11ComputeShader* shader,const void* code,SIZE_T size){
    if(!shader||!code)return false;
    Ptr<ID3D11ShaderReflection> r;if(FAILED(D3DReflect(code,size,IID_PPV_ARGS(&r))))return false;
    UINT x=0,y=0,z=0;r->GetThreadGroupSize(&x,&y,&z);if(x!=8||y!=8||z!=1)return false;
    const auto binding=[&](const char* name,D3D_SHADER_INPUT_TYPE type,UINT slot){
        D3D11_SHADER_INPUT_BIND_DESC b{};
        return SUCCEEDED(r->GetResourceBindingDescByName(name,&b))&&b.Type==type&&b.BindPoint==slot&&b.BindCount==1;
    };
    if(!binding("AFWBurleyEyeV1",D3D_SIT_CBUFFER,7)||!binding("PerFrameSSS",D3D_SIT_CBUFFER,1)||
        !binding("SSSRW",D3D_SIT_UAV_RWTYPED,0))return false;
    const char* inputs[]={"ColorTexture","DepthTexture","MaskTexture","AlbedoTexture","NormalTexture"};
    for(UINT i=0;i<5;++i)if(!binding(inputs[i],D3D_SIT_TEXTURE,i))return false;
    D3D11_SHADER_BUFFER_DESC b{};
    if(FAILED(r->GetConstantBufferByName("AFWBurleyEyeV1")->GetDesc(&b))||b.Size!=32)return false;
    if(FAILED(r->GetConstantBufferByName("PerFrameSSS")->GetDesc(&b))||b.Size!=752)return false;
    const uint32_t version=1;return SUCCEEDED(shader->SetPrivateData(Contract,4,&version));
}
// Only Burley MAIN->temporary is eligible. Horizontal/vertical shaders never
// receive this contract, and the original full copy-back remains untouched.
class Router {
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11Buffer> previous_;
    std::array<Ptr<ID3D11Buffer>,3> control_;
    UINT width_=0,height_=0;bool open_=false;
public:
    afw_deferred::Router::Counts counts;
    void ResetCounts(){counts={};}
    bool Begin(ID3D11DeviceContext* c,UINT& x,UINT y,UINT z,uint32_t eye,bool candidate,ID3D11Resource* main){
        if(!c||open_||eye>1||z!=1||!x||!y||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
            (context_&&context_.Get()!=c))return false;
        Ptr<ID3D11ComputeShader> shader;UINT classes=0;c->CSGetShader(&shader,nullptr,&classes);
        if(classes||!Supports(shader.Get()))return false;
        ++counts.tagged;const auto reject=[&](){++counts.rejected;return false;};
        if(!main)return reject();
        Ptr<ID3D11UnorderedAccessView> output;c->CSGetUnorderedAccessViews(0,1,&output);
        if(!output)return reject();
        D3D11_UNORDERED_ACCESS_VIEW_DESC view{};output->GetDesc(&view);
        if(view.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||view.Texture2D.MipSlice)return reject();
        Ptr<ID3D11Resource> target;output->GetResource(&target);
        D3D11_TEXTURE2D_DESC desc{},mainDesc{};
        if(target.Get()==main||!TextureDesc(target.Get(),desc)||!TextureDesc(main,mainDesc)||
            desc.Width!=mainDesc.Width||desc.Height!=mainDesc.Height||desc.Format!=mainDesc.Format||
            !desc.Width||(desc.Width&1)||!desc.Height||x!=(desc.Width+7)/8||y!=(desc.Height+7)/8)return reject();
        for(UINT i=0;i<5;++i){
            Ptr<ID3D11ShaderResourceView> srv;c->CSGetShaderResources(i,1,&srv);if(!srv)return reject();
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};srv->GetDesc(&sv);
            if(sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sv.Texture2D.MostDetailedMip)return reject();
            Ptr<ID3D11Resource> resource;srv->GetResource(&resource);D3D11_TEXTURE2D_DESC input{};
            if((!i&&resource.Get()!=main)||resource==target||!TextureDesc(resource.Get(),input)||
                input.Width!=desc.Width||input.Height!=desc.Height)return reject();
        }
        for(UINT slot:{1u,5u,12u}){
            Ptr<ID3D11Buffer> cb;c->CSGetConstantBuffers(slot,1,&cb);if(!cb)return reject();
            D3D11_BUFFER_DESC b{};cb->GetDesc(&b);
            if(b.ByteWidth<(slot==1?752u:slot==5?512u:1392u))return reject();
        }
        if(width_!=desc.Width||height_!=desc.Height||!control_[0]){
            Ptr<ID3D11Device> device;c->GetDevice(&device);std::array<Ptr<ID3D11Buffer>,3> next;
            for(UINT i=0;i<3;++i){
                afw_deferred::Constants value;value.magic=0x41465742;value.eye=i&1;value.enabled=i<2;
                value.width=desc.Width;value.height=desc.Height;value.groupsX=x;value.groupsY=y;
                D3D11_BUFFER_DESC b{};b.ByteWidth=32;b.Usage=D3D11_USAGE_IMMUTABLE;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA data{&value,0,0};if(FAILED(device->CreateBuffer(&b,&data,&next[i])))return reject();
            }
            control_=std::move(next);width_=desc.Width;height_=desc.Height;
        }
        context_=c;c->CSGetConstantBuffers(7,1,&previous_);auto selected=control_[candidate?eye:2].Get();
        c->CSSetConstantBuffers(7,1,&selected);open_=true;
        ++counts.qualified;counts.nativeGroups+=uint64_t(x)*y;
        if(candidate){x=(x+1)/2;++counts.reduced;}
        counts.issuedGroups+=uint64_t(x)*y;return true;
    }
    void End(){if(!open_)return;auto previous=previous_.Get();context_->CSSetConstantBuffers(7,1,&previous);previous_.Reset();open_=false;}
    bool Open()const noexcept{return open_;}
};
}
