#pragma once
#include "AFWFinishedEyeFrame.h"
#include <d3d11.h>
#include <wrl/client.h>

// Direct compact pair, separate from the V115 partner-only canvas path. Both
// physical eyes are complete before either XR swapchain image is copied/released.
// There is no packed stereo canvas, crop relocation, filtering, tone mapping,
// color conversion or Skyrim post pass after Publish. Not connected live yet.
namespace afw_compact_present {
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
using Camera=afw_finished_world::Camera;
struct NativeEye {
    uint32_t width=0,height=0;
    std::array<float,4> displayFov{};
};
struct FrameIdentity {
    uint64_t generation=0,sceneEpoch=0;
    uint32_t sequence=0,eye=2;
    int64_t displayTime=0;
    auto operator<=>(const FrameIdentity&)const=default;
};
inline FrameIdentity Identity(const Camera& c){return {c.generation,c.sceneEpoch,c.sequence,c.eye,c.displayTime};}
// Explicit producer boundary: source has finished Skyrim post and same-eye UI;
// partner has finished AFW world/player reconstruction and its own same-eye UI.
// A texture's dimensions alone do not witness either completion.
enum class Completion { SkyrimFinished, WarpFinished };
struct Image {
    ID3D11Texture2D* texture=nullptr;
    FrameIdentity frame;
    Completion completion=Completion::SkyrimFinished;
};
struct XRDestination {
    ID3D11Texture2D* texture=nullptr;
    uint32_t arrayIndex=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    NativeEye projection;
};
inline bool EncodedRGBA(DXGI_FORMAT format){return format==DXGI_FORMAT_R8G8B8A8_UNORM||format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;}

class Pair {
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11Device> device_;
    std::array<Ptr<ID3D11Texture2D>,2> images_;
    std::array<Camera,2> cameras_;
    std::array<NativeEye,2> reference_;
    std::array<Ptr<ID3D11Texture2D>,2> destinations_;
    std::array<uint32_t,2> subresources_{};
    uint32_t sourceEye_=2,copied_=0,released_=0;
    bool begun_=false;
    bool Matches(ID3D11DeviceContext* context,const FrameIdentity& frame)const{
        return begun_&&context==context_.Get()&&frame.eye<2&&frame==Identity(cameras_[frame.eye]);
    }
    bool Device(ID3D11Texture2D* texture)const{
        Ptr<ID3D11Device> device;if(texture)texture->GetDevice(&device);return device&&device==device_;
    }
    bool Color(ID3D11Texture2D* texture,unsigned eye)const{
        if(!Device(texture)||eye>1)return false;D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
        return d.Width==reference_[eye].width&&d.Height==reference_[eye].height&&d.MipLevels==1&&
            d.ArraySize==1&&d.SampleDesc.Count==1&&d.SampleDesc.Quality==0&&d.Usage==D3D11_USAGE_DEFAULT&&EncodedRGBA(d.Format);
    }
public:
    void Reset(){context_.Reset();device_.Reset();images_={};destinations_={};sourceEye_=2;copied_=released_=0;begun_=false;}
    bool Begin(ID3D11DeviceContext* context,const Camera& real,const Camera& partner,const std::array<NativeEye,2>& reference){
        return BeginSelected(context,real,partner,reference,real.sequence&1u);
    }
    // Capture/renderer frame counters need not start on the same parity as
    // the alternating eye schedule. Such producers supply the selected eye
    // explicitly; camera identity and all other publication checks still apply.
    bool BeginSelected(ID3D11DeviceContext* context,const Camera& real,const Camera& partner,
        const std::array<NativeEye,2>& reference,unsigned selectedEye){
        if(begun_&&!Complete()&&(copied_||released_))return false;
        Reset();if(!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||selectedEye>1||real.eye!=selectedEye)return false;
        afw_finished_world::FramePlan plan;if(!afw_finished_world::Plan(real,partner,nullptr,0,plan))return false;
        std::array<Camera,2> cameras;cameras[real.eye]=real;cameras[partner.eye]=partner;
        for(unsigned eye=0;eye<2;++eye){
            const auto& c=cameras[eye];const auto& n=reference[eye];
            // Original physical grid/FOV is the comparison authority. A compact
            // image has no half-width coordinates or hidden resolution reduction.
            if(n.width<2||n.height<2||c.sourceWidth!=n.width||c.sourceHeight!=n.height||
               c.crop!=std::array<uint32_t,4>{0,0,n.width,n.height}||c.displayFov!=n.displayFov||c.renderFov!=n.displayFov)return false;
        }
        context_=context;context->GetDevice(&device_);if(!device_){Reset();return false;}
        cameras_=cameras;reference_=reference;sourceEye_=real.eye;begun_=true;return true;
    }
    bool Publish(const Image& source,const Image& partner){
        if(!begun_||images_[0]||images_[1]||copied_||released_||source.texture==partner.texture||
           source.frame!=Identity(cameras_[sourceEye_])||partner.frame!=Identity(cameras_[sourceEye_^1u])||
           source.completion!=Completion::SkyrimFinished||partner.completion!=Completion::WarpFinished||
           !Color(source.texture,sourceEye_)||!Color(partner.texture,sourceEye_^1u))return false;
        images_[sourceEye_]=source.texture;images_[sourceEye_^1u]=partner.texture;return true;
    }
    bool Ready()const{return begun_&&images_[0]&&images_[1];}
    ID3D11Texture2D* View(ID3D11DeviceContext* context,const FrameIdentity& frame)const{
        return Ready()&&Matches(context,frame)?images_[frame.eye].Get():nullptr;
    }
    bool CopyEye(ID3D11DeviceContext* context,const FrameIdentity& frame,const XRDestination& xr){
        if(!Ready()||!Matches(context,frame)||released_!=(frame.eye?1u:0u)||copied_!=released_||
           !Device(xr.texture)||xr.texture==images_[0].Get()||xr.texture==images_[1].Get()||!EncodedRGBA(xr.format))return false;
        const auto& n=reference_[frame.eye];D3D11_TEXTURE2D_DESC d{};xr.texture->GetDesc(&d);
        if(xr.projection.width!=n.width||xr.projection.height!=n.height||xr.projection.displayFov!=n.displayFov||
           d.Width!=n.width||d.Height!=n.height||d.MipLevels!=1||d.ArraySize<1||d.ArraySize>2||
           xr.arrayIndex>=d.ArraySize||d.SampleDesc.Count!=1||d.SampleDesc.Quality!=0||d.Usage!=D3D11_USAGE_DEFAULT||
           (d.Format!=xr.format&&d.Format!=DXGI_FORMAT_R8G8B8A8_TYPELESS))return false;
        if(d.ArraySize==1&&xr.arrayIndex!=0)return false;
        const uint32_t subresource=xr.arrayIndex; // one mip, so array slice == subresource
        if(frame.eye&&destinations_[0].Get()==xr.texture&&subresources_[0]==subresource)return false;
        context->CopySubresourceRegion(xr.texture,subresource,0,0,0,images_[frame.eye].Get(),0,nullptr);
        destinations_[frame.eye]=xr.texture;subresources_[frame.eye]=subresource;copied_|=1u<<frame.eye;return true;
    }
    // Call only after that exact copied image was successfully released to XR.
    // The owner must abort submission on failure; no individual native fallback.
    bool Released(ID3D11DeviceContext* context,const FrameIdentity& frame,const XRDestination& xr){
        if(!Ready()||!Matches(context,frame)||released_!=(frame.eye?1u:0u)||copied_!=(frame.eye?3u:1u)||
           destinations_[frame.eye].Get()!=xr.texture||subresources_[frame.eye]!=xr.arrayIndex)return false;
        released_|=1u<<frame.eye;return true;
    }
    bool Complete()const{return Ready()&&released_==3;}
};
}
