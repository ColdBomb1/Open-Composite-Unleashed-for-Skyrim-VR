#pragma once
#include "AFWCompactRasterPass.h"
#include "AFWCompactNativePost.h"

// These exact native programs encode stereo layout in their instructions.
// Their prepared variants separate image coordinates from physical camera.
// No native shader bytecode, engine constant buffer, or IA data is modified.
// Callers still own whole-pipeline readiness and fresh CPU upload provenance.
namespace afw_compact_native_raster {
using afw_compact_shader::Ptr;
using afw_compact_shader::Digest;
using Bytes=std::span<const uint8_t>;
inline bool Identity(Bytes code,const char* expected){Digest h{};return afw_compact_shader::Hash(code,h)&&afw_compact_shader::Hex(h)==expected;}
inline bool Pair(const std::array<Bytes,2>& code,const std::array<Digest,2>& expected){
    for(unsigned eye=0;eye<2;++eye){Digest h{};if(!afw_compact_shader::Nonzero(expected[eye])||
        !afw_compact_shader::Hash(code[eye],h)||h!=expected[eye])return false;}return expected[0]!=expected[1];
}
inline bool SimplePipeline(ID3D11DeviceContext* c){
    UINT classes=0;Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
    c->GSGetShader(&gs,nullptr,&classes);if(gs||classes)return false;
    c->HSGetShader(&hs,nullptr,&classes);if(hs||classes)return false;
    c->DSGetShader(&ds,nullptr,&classes);if(ds||classes)return false;
    std::array<ID3D11Buffer*,4> output{};c->SOGetTargets(UINT(output.size()),output.data());bool active=false;
    for(auto b:output)if(b){active=true;b->Release();}return !active;
}
class Reflections {
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11PixelShader> native_;
    std::array<Ptr<ID3D11PixelShader>,2> camera_;
    Ptr<ID3D11DeviceContext> context_;
    afw_compact_raster::GeometryLease geometry_;
public:
    Reflections()=default;Reflections(const Reflections&)=delete;Reflections& operator=(const Reflections&)=delete;
    bool Prepare(ID3D11Device* d,ID3D11PixelShader* native,Bytes original,const std::array<Bytes,2>& variants,const std::array<Digest,2>& hashes){
        if(device_||!d||!native||!Identity(original,"fa0203615c6d61efb4395b6163fbfc36ce3c901d35569eb6cb18d916a9037fe6")||!Pair(variants,hashes))return false;
        Ptr<ID3D11Device> owner;native->GetDevice(&owner);if(owner.Get()!=d)return false;
        std::array<Ptr<ID3D11PixelShader>,2> pair;
        for(unsigned eye=0;eye<2;++eye)if(FAILED(d->CreatePixelShader(variants[eye].data(),variants[eye].size(),nullptr,&pair[eye])))return false;
        device_=d;native_=native;camera_=pair;return true;
    }
    bool Begin(ID3D11DeviceContext* c,const afw_compact_work::Frame& frame,afw_compact_raster::NativeExtent nativeOutput){
        if(!device_||context_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!frame.Valid())return false;
        Ptr<ID3D11Device> d;c->GetDevice(&d);if(d!=device_||!SimplePipeline(c))return false;
        Ptr<ID3D11PixelShader> ps;UINT classes=0;c->PSGetShader(&ps,nullptr,&classes);if(ps!=native_||classes)return false;
        std::array<ID3D11ShaderResourceView*,4> views{};std::array<Ptr<ID3D11ShaderResourceView>,4> hold;
        c->PSGetShaderResources(0,4,views.data());for(unsigned i=0;i<4;++i)hold[i].Attach(views[i]);
        for(auto view:views){afw_compact_work::Extent e{};
            if(!afw_compact_work::Query(view,frame.generation,e)||e.storage!=afw_compact_work::Storage::CompactScene)return false;}
        afw_compact_work::Extent out{};if(!geometry_.Begin(c,frame,nativeOutput,out))return false;
        context_=c;c->PSSetShader(camera_[frame.physicalEye].Get(),nullptr,0);return true;
    }
    void End(){if(context_){context_->PSSetShader(native_.Get(),nullptr,0);geometry_.End();context_.Reset();}}
    ~Reflections(){End();}
};

class Occlusion {
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11VertexShader> native_;
    Ptr<ID3D11PixelShader> pixel_;
    std::array<Ptr<ID3D11VertexShader>,2> camera_;
    Ptr<ID3D11DeviceContext> context_;
    afw_compact_raster::GeometryLease geometry_;
public:
    Occlusion()=default;Occlusion(const Occlusion&)=delete;Occlusion& operator=(const Occlusion&)=delete;
    bool Prepare(ID3D11Device* d,ID3D11VertexShader* native,Bytes original,ID3D11PixelShader* pixel,Bytes originalPS,
                 const std::array<Bytes,2>& variants,const std::array<Digest,2>& hashes){
        if(device_||!d||!native||!pixel||!Identity(original,"ca531f29219dd4705b604ed978443871d69711b4eeccbd81a8ac1c2097bd0800")||
           !Identity(originalPS,"2940ecf6d70576bbbc922e116ccc5c62d9dc4c4f9173e818e5c5923b0b12bf84")||!Pair(variants,hashes))return false;
        Ptr<ID3D11Device> owner;native->GetDevice(&owner);if(owner.Get()!=d)return false;pixel->GetDevice(&owner);if(owner.Get()!=d)return false;
        std::array<Ptr<ID3D11VertexShader>,2> pair;
        for(unsigned eye=0;eye<2;++eye)if(FAILED(d->CreateVertexShader(variants[eye].data(),variants[eye].size(),nullptr,&pair[eye])))return false;
        device_=d;native_=native;pixel_=pixel;camera_=pair;return true;
    }
    afw_compact_instances::Plan Begin(ID3D11DeviceContext* c,const afw_compact_work::Frame& frame,
        afw_compact_raster::NativeExtent nativeOutput,afw_compact_instances::Draw draw,const afw_compact_native_post::Upload& stereo){
        if(!device_||context_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!frame.Valid()||
           draw.instances<2||(draw.instances&1)||!stereo.buffer)return {};
        Ptr<ID3D11Device> d;c->GetDevice(&d);if(d!=device_||!SimplePipeline(c))return {};
        UINT classes=0;Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;c->VSGetShader(&vs,nullptr,&classes);if(vs!=native_||classes)return {};
        c->PSGetShader(&ps,nullptr,&classes);if(ps!=pixel_||classes)return {};
        Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
        if(c1)c1->VSGetConstantBuffers1(13,1,&cb,&first,&count);else c->VSGetConstantBuffers(13,1,&cb);
        D3D11_BUFFER_DESC bd{};stereo.buffer->GetDesc(&bd);
        if(cb.Get()!=stereo.buffer||first!=stereo.firstConstant||count!=stereo.constantCount||bd.ByteWidth!=stereo.bytes.size()||
           count<3||first>stereo.bytes.size()/16||size_t(first)*16+48>stereo.bytes.size())return {};
        float enabled=0;memcpy(&enabled,stereo.bytes.data()+size_t(first)*16+4,4);if(enabled!=1.f)return {};
        Ptr<ID3D11ShaderResourceView> boxes;Ptr<ID3D11UnorderedAccessView> result;c->VSGetShaderResources(0,1,&boxes);
        c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,1,&result);
        if(!boxes||!result)return {};
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};boxes->GetDesc(&sd);result->GetDesc(&ud);
        if(sd.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER||ud.ViewDimension!=D3D11_UAV_DIMENSION_BUFFER||
           sd.Format!=DXGI_FORMAT_UNKNOWN||ud.Format!=DXGI_FORMAT_UNKNOWN||ud.Buffer.Flags||
           sd.Buffer.NumElements<draw.instances/2||ud.Buffer.NumElements<draw.instances/2)return {};
        Ptr<ID3D11Resource> sr,ur;Ptr<ID3D11Buffer> sb,ub;boxes->GetResource(&sr);result->GetResource(&ur);
        if(FAILED(sr.As(&sb))||FAILED(ur.As(&ub))||sb==ub)return {};
        D3D11_BUFFER_DESC sbd{},ubd{};sb->GetDesc(&sbd);ub->GetDesc(&ubd);
        if(sbd.StructureByteStride!=64||ubd.StructureByteStride!=4)return {};
        afw_compact_work::Extent out{};if(!geometry_.Begin(c,frame,nativeOutput,out))return {};
        context_=c;c->VSSetShader(camera_[frame.physicalEye].Get(),nullptr,0);
        // SV_InstanceID starts at zero independently of StartInstanceLocation;
        // the latter is an IA record offset and is preserved, not halved.
        return {true,{draw.instances/2,draw.firstInstance}};
    }
    void End(){if(context_){context_->VSSetShader(native_.Get(),nullptr,0);geometry_.End();context_.Reset();}}
    ~Occlusion(){End();}
};
}
