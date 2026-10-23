#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
struct BloomUpload {
    Ptr<ID3D11Buffer> buffer;
    std::array<float,76> values{};
    UINT nativeWidth=0;
};
inline bool BloomDrawContract(ID3D11DeviceContext* c,const Rules& rules,
    std::span<const afw_native_targets::Slot> slots,std::string_view name,const UploadReader& reader,BloomUpload& upload){
    if(!rules.bloomFilters||!rules.hdrReduction)return false;
    Ptr<ID3D11ShaderResourceView> srv;c->PSGetShaderResources(0,1,&srv);
    Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11DepthStencilView> dsv;c->OMGetRenderTargets(1,&rtv,&dsv);
    auto src=Texture(srv.Get()),dst=Texture(rtv.Get());if(!src||!dst||dsv)return false;
    afw_compact_resources::Allocation a,b;
    if(!rules.Resolve(slots,src.Get(),a,true)||!rules.Resolve(slots,dst.Get(),b,true)||
       a.rule.key.kind!=afw_compact_targets::Kind::Color||b.rule.key.kind!=afw_compact_targets::Kind::Color||
       !((name=="bloom_vertical"&&a.rule.key.id==26&&b.rule.key.id==22)||
         (name=="bloom_horizontal"&&a.rule.key.id==22&&b.rule.key.id==24)))return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};srv->GetDesc(&vd);
    if(vd.Format!=DXGI_FORMAT_R11G11B10_FLOAT||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
       vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1)return false;
    Ptr<ID3D11SamplerState> sampler;c->PSGetSamplers(0,1,&sampler);if(!sampler)return false;
    D3D11_SAMPLER_DESC sd{};sampler->GetDesc(&sd);
    if((unsigned(sd.Filter)&~0x15u)||sd.AddressU!=D3D11_TEXTURE_ADDRESS_CLAMP||sd.AddressV!=D3D11_TEXTURE_ADDRESS_CLAMP)return false;
    Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));UINT first=0,count=4096;
    if(c1)c1->PSGetConstantBuffers1(2,1,&upload.buffer,&first,&count);else c->PSGetConstantBuffers(2,1,&upload.buffer);
    const auto bytes=upload.buffer?reader(upload.buffer.Get()):nullptr;
    if(!bytes||first||count<19||bytes->size()!=sizeof(upload.values))return false;
    memcpy(upload.values.data(),bytes->data(),bytes->size());
    for(auto v:upload.values)if(!std::isfinite(v))return false;
    upload.nativeWidth=a.rule.native.Width;return true;
}
// These exact stripped shaders never read c18; their 15 taps occupy c3..c17.
// Preserve every native byte except that unused vector in an owned CB. Native
// resources and the original constant-buffer contents remain untouched.
class BloomConstants {
    Ptr<ID3D11Buffer> owned_,previous_;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11DeviceContext1> context1_;
    UINT first_=0,count_=4096;
public:
    bool Begin(ID3D11DeviceContext* c,const BloomUpload& upload,unsigned eye){
        if(context_||!upload.buffer||!upload.nativeWidth||eye>1)return false;
        if(!owned_){Ptr<ID3D11Device> d;c->GetDevice(&d);D3D11_BUFFER_DESC bd{};
            bd.ByteWidth=sizeof(upload.values);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(FAILED(d->CreateBuffer(&bd,nullptr,&owned_)))return false;}
        auto values=upload.values;const float compact=float((upload.nativeWidth+1)/2);
        values[72]=upload.nativeWidth/compact;values[73]=1;
        values[74]=-float(eye*(upload.nativeWidth/2))/compact;values[75]=0;
        Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        if(c1)c1->PSGetConstantBuffers1(2,1,&previous_,&first_,&count_);else c->PSGetConstantBuffers(2,1,&previous_);
        if(previous_!=upload.buffer){previous_.Reset();return false;}
        c->UpdateSubresource(owned_.Get(),0,nullptr,values.data(),0,0);
        auto raw=owned_.Get();c->PSSetConstantBuffers(2,1,&raw);context_=c;context1_=c1;return true;
    }
    void End(){if(!context_)return;auto raw=previous_.Get();
        if(context1_)context1_->PSSetConstantBuffers1(2,1,&raw,&first_,&count_);else context_->PSSetConstantBuffers(2,1,&raw);
        previous_.Reset();context1_.Reset();context_.Reset();}
    ~BloomConstants(){End();}
};
}
