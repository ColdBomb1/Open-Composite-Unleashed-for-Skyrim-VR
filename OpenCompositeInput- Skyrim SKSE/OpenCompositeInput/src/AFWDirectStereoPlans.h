#pragma once
#include "AFWDirectStereoDraw.h"
#include "AFWUIShaderCapture.h"
#include <memory>
#include <tuple>

namespace afw_direct {
// Native objects are retained by prepared plans (and failed keys), so pointer
// reuse cannot select an old plan after a shader-cache reload. The immutable
// executable digest is matched once on first use. Every Begin still uses the
// actual current bindings and current frame's admission; cached success never
// grants target or resource ownership.
class StereoPlans {
public:
    struct Program {
        afw_compact_shader::Bytes native;
        std::array<afw_compact_shader::Code,2> cameras;
    };
    enum class Result { UnknownProgram, UnsupportedLayout, Prepared, Cached, Capacity };
    struct Lookup {StereoDraw* plan=nullptr;Result result=Result::UnknownProgram;};
    struct Counts {uint64_t prepared=0,hits=0,rejected=0,unknown=0,capacity=0;};
private:
    struct Key {
        ID3D11VertexShader* vertex;
        ID3D11InputLayout* layout;
        ID3D11RasterizerState* raster;
        auto operator<=>(const Key&)const=default;
    };
    struct Entry {
        Ptr<ID3D11VertexShader> vertex;
        Ptr<ID3D11InputLayout> layout;
        Ptr<ID3D11RasterizerState> raster;
        std::unique_ptr<StereoDraw> plan;
        Result result=Result::UnknownProgram;
    };
    Ptr<ID3D11Device> device_;
    std::map<afw_compact_shader::Digest,Program> programs_;
    std::map<Key,Entry> plans_;
    size_t capacity_;
    Counts counts_;
public:
    explicit StereoPlans(size_t capacity=512):capacity_(capacity){}
    Counts Statistics()const noexcept{return counts_;}
    size_t Size()const noexcept{return plans_.size();}
    // Called at startup, not inside a draw. Failed input cannot install a
    // partial camera pair. This accepts only the separately reproduced native
    // coordinate manifest, never the compact-image shader manifest.
    bool Add(ID3D11Device* device,Program program){
        if(!device||!plans_.empty()||programs_.size()>=256||
            (device_&&device_.Get()!=device))return false;
        const auto& a=program.cameras[0];const auto& b=program.cameras[1];
        afw_compact_shader::Digest native{};
        if(!afw_compact_shader::Hash(program.native,native)||!a.key.Valid()||a.key!=b.key||
            a.eye!=0||b.eye!=1||a.key.stage!=afw_compact_shader::Stage::Vertex||a.key.nativeCode!=native||
            a.bytes.empty()||b.bytes.empty()||programs_.contains(native))return false;
        device_=device;programs_.emplace(native,std::move(program));return true;
    }
    Lookup FindOrPrepare(ID3D11DeviceContext* c){
        if(!device_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return {};
        Ptr<ID3D11Device> owner;c->GetDevice(&owner);if(owner!=device_)return {};
        Entry e;UINT classes=0;c->VSGetShader(&e.vertex,nullptr,&classes);
        if(!e.vertex||classes)return {};
        c->IAGetInputLayout(&e.layout);c->RSGetState(&e.raster);
        const Key key{e.vertex.Get(),e.layout.Get(),e.raster.Get()};
        if(auto found=plans_.find(key);found!=plans_.end()){
            ++counts_.hits;return {found->second.plan.get(),found->second.plan?Result::Cached:found->second.result};}
        if(plans_.size()>=capacity_){++counts_.capacity;return {nullptr,Result::Capacity};}
        // Match the retained public creation bytecode, not a shader name or
        // shortened diagnostic fingerprint. Quota misses remain native.
        UINT size=0;
        bool observed=SUCCEEDED(e.vertex->GetPrivateData(afw_ui_capture::Bytecode,&size,nullptr))&&size>0&&size<=512*1024;
        afw_compact_shader::Bytes code(observed?size:0);
        observed=observed&&SUCCEEDED(e.vertex->GetPrivateData(afw_ui_capture::Bytecode,&size,code.data()))&&size==code.size();
        afw_compact_shader::Digest digest{};
        observed=observed&&afw_compact_shader::Hash(code,digest);
        auto program=programs_.find(digest);
        if(!observed||program==programs_.end()||code!=program->second.native){++counts_.unknown;e.result=Result::UnknownProgram;}
        else {
            std::array<afw_input_layout::Element,32> metadata{};size=sizeof(metadata);
            bool valid=e.layout&&SUCCEEDED(e.layout->GetPrivateData(afw_input_layout::Layout,&size,metadata.data()))&&
                size>0&&size<=sizeof(metadata)&&size%sizeof(metadata[0])==0;
            std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
            if(valid)for(UINT i=0;i<size/sizeof(metadata[0]);++i){const auto& v=metadata[i];
                if(!memchr(v.semantic,0,sizeof(v.semantic))){valid=false;break;}
                elements.push_back({v.semantic,v.index,DXGI_FORMAT(v.format),v.slot,v.offset,D3D11_INPUT_CLASSIFICATION(v.classification),v.step});}
            auto next=std::make_unique<StereoDraw>();
            if(valid&&next->Prepare(device_.Get(),e.vertex.Get(),e.layout.Get(),e.raster.Get(),elements,
                program->second.native,program->second.cameras)){
                e.plan=std::move(next);e.result=Result::Prepared;++counts_.prepared;
            }else {e.result=Result::UnsupportedLayout;++counts_.rejected;}
        }
        auto [it,inserted]=plans_.emplace(key,std::move(e));return {it->second.plan.get(),it->second.result};
    }
};
}
