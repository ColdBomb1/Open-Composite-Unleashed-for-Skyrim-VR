#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// The first observed frame may bootstrap from native history; later frames
// consume the immediately preceding private producer. The optional rolling
// policy transfers that producer from the previous real eye into the current
// eye's logical input slot; callers must also retarget previous transforms.
class VolumetricHistory {
    struct Snapshot {
        uint32_t frame=0;
        UINT width=0,height=0;
        Ptr<ID3D11Texture2D> nativeLight,nativeDepth;
        std::array<Ptr<ID3D11Texture2D>,2> light,depth;
        afw_compact_resources::ImageLeases lightLeases,depthLeases;
    } saved_;
    afw_compact_work::Eyes eyes_;
    uint32_t frame_=0;
    UINT width_=0,height_=0;
    bool started_=false,bootstrap_=false,ready_=false;
    bool followRealEye_=false;unsigned sourceEye_=2;
    std::string reason_;
public:
    void Reset(){saved_={};frame_=width_=height_=0;started_=bootstrap_=ready_=followRealEye_=false;sourceEye_=2;reason_.clear();}
    void Begin(uint32_t frame,UINT width,UINT height,afw_compact_work::Eyes eyes={},bool followRealEye=false){
        if(followRealEye&&eyes.Size()!=1)throw std::runtime_error("volumetric_history_eye_policy");
        if((eyes.Mask()!=eyes_.Mask()&&!followRealEye)||followRealEye!=followRealEye_)Reset();
        sourceEye_=eyes_.First();eyes_=eyes;followRealEye_=followRealEye;
        bootstrap_=!started_;started_=true;frame_=frame;width_=width;height_=height;
        ready_=!bootstrap_&&saved_.nativeLight&&saved_.nativeDepth&&
            uint64_t(saved_.frame)+1==frame&&saved_.width==width&&saved_.height==height;
        reason_=bootstrap_?"initial_native_bootstrap":ready_?"previous_compact_frame":"missing_or_discontinuous_history";
        if(!ready_)saved_={};
    }
    bool Bootstrap()const{return bootstrap_;}
    bool Matches(ID3D11Texture2D* light,ID3D11Texture2D* depth)const{
        return bootstrap_||(ready_&&saved_.nativeLight.Get()==light&&saved_.nativeDepth.Get()==depth);
    }
    bool Import(ID3D11DeviceContext* c,ID3D11Texture2D* native,UINT slot,unsigned eye,ID3D11Texture2D* destination)const{
        if(!ready_||!eyes_.Contains(eye)||!destination||(slot!=1&&slot!=6))return false;
        if(native!=(slot==1?saved_.nativeLight.Get():saved_.nativeDepth.Get()))return false;
        const auto from=followRealEye_?sourceEye_:eye;if(from>1)return false;
        auto source=slot==1?saved_.light[from]:saved_.depth[from];if(!source||source.Get()==destination)return false;
        D3D11_TEXTURE2D_DESC a{},b{};source->GetDesc(&a);destination->GetDesc(&b);
        if(a.Width!=b.Width||a.Height!=b.Height||a.Format!=b.Format||a.MipLevels!=b.MipLevels||
            a.ArraySize!=b.ArraySize||a.SampleDesc.Count!=b.SampleDesc.Count||a.SampleDesc.Quality!=b.SampleDesc.Quality)return false;
        Ptr<ID3D11Device> sd,dd;source->GetDevice(&sd);destination->GetDevice(&dd);if(sd!=dd)return false;
        c->CopyResource(destination,source.Get());return true;
    }
    bool Commit(ID3D11Texture2D* nativeLight,ID3D11Texture2D* nativeDepth,
        const std::array<Ptr<ID3D11Texture2D>,2>& light,const std::array<Ptr<ID3D11Texture2D>,2>& depth,
        const afw_compact_resources::ImageLeases& lightLeases={},const afw_compact_resources::ImageLeases& depthLeases={}){
        saved_={};
        if(!eyes_.Valid()||!started_||!nativeLight||!nativeDepth)return false;
        for(auto e:eyes_){
            if(!light[e]||!depth[e])return false;
            D3D11_TEXTURE2D_DESC l{},z{};light[e]->GetDesc(&l);depth[e]->GetDesc(&z);
            if(l.Width!=width_||z.Width!=width_||l.Height!=height_||z.Height!=height_||l.Format!=DXGI_FORMAT_R16_FLOAT||
                (z.Format!=DXGI_FORMAT_R24G8_TYPELESS&&z.Format!=DXGI_FORMAT_R32_TYPELESS))return false;
        }
        saved_={frame_,width_,height_,nativeLight,nativeDepth,light,depth,lightLeases,depthLeases};return true;
    }
    JSON Describe()const{return {{"activeEyeMask",eyes_.Mask()},{"frame",frame_},{"bootstrap",bootstrap_},{"ready",ready_},{"reason",reason_},
        {"historyPolicy",followRealEye_?"previous_real_eye":"fixed_eye"},{"sourceEye",ready_?JSON(followRealEye_?sourceEye_:eyes_.First()):JSON()},
        {"previousFrame",ready_?JSON(frame_-1):JSON()},{"committed",bool(saved_.nativeLight)&&saved_.frame==frame_},
        {"storageLeases",afw_compact_resources::LeaseCount(saved_.lightLeases)+afw_compact_resources::LeaseCount(saved_.depthLeases)}};}
};
}
