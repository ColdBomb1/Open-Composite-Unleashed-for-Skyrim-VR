#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>

namespace afw_finished_present {
struct Crop {uint32_t x=0,y=0,width=0,height=0,canvasWidth=0,canvasHeight=0;};
// A completed partner must exist before either physical eye is released to XR.
// Its color already includes world/player reconstruction and same-eye UI.
// Only an encoded-byte copy follows: no filtering or postprocessing.
class Pair {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> color_;
    ID3D11DeviceContext* context_=nullptr;
    uint64_t generation_=0;
    uint32_t sequence_=0,sourceEye_=2,submitted_=0;
    Crop crop_;
    bool begun_=false;
public:
    void Reset(){color_.Reset();context_=nullptr;generation_=0;sourceEye_=2;submitted_=0;begun_=false;}
    bool Begin(ID3D11DeviceContext* context,uint32_t sequence,uint64_t generation,unsigned sourceEye){
        Reset();
        if(!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!generation||sourceEye>1||sourceEye!=(sequence&1u))return false;
        context_=context;sequence_=sequence;generation_=generation;sourceEye_=sourceEye;begun_=true;return true;
    }
    bool Publish(ID3D11Texture2D* color,const Crop& crop){
        if(!begun_||color_||submitted_||!color||crop.width<2||crop.height<2||
            uint64_t(crop.x)+crop.width>crop.canvasWidth||uint64_t(crop.y)+crop.height>crop.canvasHeight)return false;
        Microsoft::WRL::ComPtr<ID3D11Device> a,b;color->GetDevice(&a);context_->GetDevice(&b);
        D3D11_TEXTURE2D_DESC d{};color->GetDesc(&d);
        if(a!=b||d.Width!=crop.width||d.Height!=crop.height||d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||
            d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||d.Usage!=D3D11_USAGE_DEFAULT)return false;
        color_=color;crop_=crop;return true;
    }
    bool Current(ID3D11DeviceContext* context,uint32_t sequence,uint64_t generation)const{
        return color_&&context==context_&&sequence==sequence_&&generation==generation_;
    }
    bool Wants(ID3D11DeviceContext* context,uint32_t sequence,uint64_t generation,unsigned eye)const{
        return Current(context,sequence,generation)&&eye<2&&eye==(sourceEye_^1u)&&submitted_==(eye?1u:0u);
    }
    bool CopyPartner(ID3D11DeviceContext* context,uint32_t sequence,uint64_t generation,unsigned eye,
        ID3D11Texture2D* destination,DXGI_FORMAT declaration){
        if(!Wants(context,sequence,generation,eye)||!destination||destination==color_.Get())return false;
        if(declaration!=DXGI_FORMAT_R8G8B8A8_UNORM&&declaration!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)return false;
        D3D11_TEXTURE2D_DESC d{};destination->GetDesc(&d);
        if(d.Width!=crop_.canvasWidth||d.Height!=crop_.canvasHeight||d.MipLevels!=1||d.ArraySize!=1||
            d.SampleDesc.Count!=1||d.Usage!=D3D11_USAGE_DEFAULT||
            (d.Format!=declaration&&d.Format!=DXGI_FORMAT_R8G8B8A8_TYPELESS))return false;
        Microsoft::WRL::ComPtr<ID3D11Device> a,b;destination->GetDevice(&a);context->GetDevice(&b);if(a!=b)return false;
        const D3D11_BOX box{0,0,0,crop_.width,crop_.height,1};
        context->CopySubresourceRegion(destination,0,crop_.x,crop_.y,0,color_.Get(),0,&box);return true;
    }
    bool Submitted(ID3D11DeviceContext* context,uint32_t sequence,uint64_t generation,unsigned eye){
        if(!Current(context,sequence,generation)||eye>1||submitted_!=(eye?1u:0u))return false;
        submitted_|=1u<<eye;return true;
    }
    bool Complete()const{return color_&&submitted_==3;}
    unsigned SourceEye()const{return sourceEye_;}
    const Crop& Rect()const{return crop_;}
};
}
