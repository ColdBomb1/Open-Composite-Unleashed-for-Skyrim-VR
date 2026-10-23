#pragma once
#include "AFWCompactNativePost.h"
#include "AFWCompactRasterPass.h"

// Native occlusion depth reduction keeps its original sixteen-sample maximum.
// Only the four normalized texel offsets in b2[3] change with source storage.
// The caller owns current upload provenance and the creation epoch.
namespace afw_compact_native_depth {
using afw_compact_shader::Ptr;
using Upload=afw_compact_native_post::Upload;
class Pass {
    Ptr<ID3D11PixelShader> native_;
    Ptr<ID3D11Buffer> owned_,previous_;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11DeviceContext1> context1_;
    afw_compact_raster::GeometryLease geometry_;
    std::vector<uint8_t> bytes_;
    UINT first_=0,count_=0;
    bool prepared_=false,active_=false;
public:
    Pass()=default;Pass(const Pass&)=delete;Pass& operator=(const Pass&)=delete;
    bool Prepare(ID3D11Device* d,ID3D11PixelShader* native,std::span<const uint8_t> code,UINT uploadBytes){
        if(prepared_||!d||!native||uploadBytes<64||uploadBytes>65536||uploadBytes%16)return false;
        afw_compact_shader::Digest h{};
        if(!afw_compact_shader::Hash(code,h)||afw_compact_shader::Hex(h)!=
           "bf7d11156e6a5672f893322b95800528cb45b614024d0239fcc22edad5b093c3")return false;
        Ptr<ID3D11Device> owner;native->GetDevice(&owner);if(owner.Get()!=d)return false;
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=uploadBytes;bd.Usage=D3D11_USAGE_DYNAMIC;
        bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        Ptr<ID3D11Buffer> owned;if(FAILED(d->CreateBuffer(&bd,nullptr,&owned)))return false;
        native_=native;owned_=owned;bytes_.resize(uploadBytes);prepared_=true;return true;
    }
    bool Begin(ID3D11DeviceContext* c,const afw_compact_work::Frame& frame,
               afw_compact_constants::Image nativeInput,afw_compact_raster::NativeExtent nativeOutput,const Upload& upload){
        if(!prepared_||active_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!frame.Valid()||
           !nativeInput.width||!nativeInput.height||nativeInput.originX||nativeInput.originY||
           !upload.buffer||upload.bytes.size()!=bytes_.size())return false;
        Ptr<ID3D11Device> d,owner;c->GetDevice(&d);owned_->GetDevice(&owner);if(d!=owner)return false;
        UINT classes=0;Ptr<ID3D11PixelShader> ps;c->PSGetShader(&ps,nullptr,&classes);if(ps!=native_||classes)return false;
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,&classes);if(gs||classes)return false;
        c->HSGetShader(&hs,nullptr,&classes);if(hs||classes)return false;
        c->DSGetShader(&ds,nullptr,&classes);if(ds||classes)return false;
        Ptr<ID3D11ShaderResourceView> input;c->PSGetShaderResources(0,1,&input);afw_compact_work::Extent e{};
        if(!afw_compact_work::Query(input.Get(),frame.generation,e)||e.storage!=afw_compact_work::Storage::CompactScene)return false;
        // This exact program only writes depth. A color target is a different
        // pass, even if the source dimensions happen to match.
        std::array<ID3D11RenderTargetView*,8> colors{};Ptr<ID3D11DepthStencilView> depth;
        c->OMGetRenderTargets(UINT(colors.size()),colors.data(),&depth);bool color=false;
        for(auto view:colors)if(view){color=true;view->Release();}if(color||!depth)return false;
        Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));Ptr<ID3D11Buffer> old;UINT first=0,count=4096;
        if(c1)c1->PSGetConstantBuffers1(2,1,&old,&first,&count);else c->PSGetConstantBuffers(2,1,&old);
        D3D11_BUFFER_DESC bd{};upload.buffer->GetDesc(&bd);
        if(old.Get()!=upload.buffer||first!=upload.firstConstant||count!=upload.constantCount||bd.ByteWidth!=upload.bytes.size()||
           first>upload.bytes.size()/16||count<4||size_t(first)*16+64>upload.bytes.size())return false;
        std::copy(upload.bytes.begin(),upload.bytes.end(),bytes_.begin());
        const float scale[2]{float(nativeInput.width)/e.width,float(nativeInput.height)/e.height};
        for(UINT i=0;i<4;++i){const size_t at=size_t(first)*16+48+i*4;float value;
            memcpy(&value,bytes_.data()+at,4);value*=scale[i%2];if(!std::isfinite(value))return false;memcpy(bytes_.data()+at,&value,4);}
        afw_compact_work::Extent out{};if(!geometry_.Begin(c,frame,nativeOutput,out))return false;
        D3D11_MAPPED_SUBRESOURCE mapped{};if(FAILED(c->Map(owned_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped))){geometry_.End();return false;}
        memcpy(mapped.pData,bytes_.data(),bytes_.size());c->Unmap(owned_.Get(),0);
        context_=c;context1_=c1;previous_=old;first_=first;count_=count;active_=true;
        auto raw=owned_.Get();if(c1&&(first||count!=4096))c1->PSSetConstantBuffers1(2,1,&raw,&first_,&count_);else c->PSSetConstantBuffers(2,1,&raw);
        return true;
    }
    void End(){if(active_){auto raw=previous_.Get();
        if(context1_&&(first_||count_!=4096))context1_->PSSetConstantBuffers1(2,1,&raw,&first_,&count_);else context_->PSSetConstantBuffers(2,1,&raw);
        geometry_.End();previous_.Reset();context1_.Reset();context_.Reset();active_=false;}}
    ~Pass(){End();}
};
}
