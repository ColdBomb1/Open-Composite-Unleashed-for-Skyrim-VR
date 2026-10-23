#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Only the reviewed reflection passes use this lease. Their one-eye images
// have physical boundaries where native packed inputs had a partner eye.
// Keep filtering/LOD, but clamp at those boundaries. No native draw sees it.
class ReflectionSampling {
    Ptr<ID3D11DeviceContext> context_;
    bool compute_=false,prepared_=false;
    UINT count_=0;
    std::array<Ptr<ID3D11SamplerState>,4> original_,owned_;
public:
    JSON description=JSON::array();
    ReflectionSampling()=default;
    ReflectionSampling(const ReflectionSampling&)=delete;
    ~ReflectionSampling(){End();}
    bool Prepare(ID3D11DeviceContext* c,bool compute,UINT count){
        if(context_||!count||count>4)return false;
        compute_=compute;count_=count;prepared_=false;description=JSON::array();
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(UINT i=0;i<count_;++i){
            if(compute)c->CSGetSamplers(i,1,&original_[i]);else c->PSGetSamplers(i,1,&original_[i]);
            // D3D11 PSSetSamplers/CSSetSamplers specify this state for NULL:
            // https://learn.microsoft.com/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-cssetsamplers
            D3D11_SAMPLER_DESC d{};
            d.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            d.AddressU=d.AddressV=d.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
            d.MaxAnisotropy=1;d.ComparisonFunc=D3D11_COMPARISON_NEVER;
            for(auto& v:d.BorderColor)v=1;
            d.MinLOD=-FLT_MAX;d.MaxLOD=FLT_MAX;
            if(original_[i])original_[i]->GetDesc(&d);
            const bool changed=d.AddressU!=D3D11_TEXTURE_ADDRESS_CLAMP||d.AddressV!=D3D11_TEXTURE_ADDRESS_CLAMP;
            description.push_back({{"slot",i},{"defaultState",!original_[i]},
                {"filter",unsigned(d.Filter)},{"address",{unsigned(d.AddressU),unsigned(d.AddressV),unsigned(d.AddressW)}},
                {"anisotropy",d.MaxAnisotropy},{"lod",{d.MipLODBias,d.MinLOD,d.MaxLOD}},
                {"boundaryAdjusted",changed}});
            // Standard point/linear or anisotropic Sample/ SampleLevel only.
            // Comparison and min/max reduction modes need separate shaders.
            if((unsigned(d.Filter)&~0x15u)&&d.Filter!=D3D11_FILTER_ANISOTROPIC)return false;
            if(d.AddressU<1||d.AddressU>5||d.AddressV<1||d.AddressV>5||
                !std::isfinite(d.MipLODBias)||!std::isfinite(d.MinLOD)||!std::isfinite(d.MaxLOD)||
                d.MinLOD>d.MaxLOD)return false;
            if(changed||!original_[i]){
                d.AddressU=d.AddressV=D3D11_TEXTURE_ADDRESS_CLAMP;
                if(FAILED(device->CreateSamplerState(&d,&owned_[i])))return false;
            }else owned_[i]=original_[i];
        }
        prepared_=true;return true;
    }
    bool Begin(ID3D11DeviceContext* c){
        if(context_||!prepared_)return false;
        context_=c;
        std::array<ID3D11SamplerState*,4> raw{};for(UINT i=0;i<count_;++i)raw[i]=owned_[i].Get();
        if(compute_)c->CSSetSamplers(0,count_,raw.data());else c->PSSetSamplers(0,count_,raw.data());
        return true;
    }
    void End(){
        if(!context_)return;
        std::array<ID3D11SamplerState*,4> raw{};for(UINT i=0;i<count_;++i)raw[i]=original_[i].Get();
        if(compute_)context_->CSSetSamplers(0,count_,raw.data());else context_->PSSetSamplers(0,count_,raw.data());
        context_.Reset();
    }
};
}
