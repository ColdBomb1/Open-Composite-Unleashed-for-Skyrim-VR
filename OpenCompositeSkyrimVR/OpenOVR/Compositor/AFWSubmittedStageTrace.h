#pragma once
#include "AFWSubmittedColorProbe.h"
#include "AFWFinishedEyePipelineContract.h"

namespace afw_submitted_color {
enum class Stage : unsigned {BeforeUI,GameFinal,XR,Count};
// Diagnostic capture schedule, never rendering readiness or eye selection.
// Arm after measured work exists, then capture matching upcoming submissions.
class Window {
    uint32_t sequence_=0;
    bool armed_=false;
public:
    bool Arm(uint32_t current){if(armed_)return false;sequence_=current+1u;armed_=true;return true;}
    bool Wants(uint32_t sequence)const{return armed_&&uint32_t(sequence-sequence_)<2u;}
    bool Expired(uint32_t sequence)const{return armed_&&uint32_t(sequence-sequence_)>=2u&&uint32_t(sequence-sequence_)<0x80000000u;}
    bool Armed()const{return armed_;}
    uint32_t First()const{return sequence_;}
};
class StageTrace {
    Window window_;
    std::array<Probe,3> probes_;
    std::array<bool,3> started_{};
public:
    explicit StageTrace(const std::filesystem::path& root):
        probes_{Probe(root/"before-ui","before-ui"),Probe(root/"game-final","game-final"),Probe(root/"xr-copy","xr-copy")}{}
    bool Arm(uint32_t sequence){return window_.Arm(sequence);}
    bool Wants(uint32_t sequence)const{return window_.Wants(sequence);}
    uint32_t First()const{return window_.First();}
    bool Complete()const{for(const auto& p:probes_)if(!p.Complete())return false;return true;}
    bool Missed(uint32_t sequence)const{
        if(!window_.Expired(sequence))return false;
        for(const auto& p:probes_)if(!p.Full())return true;
        return false;
    }
    bool Stopped()const{for(const auto& p:probes_)if(p.Stopped())return true;return false;}
    bool FailureReady(uint32_t sequence)const{
        if(!window_.Expired(sequence)||(!Stopped()&&!Missed(sequence)))return false;
        // A failed endpoint must not discard successfully staged other colors.
        for(const auto& p:probes_)if(!p.Stopped()&&p.Full()&&!p.Complete())return false;
        return true;
    }
    bool Add(Stage stage,ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Texture2D* texture,
        const D3D11_BOX& box,const afw_finished_pipeline::ReceiptV1& receipt,unsigned eye,DXGI_FORMAT declaredFormat=DXGI_FORMAT_UNKNOWN){
        if(stage>=Stage::Count||!Wants(receipt.sequence)||receipt.byteSize!=sizeof(receipt)||receipt.version!=1||
            receipt.eye>1||receipt.eye!=(receipt.sequence&1u)||!receipt.complete||!receipt.restored||receipt.failures||
            receipt.depthCalls!=1||receipt.worldCalls!=1||!receipt.worldConfirmed||!receipt.depthConfirmed)return false;
        const auto index=unsigned(stage);
        if(!started_[index]&&receipt.sequence!=First())return false;
        const bool accepted=probes_[index].Add(device,context,texture,box,receipt.sequence,eye,receipt.eye,declaredFormat);
        started_[index]|=accepted;return accepted;
    }
    void Poll(ID3D11DeviceContext* context){for(auto& p:probes_)p.Poll(context);}
    const Probe& Get(Stage stage)const{return probes_[unsigned(stage)];}
};
}
