#pragma once
#include "AFWFinishedFramePair.h"

namespace afw_compact_trial {
// A frame-local readiness witness. One eye's old image is insufficient when
// world and retained player reconstruction have independent history validity.
class FinishedPairHistory {
    UINT frame_=0;bool world_=false,player_=false,observed_=false;
public:
    void Reset(){observed_=world_=player_=false;}
    void Observe(UINT frame,bool world,bool player){frame_=frame;world_=world;player_=player;observed_=true;}
    bool Ready(UINT frame)const{return observed_&&frame_==frame&&world_&&player_;}
};
// Pins BOTH completed eyes before choosing the replacement route. It outlives
// the capture owner so stopping a diagnostic between Submit calls cannot turn
// one half of an already selected pair back into a native eye.
class FinishedPairRoute {
public:
    using Fovs=std::array<std::array<float,4>,2>;
    static std::array<float,4> FromOpenVR(float left,float right,float top,float bottom){
        // The existing backend exposes XR down as OpenVR top and XR up as
        // OpenVR bottom. Recover L,R,U,D by reordering, not negating.
        return {left,right,bottom,top};
    }
private:
    Ptr<ID3D11DeviceContext> context_;
    std::array<Ptr<ID3D11Texture2D>,2> images_;
    FinishedFrameOutput::Lease sourceLease_;
    UINT frame_=0,control_=0,mask_=0;
    int colorSpace_=0;
    bool armed_=false,success_=true;
public:
    bool Active()const{return armed_&&mask_!=3;}
    bool Succeeded()const{return armed_&&mask_==3&&success_;}
    UINT Frame()const{return frame_;}
    UINT Control()const{return control_;}
    int ColorSpace()const{return colorSpace_;}
    void Reset(){context_.Reset();images_={};sourceLease_.reset();armed_=false;mask_=0;success_=true;}
    bool Arm(ID3D11DeviceContext* c,UINT frame,UINT control,UINT width,UINT height,
        ID3D11Texture2D* left,ID3D11Texture2D* right,const Fovs& expected,const Fovs& observed,
        int colorSpace,unsigned flags,FinishedFrameOutput::Lease sourceLease={}){
        // OpenVR Auto/Gamma carry the existing encoded 8-bit output. Other
        // texture protocols (depth/pose/array/linear) need their own adapter.
        if(Active()||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||left==right||
            width<2||height<2||(colorSpace!=0&&colorSpace!=1)||flags)return false;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        const std::array<ID3D11Texture2D*,2> images{left,right};
        for(UINT eye=0;eye<2;++eye){
            Ptr<ID3D11Device> sourceDevice;if(images[eye])images[eye]->GetDevice(&sourceDevice);
            if(!device||sourceDevice!=device)return false;
            D3D11_TEXTURE2D_DESC d{};images[eye]->GetDesc(&d);
            if(d.Width!=width||d.Height!=height||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||
                d.SampleDesc.Quality||d.Usage!=D3D11_USAGE_DEFAULT||!afw_compact_present::EncodedRGBA(d.Format))return false;
            // Values are recovered from the float projection uploaded by the
            // engine and compared to GetProjectionRaw (L,R,bottom,top).
            // This bound is <0.1 pixel at the validated 3647-pixel eye grid.
            for(UINT k=0;k<4;++k)if(!std::isfinite(expected[eye][k])||!std::isfinite(observed[eye][k])||
                std::abs(expected[eye][k]-observed[eye][k])>0.00005f)return false;
            if(!(observed[eye][0]<0&&observed[eye][1]>0&&observed[eye][2]>0&&observed[eye][3]<0))return false;
        }
        context_=c;images_={left,right};frame_=frame;control_=control;colorSpace_=colorSpace;
        sourceLease_=std::move(sourceLease);
        mask_=0;success_=true;armed_=true;return true;
    }
    ID3D11Texture2D* Next(ID3D11DeviceContext* c,UINT frame,UINT control,UINT eye)const{
        return Active()&&context_.Get()==c&&frame==frame_&&control==control_&&eye<2&&mask_==(eye?1u:0u)?images_[eye].Get():nullptr;
    }
    bool Submitted(UINT eye,int result){
        if(!Active()||eye>1||mask_!=(eye?1u:0u))return false;
        success_&=result==0;mask_|=1u<<eye;if(mask_==3)sourceLease_.reset();return true;
    }
};
}
