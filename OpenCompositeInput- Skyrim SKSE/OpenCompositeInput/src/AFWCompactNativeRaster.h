#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Match the source-reviewed packed vertex placement while storing/rasterizing
// only one camera. The shader keeps native clip/cull planes and x arithmetic;
// a translated viewport maps that camera onto the compact attachment. This
// changes no image extent, draw count, projection matrix or field of view.
inline bool NativeRasterPlacement(ID3D11DeviceContext* c,const Program& program,const UploadReader& reader){
    Ptr<ID3D11ShaderReflection> reflection;
    if(!c||!afw_compact_shader::Reflection(program.original,afw_compact_shader::Stage::Vertex,reflection))return false;
    D3D11_SHADER_INPUT_BIND_DESC binding{};
    if(FAILED(reflection->GetResourceBindingDescByName("VRValues",&binding))||
        binding.Type!=D3D_SIT_CBUFFER||binding.BindCount!=1||binding.BindPoint>=14)return false;
    auto cb=reflection->GetConstantBufferByName("VRValues");
    D3D11_SHADER_VARIABLE_DESC stereo{},offset{};
    if(FAILED(cb->GetVariableByName("StereoEnabled")->GetDesc(&stereo))||stereo.Size!=4||
        FAILED(cb->GetVariableByName("EyeOffsetScale")->GetDesc(&offset))||offset.Size!=8)return false;
    Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
    Ptr<ID3D11Buffer> buffer;UINT first=0,count=4096;
    if(c1)c1->VSGetConstantBuffers1(binding.BindPoint,1,&buffer,&first,&count);
    else c->VSGetConstantBuffers(binding.BindPoint,1,&buffer);
    if(!buffer)return false;auto bytes=reader(buffer.Get());if(!bytes)return false;
    auto read=[&](UINT position,void* destination,size_t size){
        const size_t base=size_t(first)*16;
        if(size_t(position)+size>size_t(count)*16||base+position+size>bytes->size())return false;
        memcpy(destination,bytes->data()+base+position,size);return true;};
    float enabled=0;std::array<float,2> eye{};
    return read(stereo.StartOffset,&enabled,sizeof(enabled))&&read(offset.StartOffset,eye.data(),sizeof(eye))&&
        enabled==1.f&&eye[0]==-.5f&&eye[1]==.5f;
}

class NativeRasterScope {
    Ptr<ID3D11DeviceContext> context_;
    D3D11_VIEWPORT previous_{};
public:
    NativeRasterScope()=default;NativeRasterScope(const NativeRasterScope&)=delete;
    NativeRasterScope& operator=(const NativeRasterScope&)=delete;
    bool Begin(ID3D11DeviceContext* c,UINT width,UINT height,UINT eye,UINT origin){
        if(context_||!c||!width||width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION/2||!height||eye>1||origin>1||
            c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        UINT count=1;c->RSGetViewports(&count,&previous_);
        if(count!=1||previous_.TopLeftX!=float(origin)||previous_.TopLeftY||previous_.Width!=float(width)||previous_.Height!=float(height))return false;
        D3D11_RECT scissor{};count=1;c->RSGetScissorRects(&count,&scissor);
        if(count!=1||!afw_compact_work::BoundedScissor(scissor,width,height,origin))return false;
        auto viewport=previous_;viewport.Width=float(width*2);viewport.TopLeftX=float(origin)-float(eye*width);
        c->RSSetViewports(1,&viewport);context_=c;return true;
    }
    void End(){if(context_){context_->RSSetViewports(1,&previous_);context_.Reset();}}
    ~NativeRasterScope(){End();}
};
}
