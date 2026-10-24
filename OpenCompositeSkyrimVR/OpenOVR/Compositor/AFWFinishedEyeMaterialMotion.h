#pragma once
#include "AFWFinishedEyeWorld.h"

namespace afw_finished_material {
template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
using afw_finished_world::Plane;
using afw_finished_world::Bytecode;
struct Parameters {std::array<float,16> oldToNow{};uint32_t width=0,height=0,fieldWidth=0,fieldHeight=0;};
static_assert(sizeof(Parameters)==80);
struct Inputs {ID3D11ShaderResourceView *oldDepth,*oldColor,*oldPlayer,*oldWater,*nowDepth,*nowColor,*nowPlayer,*nowWater;};
// Optional low-resolution correspondence field. No native partner, CPU image
// processing, runtime compilation, allocation, or readback in Execute.
class Motion {
    Ptr<ID3D11Device> device_;Ptr<ID3D11DeviceContext1> context_;Ptr<ID3DDeviceContextState> state_;
    Ptr<ID3D11ComputeShader> shader_;Ptr<ID3D11Buffer> constants_;Ptr<ID3D11SamplerState> sampler_;
    Plane field_;UINT width_=0,height_=0;bool valid_=false,cooperative_=false;
    bool View(ID3D11ShaderResourceView* v,DXGI_FORMAT a,DXGI_FORMAT b=DXGI_FORMAT_UNKNOWN)const{
        if(!v)return false;Ptr<ID3D11Device> d;v->GetDevice(&d);if(d!=device_)return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};v->GetDesc(&sd);Ptr<ID3D11Resource> r;v->GetResource(&r);Ptr<ID3D11Texture2D> t;
        if(FAILED(r.As(&t))||t==field_.texture)return false;D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
        return (sd.Format==a||sd.Format==b)&&sd.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D&&sd.Texture2D.MostDetailedMip==0&&sd.Texture2D.MipLevels==1&&
            td.Width==width_&&td.Height==height_&&td.ArraySize==1&&td.MipLevels==1&&td.SampleDesc.Count==1;
    }
public:
    bool Prepare(ID3D11Device* d,const Bytecode& code,UINT w,UINT h,bool cooperative=false){
        *this=Motion{};if(!d||!code.data||!code.size||w<2||h<2||w>16384||h>16384)return false;
        device_=d;width_=w;height_=h;cooperative_=cooperative;Ptr<ID3D11DeviceContext> c;d->GetImmediateContext(&c);Ptr<ID3D11Device1> d1;
        if(FAILED(c.As(&context_))||FAILED(device_.As(&d1)))return false;auto level=d->GetFeatureLevel();
        if(FAILED(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_))||
            FAILED(d->CreateComputeShader(code.data,code.size,nullptr,&shader_)))return false;
        D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(Parameters);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(d->CreateBuffer(&b,nullptr,&constants_)))return false;
        D3D11_SAMPLER_DESC s{};s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;s.MaxLOD=D3D11_FLOAT32_MAX;
        if(FAILED(d->CreateSamplerState(&s,&sampler_)))return false;
        D3D11_TEXTURE2D_DESC t{};t.Width=(w+15)/16;t.Height=(h+15)/16;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;t.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(d->CreateTexture2D(&t,nullptr,&field_.texture))&&SUCCEEDED(d->CreateShaderResourceView(field_.texture.Get(),nullptr,&field_.srv))&&
            SUCCEEDED(d->CreateUnorderedAccessView(field_.texture.Get(),nullptr,&field_.uav));
    }
    bool Execute(const std::array<float,16>& transform,const Inputs& in){
        valid_=false;if(!shader_)return false;for(float f:transform)if(!std::isfinite(f))return false;
        for(auto* v:{in.oldDepth,in.nowDepth})if(!View(v,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R24_UNORM_X8_TYPELESS))return false;
        for(auto* v:{in.oldColor,in.nowColor,in.oldWater,in.nowWater})if(!View(v,DXGI_FORMAT_R8G8B8A8_UNORM))return false;
        for(auto* v:{in.oldPlayer,in.nowPlayer})if(!View(v,DXGI_FORMAT_R8_UINT))return false;
        Parameters p{transform,width_,height_,(width_+15)/16,(height_+15)/16};Ptr<ID3DDeviceContextState> prior;context_->SwapDeviceContextState(state_.Get(),&prior);
        context_->UpdateSubresource(constants_.Get(),0,nullptr,&p,0,0);context_->CSSetConstantBuffers(0,1,constants_.GetAddressOf());
        ID3D11ShaderResourceView* views[]{in.oldDepth,in.oldColor,in.oldPlayer,in.oldWater,in.nowDepth,in.nowColor,in.nowPlayer,in.nowWater};
        context_->CSSetShaderResources(0,8,views);context_->CSSetSamplers(0,1,sampler_.GetAddressOf());context_->CSSetUnorderedAccessViews(0,1,field_.uav.GetAddressOf(),nullptr);
        context_->CSSetShader(shader_.Get(),nullptr,0);
        context_->Dispatch(cooperative_?p.fieldWidth:(p.fieldWidth+7)/8,cooperative_?p.fieldHeight:(p.fieldHeight+7)/8,1);
        context_->ClearState();context_->SwapDeviceContextState(prior.Get(),nullptr);valid_=true;return true;
    }
    ID3D11ShaderResourceView* View()const{return valid_?field_.srv.Get():nullptr;}
    ID3D11Texture2D* Texture()const{return valid_?field_.texture.Get():nullptr;}
};
}
