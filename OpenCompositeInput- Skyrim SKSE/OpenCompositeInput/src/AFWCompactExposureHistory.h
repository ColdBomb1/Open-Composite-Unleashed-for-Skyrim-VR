#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// HDR adaptation alternates native targets 31/33. Each compact producer owns
// one column of the native 2x2 exposure image. Track allocation identity, not
// frame parity, and never substitute native history after the first frame.
class ExposureHistory {
    struct Snapshot {
        uint32_t frame=0;
        UINT width=0,height=0;
        Ptr<ID3D11Texture2D> native;
        std::array<Ptr<ID3D11Texture2D>,2> eyes;
        afw_compact_resources::ImageLeases leases;
    } saved_;
    afw_compact_work::Eyes eyes_;
    uint32_t frame_=0;
    UINT width_=0,height_=0;
    bool started_=false,bootstrap_=false,ready_=false;
    bool followRealEye_=false;unsigned sourceEye_=2;
public:
    void Reset(){saved_={};frame_=width_=height_=0;started_=bootstrap_=ready_=followRealEye_=false;sourceEye_=2;}
    void Begin(uint32_t frame,UINT width,UINT height,afw_compact_work::Eyes eyes={},bool followRealEye=false){
        if(followRealEye&&eyes.Size()!=1)throw std::runtime_error("exposure_history_eye_policy");
        if((eyes.Mask()!=eyes_.Mask()&&!followRealEye)||followRealEye!=followRealEye_)Reset();
        sourceEye_=eyes_.First();eyes_=eyes;followRealEye_=followRealEye;
        bootstrap_=!started_;started_=true;frame_=frame;width_=width;height_=height;
        ready_=!bootstrap_&&saved_.native&&uint64_t(saved_.frame)+1==frame&&
            saved_.width==width&&saved_.height==height;
        if(!ready_)saved_={};
    }
    bool Bootstrap()const{return bootstrap_;}
    bool Matches(ID3D11Texture2D* native)const{return native&&(bootstrap_||(ready_&&saved_.native.Get()==native));}
    bool Import(ID3D11DeviceContext* c,ID3D11Texture2D* native,unsigned eye,ID3D11Texture2D* destination)const{
        const auto from=followRealEye_?sourceEye_:eye;
        if(!c||!ready_||!Matches(native)||!eyes_.Contains(eye)||from>1||!destination||destination==saved_.eyes[from].Get())return false;
        auto source=saved_.eyes[from];if(!source)return false;
        D3D11_TEXTURE2D_DESC a{},b{};source->GetDesc(&a);destination->GetDesc(&b);
        if(a.Width!=b.Width||a.Height!=b.Height||a.Format!=b.Format||a.MipLevels!=b.MipLevels||
            a.ArraySize!=b.ArraySize||a.SampleDesc.Count!=b.SampleDesc.Count||a.SampleDesc.Quality!=b.SampleDesc.Quality)return false;
        Ptr<ID3D11Device> sd,dd,cd;source->GetDevice(&sd);destination->GetDevice(&dd);c->GetDevice(&cd);
        if(sd!=dd||sd!=cd)return false;
        c->CopyResource(destination,source.Get());return true;
    }
    bool Commit(ID3D11Texture2D* native,const std::array<Ptr<ID3D11Texture2D>,2>& eyes,const afw_compact_resources::ImageLeases& leases={}){
        saved_={};
        if(!started_||!native||!eyes_.All([&](auto e){return bool(eyes[e]);})||(eyes_.Size()==2&&eyes[0]==eyes[1]))return false;
        D3D11_TEXTURE2D_DESC n{};native->GetDesc(&n);
        if(n.Width!=2||n.Height!=2||n.Format!=DXGI_FORMAT_R11G11B10_FLOAT||n.MipLevels!=1||
            n.ArraySize!=1||n.SampleDesc.Count!=1||n.SampleDesc.Quality)return false;
        Ptr<ID3D11Device> device;native->GetDevice(&device);
        for(auto eye:eyes_){const auto& image=eyes[eye];
            D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);Ptr<ID3D11Device> other;image->GetDevice(&other);
            if(image.Get()==native||other!=device||d.Width!=1||d.Height!=2||d.Format!=n.Format||
                d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||d.SampleDesc.Quality)return false;
        }
        saved_={frame_,width_,height_,native,eyes,leases};return true;
    }
    JSON Describe()const{return {{"activeEyeMask",eyes_.Mask()},{"frame",frame_},{"bootstrap",bootstrap_},{"ready",ready_},
        {"historyPolicy",followRealEye_?"previous_real_eye":"fixed_eye"},{"sourceEye",ready_?JSON(followRealEye_?sourceEye_:eyes_.First()):JSON()},
        {"previousFrame",ready_?JSON(frame_-1):JSON()},{"committed",bool(saved_.native)&&saved_.frame==frame_},
        {"storageLeases",afw_compact_resources::LeaseCount(saved_.leases)},
        {"reason",bootstrap_?"initial_native_bootstrap":ready_?"previous_compact_frame":"missing_or_discontinuous_history"}};}
};
}
