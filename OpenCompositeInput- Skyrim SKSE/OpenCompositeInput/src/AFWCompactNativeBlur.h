#pragma once
#include "AFWCompactRasterPass.h"
#include "AFWCompactNativePost.h"

// Stateless native fifteen-tap blur/bloom adapter. A prepared shader replaces
// only this exact original program; independent/UI draws retain their original
// code. Creation ownership and current CPU upload provenance belong to the
// pipeline owner, not to this one-draw lease.
namespace afw_compact_native_blur {
using afw_compact_shader::Ptr;
using afw_compact_shader::Digest;
using Upload=afw_compact_native_post::Upload;
class Pass {
    Ptr<ID3D11PixelShader> native_,compact_;
    Ptr<ID3D11Buffer> owned_,previous_;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11DeviceContext1> context1_;
    afw_compact_raster::GeometryLease geometry_;
    std::vector<uint8_t> rewritten_;
    UINT first_=0,count_=0;
    bool bloom_=false,prepared_=false,active_=false;
public:
    Pass()=default;Pass(const Pass&)=delete;Pass& operator=(const Pass&)=delete;
    bool Prepare(ID3D11Device* d,ID3D11PixelShader* native,std::span<const uint8_t> original,
                 std::span<const uint8_t> replacement,const Digest& replacementHash,UINT uploadBytes){
        if(prepared_||!d||!native||uploadBytes<304||uploadBytes>65536||uploadBytes%16)return false;
        Digest hash{};if(!afw_compact_shader::Hash(original,hash))return false;
        const auto hex=afw_compact_shader::Hex(hash);
        const bool bloom=hex=="101a41414554a1bf106a7ec4d2fb7c0d6485bd269013455015afd25b994d07c1";
        if(!bloom&&hex!="ca4869ffe8d269be5463fab1e994d5cb849d2b42efbf8a1f727311de204e05a2")return false;
        if(!afw_compact_shader::Hash(replacement,hash)||hash!=replacementHash)return false;
        Ptr<ID3D11Device> owner;native->GetDevice(&owner);if(owner.Get()!=d)return false;
        Ptr<ID3D11PixelShader> ps;if(FAILED(d->CreatePixelShader(replacement.data(),replacement.size(),nullptr,&ps)))return false;
        // The replacement keeps the native slots; b12 and b2 camera/material
        // payloads remain owned by the original engine upload, except offsets.
        const auto decl=afw_shader_declarations::Prepare(replacement);
        std::set<std::pair<unsigned,unsigned>> bindings;
        for(const auto& b:decl.bindings)bindings.insert({unsigned(b.kind),b.slot});
        std::set<std::pair<unsigned,unsigned>> expected{{0,2},{0,12},{1,0},{3,0}};
        if(bloom){expected.insert({1,1});expected.insert({3,1});}
        if(!decl.valid||bindings!=expected)return false;
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=uploadBytes;bd.Usage=D3D11_USAGE_DYNAMIC;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        Ptr<ID3D11Buffer> buffer;if(FAILED(d->CreateBuffer(&bd,nullptr,&buffer)))return false;
        native_=native;compact_=ps;owned_=buffer;rewritten_.resize(uploadBytes);bloom_=bloom;prepared_=true;return true;
    }
    bool Begin(ID3D11DeviceContext* c,const afw_compact_work::Frame& frame,
        afw_compact_constants::Image nativeInput,afw_compact_raster::NativeExtent nativeOutput,const Upload& upload){
        if(!prepared_||active_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!frame.Valid()||!nativeInput.width||!nativeInput.height||
           nativeInput.originX||nativeInput.originY||!upload.buffer||upload.bytes.size()!=rewritten_.size())return false;
        Ptr<ID3D11Device> d,owner;c->GetDevice(&d);owned_->GetDevice(&owner);if(d!=owner)return false;
        Ptr<ID3D11PixelShader> ps;UINT classes=0;c->PSGetShader(&ps,nullptr,&classes);if(ps!=native_||classes)return false;
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,&classes);if(gs||classes)return false;
        c->HSGetShader(&hs,nullptr,&classes);if(hs||classes)return false;
        c->DSGetShader(&ds,nullptr,&classes);if(ds||classes)return false;
        Ptr<ID3D11ShaderResourceView> srv;c->PSGetShaderResources(0,1,&srv);afw_compact_work::Extent input{};
        if(!afw_compact_work::Query(srv.Get(),frame.generation,input)||input.storage!=afw_compact_work::Storage::CompactScene)return false;
        if(bloom_){Ptr<ID3D11ShaderResourceView> lum;c->PSGetShaderResources(1,1,&lum);afw_compact_work::Extent e{};
            if(!afw_compact_work::Query(lum.Get(),frame.generation,e)||e.storage!=afw_compact_work::Storage::CompactScene)return false;}
        Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));Ptr<ID3D11Buffer> old;UINT first=0,count=4096;
        if(c1)c1->PSGetConstantBuffers1(2,1,&old,&first,&count);else c->PSGetConstantBuffers(2,1,&old);
        D3D11_BUFFER_DESC bd{};upload.buffer->GetDesc(&bd);
        if(old.Get()!=upload.buffer||first!=upload.firstConstant||count!=upload.constantCount||bd.ByteWidth!=upload.bytes.size()||
            first>upload.bytes.size()/16||count<19||size_t(first)*16+304>upload.bytes.size())return false;
        std::copy(upload.bytes.begin(),upload.bytes.end(),rewritten_.begin());
        const float scale[2]{float(nativeInput.width)/input.width,float(nativeInput.height)/input.height};
        for(UINT tap=0;tap<15;++tap)for(UINT axis=0;axis<2;++axis){const size_t at=size_t(first)*16+(3+tap)*16+axis*4;
            float value;memcpy(&value,rewritten_.data()+at,4);value*=scale[axis];if(!std::isfinite(value))return false;memcpy(rewritten_.data()+at,&value,4);}
        afw_compact_work::Extent out{};if(!geometry_.Begin(c,frame,nativeOutput,out))return false;
        D3D11_MAPPED_SUBRESOURCE m{};if(FAILED(c->Map(owned_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m))){geometry_.End();return false;}
        memcpy(m.pData,rewritten_.data(),rewritten_.size());c->Unmap(owned_.Get(),0);
        context_=c;context1_=c1;previous_=old;first_=first;count_=count;active_=true;
        auto raw=owned_.Get();if(c1&&(first||count!=4096))c1->PSSetConstantBuffers1(2,1,&raw,&first_,&count_);else c->PSSetConstantBuffers(2,1,&raw);
        c->PSSetShader(compact_.Get(),nullptr,0);return true;
    }
    void End(){if(active_){context_->PSSetShader(native_.Get(),nullptr,0);auto raw=previous_.Get();
        if(context1_&&(first_||count_!=4096))context1_->PSSetConstantBuffers1(2,1,&raw,&first_,&count_);else context_->PSSetConstantBuffers(2,1,&raw);
        geometry_.End();previous_.Reset();context1_.Reset();context_.Reset();active_=false;}}
    ~Pass(){End();}
};
}
