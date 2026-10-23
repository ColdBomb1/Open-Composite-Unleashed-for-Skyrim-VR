#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>

namespace afw_render_only {
enum class Mode : uint32_t { Native, Blank, Solid };
inline const char* Name(Mode m){return m==Mode::Native?"ordinary_native":m==Mode::Blank?"render_only_blank":"render_only_solid";}
// Balanced complete-pair experiment. Selection for the next frame is armed
// only after the current pair has finished; menus do not consume the budget.
class Schedule {
    uint32_t frames_=0,last_=0,pending_=0,sources_=0,uploads_=0,outputs_=0;
public:
    static constexpr uint32_t Block=512,Phases=6;
    static Mode At(uint32_t p){return p==1||p==4?Mode::Blank:p==2||p==3?Mode::Solid:Mode::Native;}
    uint32_t Frames()const{return frames_;}
    uint32_t Phase()const{return frames_/Block;}
    bool Complete()const{return frames_>=Block*Phases;}
    Mode Current()const{return Complete()?Mode::Native:At(Phase());}
    void Source(uint32_t seq,uint32_t eye,bool eligible){
        if(eye==0){pending_=sources_=uploads_=outputs_=0;
            if(eligible&&seq&&seq!=last_&&!Complete()){pending_=seq;sources_=1;}}
        else if(eye==1&&eligible&&seq==pending_&&sources_==1)sources_=3;
        else pending_=sources_=uploads_=outputs_=0;
    }
    bool Upload(uint32_t seq,uint32_t eye){
        if(!pending_||seq!=pending_||eye>1||!(sources_&(1u<<eye))||uploads_!=(eye?1u:0u))return false;
        uploads_|=1u<<eye;return true;
    }
    bool Output(uint32_t seq,uint32_t eye,bool eligible){
        if(!eligible||!pending_||seq!=pending_||eye>1||outputs_!=(eye?1u:0u)||!(uploads_&(1u<<eye)))return false;
        outputs_|=1u<<eye;
        if(outputs_!=3||sources_!=3||uploads_!=3)return false;
        last_=seq;++frames_;pending_=sources_=uploads_=outputs_=0;return true;
    }
};

// No shader, historical color, SO capture, or postprocessing. The blank phase
// copies one initialized black texel and submits a 1x1 rectangle. The solid
// phase clears the entire native XR image, isolating the cost of touching it.
// Both phases leave the real eye's native render grid and projection intact.
class Partner {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    struct View {Ptr<ID3D11Texture2D> texture;Ptr<ID3D11RenderTargetView> rtv;DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;};
    Ptr<ID3D11Device> device_;Ptr<ID3D11Texture2D> black_;
    std::array<View,12> views_{};uint64_t generation_=0;uint32_t allocations_=0;
public:
    uint32_t Allocations()const{return allocations_;}
    bool Write(ID3D11DeviceContext* context,ID3D11Texture2D* destination,DXGI_FORMAT format,
        uint64_t generation,Mode mode){
        if(!context||!destination||!generation||mode==Mode::Native||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
            (format!=DXGI_FORMAT_R8G8B8A8_UNORM&&format!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB))return false;
        Ptr<ID3D11Device> device,owner;context->GetDevice(&device);destination->GetDevice(&owner);if(device!=owner)return false;
        D3D11_TEXTURE2D_DESC d{};destination->GetDesc(&d);
        if(!d.Width||!d.Height||d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1||d.Usage!=D3D11_USAGE_DEFAULT||
            (d.Format!=format&&d.Format!=DXGI_FORMAT_R8G8B8A8_TYPELESS))return false;
        if(device_!=device||generation_!=generation){views_={};black_.Reset();device_=device;generation_=generation;}
        if(mode==Mode::Blank){
            if(!black_){D3D11_TEXTURE2D_DESC b{};b.Width=b.Height=b.MipLevels=b.ArraySize=b.SampleDesc.Count=1;
                b.Format=DXGI_FORMAT_R8G8B8A8_UNORM;b.Usage=D3D11_USAGE_DEFAULT;
                const uint32_t black=0xff000000u;D3D11_SUBRESOURCE_DATA initial{&black,4,0};
                if(FAILED(device->CreateTexture2D(&b,&initial,&black_)))return false;++allocations_;}
            const D3D11_BOX box{0,0,0,1,1,1};context->CopySubresourceRegion(destination,0,0,0,0,black_.Get(),0,&box);return true;
        }
        View* view=nullptr;
        for(auto& v:views_)if(v.texture.Get()==destination&&v.format==format){view=&v;break;}
        if(!view){for(auto& v:views_)if(!v.texture){view=&v;break;}if(!view)return false;
            D3D11_RENDER_TARGET_VIEW_DESC r{};r.Format=format;r.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
            if(FAILED(device->CreateRenderTargetView(destination,&r,&view->rtv)))return false;
            view->texture=destination;view->format=format;++allocations_;}
        const float gray[]{.18f,.18f,.18f,1};context->ClearRenderTargetView(view->rtv.Get(),gray);return true;
    }
};
}
