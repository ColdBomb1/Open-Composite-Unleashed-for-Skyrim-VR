#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Water history is log-encoded RGB with coverage in alpha. The shader discards
// non-water pixels, so the observed zero clear is part of its producer, not an
// optional initialization. Retain the actual output allocation across frames;
// target numbers and frame parity alone cannot identify the previous image.
class WaterHistory {
    struct Snapshot {
        uint32_t frame=0;
        UINT width=0,height=0;
        Ptr<ID3D11Texture2D> native;
        std::array<Ptr<ID3D11Texture2D>,2> eyes;
        afw_compact_resources::ImageLeases leases;
    } saved_;
    std::array<Ptr<ID3D11Texture2D>,2> pair_,imported_;
    Ptr<ID3D11Texture2D> current_,input_;
    afw_compact_work::Eyes eyes_;
    uint32_t frame_=0;
    UINT width_=0,height_=0;
    bool started_=false,bootstrap_=false,ready_=false,loaded_=false,produced_=false,failed_=false;
    bool followRealEye_=false;unsigned sourceEye_=2;
    std::string failure_;
    bool Image(ID3D11Texture2D* t,bool packed)const{
        if(!t||!width_||!height_)return false;
        D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        return d.Width==(packed?2*width_:width_)&&d.Height==height_&&d.Format==DXGI_FORMAT_R16G16B16A16_FLOAT&&
            d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1&&!d.SampleDesc.Quality&&
            d.Usage==D3D11_USAGE_DEFAULT&&!d.CPUAccessFlags&&!d.MiscFlags&&
            (d.BindFlags&(D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE))==(D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE);
    }
    bool Eyes(const std::array<Ptr<ID3D11Texture2D>,2>& eyes)const{
        if(!pair_[0]||!eyes_.All([&](auto e){return bool(eyes[e]);})||(eyes_.Size()==2&&eyes[0]==eyes[1]))return false;
        Ptr<ID3D11Device> device;pair_[0]->GetDevice(&device);
        for(auto e:eyes_){const auto& eye=eyes[e];
            Ptr<ID3D11Device> other;eye->GetDevice(&other);
            if(!Image(eye.Get(),false)||Owns(eye.Get())||other!=device)return false;
            for(auto& prior:saved_.eyes)if(eye==prior)return false;
        }
        return true;
    }
public:
    void Reset(){saved_={};pair_={};imported_={};current_.Reset();input_.Reset();frame_=width_=height_=0;
        started_=bootstrap_=ready_=loaded_=produced_=failed_=followRealEye_=false;sourceEye_=2;failure_.clear();}
    bool Reject(const char* why){failed_=true;if(failure_.empty())failure_=why;saved_={};return false;}
    bool Begin(uint32_t frame,UINT width,UINT height,const std::array<Ptr<ID3D11Texture2D>,2>& pair,afw_compact_work::Eyes eyes={},bool followRealEye=false){
        if(followRealEye&&eyes.Size()!=1)return Reject("water_history_eye_policy");
        if((eyes.Mask()!=eyes_.Mask()&&!followRealEye)||followRealEye!=followRealEye_)Reset();
        sourceEye_=eyes_.First();eyes_=eyes;followRealEye_=followRealEye;
        bootstrap_=!started_;started_=true;frame_=frame;width_=width;height_=height;pair_=pair;
        current_.Reset();input_.Reset();imported_={};loaded_=produced_=failed_=false;failure_.clear();
        ready_=!bootstrap_&&saved_.native&&uint64_t(saved_.frame)+1==frame&&saved_.width==width&&saved_.height==height&&Owns(saved_.native.Get());
        if(!ready_)saved_={};
        if(!Image(pair_[0].Get(),true)||!Image(pair_[1].Get(),true)||pair_[0]==pair_[1])return Reject("allocation_contract");
        Ptr<ID3D11Device> a,b;pair_[0]->GetDevice(&a);pair_[1]->GetDevice(&b);
        return a==b||Reject("allocation_device");
    }
    bool Owns(ID3D11Resource* r)const{return r&&(pair_[0].Get()==r||pair_[1].Get()==r);}
    bool Bootstrap()const{return bootstrap_;}
    ID3D11Texture2D* Current()const{return current_.Get();}
    bool Clear(ID3D11RenderTargetView* view,const float* values){
        auto t=Texture(view);D3D11_RENDER_TARGET_VIEW_DESC d{};if(view)view->GetDesc(&d);
        if(failed_||!Owns(t.Get())||current_||loaded_||!values||d.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT||
            d.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||d.Texture2D.MipSlice||
            values[0]!=0||values[1]!=0||values[2]!=0||values[3]!=0||
            (ready_&&t==saved_.native))return Reject("clear_contract");
        current_=t;return true;
    }
    bool Matches(ID3D11Texture2D* input,ID3D11Texture2D* output)const{
        return !failed_&&!produced_&&current_&&current_.Get()==output&&Owns(input)&&input!=output&&
            (bootstrap_||(ready_&&saved_.native.Get()==input));
    }
    // Validate both eyes before copying. This is a bounded offscreen trial;
    // production can retain/import these allocations without a copy.
    bool Load(ID3D11DeviceContext* c,ID3D11ShaderResourceView* view,const std::array<Ptr<ID3D11Texture2D>,2>& eyes){
        auto t=Texture(view);D3D11_SHADER_RESOURCE_VIEW_DESC d{};if(view)view->GetDesc(&d);
        if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||loaded_||!Matches(t.Get(),current_.Get())||!Eyes(eyes)||
            d.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT||d.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
            d.Texture2D.MostDetailedMip||d.Texture2D.MipLevels!=1)return Reject("input_contract");
        Ptr<ID3D11Device> cd,td;c->GetDevice(&cd);t->GetDevice(&td);if(cd!=td)return Reject("input_device");
        if(!bootstrap_&&!eyes_.All([&](auto e){return bool(saved_.eyes[followRealEye_?sourceEye_:e]);}))return Reject("missing_history");
        for(auto e:eyes_){
            if(bootstrap_){if(!Crop(c,t.Get(),eyes[e].Get(),e))return Reject("bootstrap_copy");}
            else c->CopyResource(eyes[e].Get(),saved_.eyes[followRealEye_?sourceEye_:e].Get());
        }
        loaded_=true;input_=t;imported_=eyes;return true;
    }
    bool Produced(ID3D11Texture2D* output){
        if(!loaded_||!Matches(input_.Get(),output))return Reject("producer_contract");
        produced_=true;return true;
    }
    bool Commit(const std::array<Ptr<ID3D11Texture2D>,2>& eyes,bool provenance,const afw_compact_resources::ImageLeases& leases={}){
        if(!provenance||failed_||!produced_||!loaded_||!Eyes(eyes))return Reject("incomplete_frame");
        for(auto e:eyes_)for(auto i:eyes_)if(eyes[e]==imported_[i])return Reject("imported_image_is_not_produced");
        saved_={frame_,width_,height_,current_,eyes,leases};return true;
    }
    static JSON OutputContract(ID3D11DeviceContext* c,ID3D11RenderTargetView* view){
        D3D11_RENDER_TARGET_VIEW_DESC vd{};if(view)view->GetDesc(&vd);
        Ptr<ID3D11BlendState> state;UINT mask=0;c->OMGetBlendState(&state,nullptr,&mask);
        D3D11_BLEND_DESC bd{};if(state)state->GetDesc(&bd);
        else for(auto& rt:bd.RenderTarget)rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        const auto& b=bd.RenderTarget[bd.IndependentBlendEnable?1:0];
        const bool overwrite=!b.BlendEnable||(b.SrcBlend==D3D11_BLEND_ONE&&b.DestBlend==D3D11_BLEND_ZERO&&
            b.BlendOp==D3D11_BLEND_OP_ADD&&b.SrcBlendAlpha==D3D11_BLEND_ONE&&b.DestBlendAlpha==D3D11_BLEND_ZERO&&b.BlendOpAlpha==D3D11_BLEND_OP_ADD);
        const bool valid=view&&vd.Format==DXGI_FORMAT_R16G16B16A16_FLOAT&&vd.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&
            !vd.Texture2D.MipSlice&&!bd.AlphaToCoverageEnable&&mask==~0u&&b.RenderTargetWriteMask==15&&overwrite;
        return {{"valid",valid},{"independentBlend",bool(bd.IndependentBlendEnable)},{"blendEnabled",bool(b.BlendEnable)},
            {"writeMask",b.RenderTargetWriteMask},{"sampleMask",mask},{"alphaToCoverage",bool(bd.AlphaToCoverageEnable)}};
    }
    JSON Describe()const{return {{"activeEyeMask",eyes_.Mask()},{"frame",frame_},{"bootstrap",bootstrap_},{"ready",ready_},
        {"historyPolicy",followRealEye_?"previous_real_eye":"fixed_eye"},{"sourceEye",ready_?JSON(followRealEye_?sourceEye_:eyes_.First()):JSON()},
        {"previousFrame",ready_?JSON(frame_-1):JSON()},{"clearObserved",bool(current_)},{"loaded",loaded_},{"produced",produced_},
        {"committed",bool(saved_.native)&&saved_.frame==frame_},{"failed",failed_},{"failure",failure_},
        {"storageLeases",afw_compact_resources::LeaseCount(saved_.leases)},
        {"reason",bootstrap_?"initial_native_bootstrap":ready_?"previous_compact_frame":"missing_or_discontinuous_history"}};}
};
}
