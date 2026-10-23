#pragma once
#include "AFWCompactStereoInstances.h"

// Mechanical executor for the render-only benchmark. Unlike the diagnostic
// companion, this writes the ORIGINAL attachments once. Camera variants change
// only GetEyeIndexVS; native pixel coordinates, UVs, CBs and PS stay unchanged.
// Preparation is outside measured frames. Begin/End have no JSON, compilation,
// reflection, image allocation, copy, CPU upload, or readback.
//
// This is NOT a frame-ownership policy. The caller must admit a known scene
// target, original stereo placement, inactive legacy eye control, and query /
// side-effect-free work. Unknown/shared work must stay native and be counted.
// Reducing one draw does not establish closure of temporal or cross-eye reads.
namespace afw_direct {
using afw_compact_shader::Ptr;
struct Admission {
    bool sceneTarget=false, stereoPlacement=false, legacyEyeInactive=false;
    bool queriesKnownIdle=false, noUAVWrites=false;
    UINT width=0,height=0;
    bool Valid()const noexcept {
        return sceneTarget&&stereoPlacement&&legacyEyeInactive&&queriesKnownIdle&&noUAVWrites&&
            width>0&&!(width&1)&&width<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION&&
            height>0&&height<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    }
};
class StereoDraw {
    Ptr<ID3D11VertexShader> original_;
    std::array<Ptr<ID3D11VertexShader>,2> cameras_;
    afw_compact_instances::Layouts layouts_;
    Ptr<ID3D11RasterizerState> nativeRaster_,clippedRaster_;
    Ptr<ID3D11DeviceContext> context_;
    std::array<D3D11_RECT,D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> savedScissors_{};
    UINT savedCount_=0;
    UINT legacySlot_=UINT_MAX;
    bool nativeScissor_=false,ready_=false;
    afw_compact_shader::Bytes nativeCode_;
    std::array<afw_compact_shader::Bytes,2> cameraCode_;
public:
    const auto& NativeCode()const{return nativeCode_;}
    const auto& EyeCode(unsigned eye)const{return cameraCode_.at(eye);}
    StereoDraw()=default;
    StereoDraw(const StereoDraw&)=delete;
    StereoDraw& operator=(const StereoDraw&)=delete;
    bool Prepare(ID3D11Device* device,ID3D11VertexShader* original,ID3D11InputLayout* layout,
        ID3D11RasterizerState* raster,std::span<const D3D11_INPUT_ELEMENT_DESC> elements,
        std::span<const uint8_t> originalCode,const std::array<afw_compact_shader::Code,2>& codes) {
        if(ready_||context_||!device||!original||!layout)return false;
        Ptr<ID3D11ShaderReflection> reflection;
        if(!afw_compact_shader::Reflection(originalCode,afw_compact_shader::Stage::Vertex,reflection))return false;
        D3D11_SHADER_DESC sd{};if(FAILED(reflection->GetDesc(&sd)))return false;
        for(UINT i=0;i<sd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC r{};
            if(FAILED(reflection->GetResourceBindingDesc(i,&r)))return false;
            if(r.Type==D3D_SIT_CBUFFER&&r.Name&&std::string(r.Name).starts_with("AFW")){
                if(legacySlot_!=UINT_MAX||(r.BindPoint!=7&&r.BindPoint!=9))return false;legacySlot_=r.BindPoint;}}
        // Explicit original-bytecode identity; a matching name is insufficient.
        if(!afw_compact_shader::NoteCreation(original,afw_compact_shader::Stage::Vertex,originalCode))return false;
        afw_compact_shader::Bank bank(device);
        if(!bank.Install(original,originalCode,codes[0],codes[1]))return false;
        for(unsigned eye=0;eye<2;++eye){auto* shader=bank.Prepared(original,eye);
            if(!shader||FAILED(shader->QueryInterface(IID_PPV_ARGS(&cameras_[eye]))))return false;}
        if(!layouts_.Prepare(device,layout,elements,originalCode,codes[0],codes[1],
            {cameras_[0].Get(),cameras_[1].Get()},1))return false;
        D3D11_RASTERIZER_DESC desc{};
        if(raster){Ptr<ID3D11Device> owner;raster->GetDevice(&owner);if(owner.Get()!=device)return false;raster->GetDesc(&desc);}
        else {desc.FillMode=D3D11_FILL_SOLID;desc.CullMode=D3D11_CULL_BACK;desc.DepthClipEnable=TRUE;}
        nativeScissor_=desc.ScissorEnable!=FALSE;desc.ScissorEnable=TRUE;
        if(FAILED(device->CreateRasterizerState(&desc,&clippedRaster_)))return false;
        nativeCode_.assign(originalCode.begin(),originalCode.end());
        for(unsigned eye=0;eye<2;++eye)cameraCode_[eye]=codes[eye].bytes;
        original_=original;nativeRaster_=raster;ready_=true;return true;
    }
    afw_compact_instances::Plan Begin(ID3D11DeviceContext* c,unsigned eye,
        afw_compact_instances::Draw draw,const Admission& admission) {
        if(!ready_||context_||!c||eye>1||!admission.Valid()||
            c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return {};
        Ptr<ID3D11VertexShader> shader;UINT classes=0;c->VSGetShader(&shader,nullptr,&classes);
        Ptr<ID3D11RasterizerState> raster;c->RSGetState(&raster);
        if(classes||shader!=original_||raster!=nativeRaster_)return {};
        Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate)return {};
        D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);
        if(n!=1||vp.TopLeftX||vp.TopLeftY||vp.Width!=float(admission.width)||vp.Height!=float(admission.height))return {};
        savedCount_=UINT(savedScissors_.size());c->RSGetScissorRects(&savedCount_,savedScissors_.data());
        if(nativeScissor_&&savedCount_!=1)return {};
        D3D11_RECT clipped{LONG(eye*(admission.width/2)),0,LONG((eye+1)*(admission.width/2)),LONG(admission.height)};
        if(nativeScissor_){const auto s=savedScissors_[0];
            clipped.left=(std::max)(clipped.left,s.left);clipped.right=(std::min)(clipped.right,s.right);
            clipped.top=(std::max)(clipped.top,s.top);clipped.bottom=(std::min)(clipped.bottom,s.bottom);
            clipped.left=(std::min)(clipped.left,clipped.right);clipped.top=(std::min)(clipped.top,clipped.bottom);}
        c->VSSetShader(cameras_[eye].Get(),nullptr,0);
        // Reuse the audited paired-instance IA conversion. Storage is unchanged;
        // this extent is only its logical one-camera addressing contract.
        const afw_compact_work::Extent logical{admission.width/2,admission.height,0,afw_compact_work::Storage::CompactScene,1};
        const auto plan=layouts_.Begin(c,logical,eye,draw,true);
        if(!plan.valid){c->VSSetShader(original_.Get(),nullptr,0);return {};}
        c->RSSetState(clippedRaster_.Get());c->RSSetScissorRects(1,&clipped);context_=c;
        return plan;
    }
    UINT LegacySlot()const noexcept{return legacySlot_;}
    void End()noexcept {
        if(!context_)return;
        layouts_.End();context_->VSSetShader(original_.Get(),nullptr,0);
        context_->RSSetState(nativeRaster_.Get());context_->RSSetScissorRects(savedCount_,savedScissors_.data());
        context_.Reset();
    }
    ~StereoDraw(){End();}
};
}
