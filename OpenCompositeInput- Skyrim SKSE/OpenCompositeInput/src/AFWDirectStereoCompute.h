#pragma once
#include "AFWCompactShaderBank.h"

namespace afw_direct {
// Deferred lighting / Burley launch adapter for the separately reproduced
// native-coordinate wrappers. No inputs, outputs, CBs, or samplers are rebound.
// The caller admits their frame dependencies and guarantees inactive legacy
// b7 control. Unknown kernels, group-synchronized kernels and shared outputs
// cannot use this adapter. It is not a general dispatch-halving heuristic.
class StereoCompute {
    afw_compact_shader::Ptr<ID3D11ComputeShader> native_;
    std::array<afw_compact_shader::Ptr<ID3D11ComputeShader>,2> cameras_;
    afw_compact_shader::Ptr<ID3D11DeviceContext> context_;
public:
    struct Launch {bool valid=false;UINT x=0,y=0,z=0;};
    bool Prepare(ID3D11Device* device,ID3D11ComputeShader* native,std::span<const uint8_t> original,
        const std::array<afw_compact_shader::Code,2>& code){
        if(native_||context_||!device||!native||code[0].key.stage!=afw_compact_shader::Stage::Compute||
            !afw_compact_shader::NoteCreation(native,afw_compact_shader::Stage::Compute,original))return false;
        afw_compact_shader::Bank bank(device);
        if(!bank.Install(native,original,code[0],code[1]))return false;
        for(unsigned eye=0;eye<2;++eye){auto* object=bank.Prepared(native,eye);
            if(!object||FAILED(object->QueryInterface(IID_PPV_ARGS(&cameras_[eye]))))return false;}
        native_=native;return true;
    }
    Launch Begin(ID3D11DeviceContext* c,unsigned eye,UINT x,UINT y,UINT z,
        ID3D11Resource* admittedOutput,UINT width,UINT height,bool frameAdmitted){
        if(!native_||context_||!c||eye>1||!frameAdmitted||!admittedOutput||!width||(width&1)||!height||
            width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||
            x!=(width+7)/8||y!=(height+7)/8||z!=1||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return {};
        afw_compact_shader::Ptr<ID3D11ComputeShader> bound;UINT classes=0;c->CSGetShader(&bound,nullptr,&classes);
        if(classes||bound!=native_)return {};
        afw_compact_shader::Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate)return {};
        afw_compact_shader::Ptr<ID3D11UnorderedAccessView> output;c->CSGetUnorderedAccessViews(0,1,&output);
        if(!output)return {};
        afw_compact_shader::Ptr<ID3D11Resource> resource;output->GetResource(&resource);
        if(resource.Get()!=admittedOutput)return {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC view{};output->GetDesc(&view);
        if(view.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||view.Texture2D.MipSlice)return {};
        afw_compact_shader::Ptr<ID3D11Texture2D> image;
        if(FAILED(resource.As(&image)))return {};
        D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
        if(desc.Width!=width||desc.Height!=height||desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1)return {};
        c->CSSetShader(cameras_[eye].Get(),nullptr,0);context_=c;
        return {true,(width/2+7)/8,y,1};
    }
    void End()noexcept{if(context_){context_->CSSetShader(native_.Get(),nullptr,0);context_.Reset();}}
    ~StereoCompute(){End();}
};
}
