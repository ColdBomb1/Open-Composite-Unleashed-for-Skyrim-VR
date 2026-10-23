#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Borrow only the selected eye's existing producer maps. No diagnostic copy,
// native image, or previous-frame water data may enter the detail correction.
class FinishedWaterSource {
    struct Binding {Ptr<ID3D11Texture2D> native,owned;Ptr<ID3D11ShaderResourceView> view;uint64_t revision=0;};
    std::array<Binding,2> bindings_;
    Ptr<ID3D11Device> device_;UINT width_=0,height_=0,eye_=2;uint32_t frame_=0;uint64_t generation_=0;
    bool enabled_=false,sealed_=false,failed_=false;
    std::array<float,3> optics_{};bool opticsSeen_=false,opticsRejected_=false;
    const char* opticsReason_="not_observed";
    const char* reason_="disabled";
public:
    void Begin(ID3D11Device* d,UINT w,UINT h,UINT eye,uint32_t frame,uint64_t generation){
        *this=FinishedWaterSource{};device_=d;width_=w;height_=h;eye_=eye;frame_=frame;generation_=generation;
        enabled_=d&&w&&h&&eye<2&&generation;reason_=enabled_?"waiting_for_producers":"invalid_begin";
    }
    bool Enabled()const{return enabled_;}
    void ObserveOptics(const std::array<float,3>& values){
        if(!enabled_||sealed_||opticsRejected_)return;
        for(float v:values)if(!std::isfinite(v)||v<=0){opticsRejected_=true;opticsReason_="invalid_or_unavailable";return;}
        if(opticsSeen_&&values!=optics_){opticsRejected_=true;opticsReason_="multiple_material_optics";return;}
        optics_=values;opticsSeen_=true;opticsReason_="current_uniform_material_uploads";
    }
    bool OpticsReady()const{return sealed_&&opticsSeen_&&!opticsRejected_;}
    const auto& Optics()const{return optics_;}
    bool Observe(UINT plane,ID3D11Texture2D* native,ID3D11Texture2D* owned,uint64_t revision,ID3D11ShaderResourceView* preparedView=nullptr){
        if(!enabled_||sealed_||failed_||plane>=2||!native||!owned||native==owned||!revision)return false;
        auto reject=[&](){failed_=true;reason_="producer_identity_changed";return false;};
        auto& b=bindings_[plane];if(b.owned){if(b.native.Get()!=native||b.owned.Get()!=owned||b.revision!=revision)return reject();return true;}
        D3D11_TEXTURE2D_DESC a{},v{};native->GetDesc(&a);owned->GetDesc(&v);
        const auto format=plane?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R24G8_TYPELESS;
        Ptr<ID3D11Device> nd,od;native->GetDevice(&nd);owned->GetDevice(&od);
        if(nd!=device_||od!=device_||a.Width!=width_*2||a.Height!=height_||a.Format!=format||a.ArraySize!=1||a.MipLevels!=1||a.SampleDesc.Count!=1||
            v.Width!=width_||v.Height!=height_||v.Format!=format||v.ArraySize!=1||v.MipLevels!=1||v.SampleDesc.Count!=1||
            v.SampleDesc.Quality||v.Usage!=D3D11_USAGE_DEFAULT||v.CPUAccessFlags||!(v.BindFlags&D3D11_BIND_SHADER_RESOURCE))return reject();
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=plane?format:DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
        if(preparedView){
            Ptr<ID3D11Resource> resource;preparedView->GetResource(&resource);D3D11_SHADER_RESOURCE_VIEW_DESC v{};preparedView->GetDesc(&v);
            if(resource.Get()!=owned||v.Format!=srv.Format||v.ViewDimension!=srv.ViewDimension||v.Texture2D.MostDetailedMip||v.Texture2D.MipLevels!=1)return reject();
            b.view=preparedView;
        }else if(FAILED(device_->CreateShaderResourceView(owned,&srv,&b.view)))return reject();
        b.native=native;b.owned=owned;b.revision=revision;return true;
    }
    ID3D11Texture2D* Native(UINT plane)const{return plane<2?bindings_[plane].native.Get():nullptr;}
    template<class Resolve> bool Seal(Resolve&& resolve){
        sealed_=false;if(!enabled_||failed_)return false;
        for(const auto& b:bindings_){if(!b.owned){reason_="producer_unavailable";return false;}
            auto current=resolve(b.native.Get());
            if(current.first!=b.owned.Get()||current.second!=b.revision){failed_=true;reason_="producer_changed_after_water";return false;}}
        sealed_=true;reason_="current_private_producers";return true;
    }
    ID3D11ShaderResourceView* View(UINT plane,uint32_t frame,uint64_t generation,UINT eye)const{
        return sealed_&&plane<2&&frame==frame_&&generation==generation_&&eye==eye_?bindings_[plane].view.Get():nullptr;
    }
    JSON Report()const{return {{"enabled",enabled_},{"ready",sealed_},{"reason",reason_},{"frame",frame_},{"generation",generation_},{"eye",eye_},
        {"nativeInputs",0},{"diagnosticInputs",0},{"copies",0},{"borrowedPlanes",unsigned(bool(bindings_[0].owned))+unsigned(bool(bindings_[1].owned))},
        {"opticsReady",OpticsReady()},{"optics",opticsSeen_?JSON(optics_):JSON()},{"opticsReason",opticsReason_}};}
};
}
