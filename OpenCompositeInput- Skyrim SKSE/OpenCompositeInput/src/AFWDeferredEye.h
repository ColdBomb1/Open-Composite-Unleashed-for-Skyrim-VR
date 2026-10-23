#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>

namespace afw_deferred {
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
inline constexpr GUID Contract={0x71596741,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x41}};
struct Constants {
    uint32_t magic=0x41465741,version=1,eye=0,enabled=0;
    uint32_t width=0,height=0,groupsX=0,groupsY=0;
};
static_assert(sizeof(Constants)==32);
inline bool Supports(ID3D11ComputeShader* shader) {
    UINT bytes=4;uint32_t version=0;
    return shader&&SUCCEEDED(shader->GetPrivateData(Contract,&bytes,&version))&&bytes==4&&version==1;
}
inline bool TagShader(ID3D11ComputeShader* shader,const void* code,SIZE_T size) {
    if(!shader||!code)return false;
    Ptr<ID3D11ShaderReflection> r;
    if(FAILED(D3DReflect(code,size,IID_PPV_ARGS(&r))))return false;
    UINT x=0,y=0,z=0;r->GetThreadGroupSize(&x,&y,&z);
    if(x!=8||y!=8||z!=1)return false;
    const auto binding=[&](const char* name,D3D_SHADER_INPUT_TYPE type,UINT slot){
        D3D11_SHADER_INPUT_BIND_DESC b{};
        return SUCCEEDED(r->GetResourceBindingDescByName(name,&b))&&b.Type==type&&b.BindPoint==slot&&b.BindCount==1;
    };
    if(!binding("AFWDeferredEyeV1",D3D_SIT_CBUFFER,7)||
        !binding("MainRW",D3D_SIT_UAV_RWTYPED,0)||!binding("NormalTAAMaskSpecularMaskRW",D3D_SIT_UAV_RWTYPED,1)||
        !binding("MotionVectorsRW",D3D_SIT_UAV_RWTYPED,2)||!binding("DepthTexture",D3D_SIT_TEXTURE,4))return false;
    D3D11_SHADER_BUFFER_DESC b{};
    if(FAILED(r->GetConstantBufferByName("AFWDeferredEyeV1")->GetDesc(&b))||b.Size!=sizeof(Constants))return false;
    const uint32_t version=1;
    return SUCCEEDED(shader->SetPrivateData(Contract,sizeof(version),&version));
}
inline bool TextureDesc(ID3D11Resource* resource,D3D11_TEXTURE2D_DESC& desc) {
    Ptr<ID3D11Texture2D> texture;
    if(!resource||FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture))))return false;
    texture->GetDesc(&desc);
    return desc.MipLevels==1&&desc.ArraySize==1&&desc.SampleDesc.Count==1;
}
// One scope on the owner render context. No staging, Map, compilation, or
// reflection in Dispatch. Immutable control buffers rebuild only on resize.
class Router {
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11Buffer> previous_;
    std::array<Ptr<ID3D11Buffer>,3> control_;
    UINT width_=0,height_=0;
    bool open_=false;
public:
    struct Counts {uint64_t tagged=0,qualified=0,reduced=0,rejected=0,nativeGroups=0,issuedGroups=0;} counts;
    void ResetCounts(){counts={};}
    bool Open()const{return open_;}
    bool Begin(ID3D11DeviceContext* c,UINT& x,UINT y,UINT z,uint32_t eye,bool candidate,
        ID3D11Resource* expectedMain,ID3D11Resource* expectedMotion) {
        if(!c||open_||eye>1||z!=1||!x||!y||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
            (context_&&context_.Get()!=c))return false;
        Ptr<ID3D11ComputeShader> shader;UINT classes=0;c->CSGetShader(&shader,nullptr,&classes);
        if(classes||!Supports(shader.Get()))return false;
        ++counts.tagged;
        const auto reject=[&](){++counts.rejected;return false;};
        if(!expectedMain||!expectedMotion)return reject();
        std::array<Ptr<ID3D11Resource>,3> resources;
        D3D11_TEXTURE2D_DESC target{};
        for(UINT i=0;i<3;++i){
            Ptr<ID3D11UnorderedAccessView> uav;c->CSGetUnorderedAccessViews(i,1,&uav);
            if(!uav)return reject();
            D3D11_UNORDERED_ACCESS_VIEW_DESC view{};uav->GetDesc(&view);
            if(view.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||view.Texture2D.MipSlice!=0)return reject();
            uav->GetResource(&resources[i]);D3D11_TEXTURE2D_DESC desc{};
            if(!TextureDesc(resources[i].Get(),desc))return reject();
            if(!i)target=desc;
            if(desc.Width!=target.Width||desc.Height!=target.Height)return reject();
        }
        if(resources[0].Get()!=expectedMain||resources[2].Get()!=expectedMotion||
            resources[0]==resources[1]||resources[0]==resources[2]||resources[1]==resources[2]||
            !target.Width||(target.Width&1)||!target.Height||
            x!=(target.Width+7)/8||y!=(target.Height+7)/8)return reject();
        // Required pixel inputs use the same full-resolution domain. The depth
        // may be terrain's resolved copy, so validate its view, not main-DSV identity.
        for(UINT i=0;i<5;++i){
            Ptr<ID3D11ShaderResourceView> srv;c->CSGetShaderResources(i,1,&srv);
            if(!srv)return reject();
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};srv->GetDesc(&view);
            if(view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||view.Texture2D.MostDetailedMip!=0)return reject();
            Ptr<ID3D11Resource> resource;srv->GetResource(&resource);D3D11_TEXTURE2D_DESC desc{};
            if(!TextureDesc(resource.Get(),desc)||desc.Width!=target.Width||desc.Height!=target.Height)return reject();
        }
        for(UINT slot:{5u,12u}){
            Ptr<ID3D11Buffer> cb;c->CSGetConstantBuffers(slot,1,&cb);
            if(!cb)return reject();
            D3D11_BUFFER_DESC desc{};cb->GetDesc(&desc);
            if(desc.ByteWidth<(slot==5?512u:1392u))return reject();
        }
        if(width_!=target.Width||height_!=target.Height||!control_[0]){
            Ptr<ID3D11Device> device;c->GetDevice(&device);
            std::array<Ptr<ID3D11Buffer>,3> next;
            for(UINT i=0;i<3;++i){
                Constants value;value.eye=i&1;value.enabled=i<2;
                value.width=target.Width;value.height=target.Height;value.groupsX=x;value.groupsY=y;
                D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(value);desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA data{&value,0,0};
                if(FAILED(device->CreateBuffer(&desc,&data,&next[i])))return reject();
            }
            control_=std::move(next);width_=target.Width;height_=target.Height;
        }
        context_=c;c->CSGetConstantBuffers(7,1,&previous_);
        auto selected=control_[candidate?eye:2].Get();c->CSSetConstantBuffers(7,1,&selected);open_=true;
        ++counts.qualified;counts.nativeGroups+=uint64_t(x)*y;
        if(candidate){x=(x+1)/2;++counts.reduced;}
        counts.issuedGroups+=uint64_t(x)*y;
        return true;
    }
    void End(){
        if(!open_)return;
        auto previous=previous_.Get();context_->CSSetConstantBuffers(7,1,&previous);
        previous_.Reset();open_=false;
    }
};
}
