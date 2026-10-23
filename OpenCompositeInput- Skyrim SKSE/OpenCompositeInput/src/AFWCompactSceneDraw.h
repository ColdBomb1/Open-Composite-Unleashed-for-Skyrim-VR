#pragma once
#include "AFWCompactStereoInstances.h"

// One prepared scene draw joins the public original shader identity, the
// cached physical-camera bank and the observed native IA descriptors. It owns
// only a VS/IA lease, not allocation, post, history, UI or XR readiness. Live
// callers must qualify those domains before issuing work in a compact image.
// An invalid plan requires aborting that compact epoch; drawing native stereo
// into the compact allocation is never an acceptable per-draw fallback.
namespace afw_compact_scene {
class DrawLease {
    afw_compact_shader::Ptr<ID3D11VertexShader> native_;
    std::array<afw_compact_shader::Ptr<ID3D11VertexShader>,2> cameras_;
    afw_compact_instances::Layouts layouts_;
    afw_compact_shader::Ptr<ID3D11DeviceContext> context_;
    bool prepared_=false,active_=false;
public:
    DrawLease()=default;DrawLease(const DrawLease&)=delete;DrawLease& operator=(const DrawLease&)=delete;
    bool AdvanceGeneration(uint64_t generation){return prepared_&&!active_&&layouts_.AdvanceGeneration(generation);}
    bool Prepare(afw_compact_shader::Bank& bank,ID3D11Device* device,ID3D11VertexShader* native,
                 ID3D11InputLayout* layout,std::span<const D3D11_INPUT_ELEMENT_DESC> elements,
                 std::span<const uint8_t> original,const afw_compact_shader::Code& left,
                 const afw_compact_shader::Code& right,uint64_t generation){
        if(prepared_||active_||!native||!bank.Install(native,original,left,right))return false;
        std::array<afw_compact_shader::Ptr<ID3D11VertexShader>,2> cameras;
        for(unsigned eye=0;eye<2;++eye){auto object=bank.Prepared(native,eye);
            if(!object||FAILED(object->QueryInterface(IID_PPV_ARGS(&cameras[eye]))))return false;}
        if(!layouts_.Prepare(device,layout,elements,original,left,right,{cameras[0].Get(),cameras[1].Get()},generation))return false;
        native_=native;cameras_=cameras;prepared_=true;return true;
    }
    afw_compact_instances::Plan Begin(ID3D11DeviceContext* context,afw_compact_shader::Bank& bank,
                                    const afw_compact_work::Extent& source,unsigned eye,
                                    afw_compact_instances::Draw draw,bool stereoPairWitness){
        if(!prepared_||active_||!context||eye>1||!stereoPairWitness||
            source.storage!=afw_compact_work::Storage::CompactScene||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return {};
        afw_compact_shader::Ptr<ID3D11VertexShader> bound;UINT classes=0;context->VSGetShader(&bound,nullptr,&classes);
        if(classes||bound!=native_)return {};
        auto selected=bank.Select(native_.Get(),afw_compact_shader::Stage::Vertex,afw_compact_shader::TargetDomain::CompactScene);
        if(selected!=cameras_[eye].Get())return {};
        context->VSSetShader(cameras_[eye].Get(),nullptr,0);
        const auto plan=layouts_.Begin(context,source,eye,draw,true);
        if(!plan.valid){context->VSSetShader(native_.Get(),nullptr,0);return {};}
        context_=context;active_=true;return plan;
    }
    void End(){if(active_){layouts_.End();context_->VSSetShader(native_.Get(),nullptr,0);context_.Reset();active_=false;}}
    ~DrawLease(){End();}
};
}
