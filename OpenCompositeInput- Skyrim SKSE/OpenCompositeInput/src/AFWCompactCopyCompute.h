#pragma once
#include "AFWCompactDepthStream.h"
#include "AFWCompactNativePost.h"

namespace afw_compact_trial {
// Native copy-shader bridge from deferred MAIN to the fog/reflection input.
// The same verified DXBC executes over one-eye dimensions. It does not sample
// or crop the native MAIN image, and cannot turn a poisoned source valid.
inline bool DepthStream::CopyCompute(ID3D11DeviceContext* c,const Rules& rules,
    std::span<const afw_native_targets::Slot> slots,const Program& program,const JSON& command,const UploadReader& reader){
    Ptr<ID3D11ShaderResourceView> source;c->CSGetShaderResources(0,1,&source);
    Ptr<ID3D11UnorderedAccessView> output;c->CSGetUnorderedAccessViews(0,1,&output);
    auto src=Texture(source.Get()),dst=Texture(output.Get());
    auto target=[&](ID3D11Texture2D* t,UINT id){return t&&std::any_of(slots.begin(),slots.end(),[&](const auto& s){
        return s.kind==afw_native_targets::Kind::Color&&s.id==id&&s.texture.Get()==t;});};
    if(!target(src.Get(),1)||!target(dst.Get(),113)){
        if(dst&&valid_.contains(dst.Get()))Fail(dst.Get(),"copy_compute_unregistered_target");return false;
    }
    JSON label={{"event","connected_compute"},{"kernel","copy_region"},{"command",command},{"success",false},
        {"nativeSeedTargets",JSON::array()},{"connectedInputTargets",JSON::array({{{"kind",0},{"target",1}}})},
        {"outputTargets",JSON::array({113})},{"performanceMeasured",false},{"connectedFrame",false}};
    witness_={{"command",command},{"kernel","copy_region"}};
    auto reject=[&](const char* why){Fail(dst.Get(),why);label["reason"]=why;computeEvents_.push_back(label);return false;};
    if(!Own(dst.Get(),rules,slots)||!Ready(src.Get())||!computeOutputs_.empty())return reject("copy_compute_provenance");
    if(command.value("kind",std::string())!="Dispatch"||command.value("groups",std::vector<UINT>{})!=
        std::vector<UINT>{(rules.width+7)/8,(rules.height+7)/8,1})return reject("copy_compute_coverage");
    const auto queryState=afw_native_mirror::QueryGuard::Inspect(c);
    if(queryState.Blocked()){
        label["queryState"]=afw_native_mirror::QueryGuard::Describe(queryState);
        return reject("copy_compute_query");
    }
    Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate)return reject("copy_compute_predicate");
    Ptr<ID3D11ComputeShader> native;UINT classes=0;c->CSGetShader(&native,nullptr,&classes);
    Digest hash{};if(!native||classes||!afw_compact_shader::Hash(program.original,hash)||afw_compact_shader::Hex(hash)!=
        "dc0fd6b7c9b85ee86edae933d8cfbd354b8cb2377311c53017003da9efee2ed8"||
        !afw_compact_shader::NoteCreation(native.Get(),afw_compact_shader::Stage::Compute,program.original))return reject("copy_compute_identity");
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};source->GetDesc(&sd);D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};output->GetDesc(&ud);
    if(sd.Format!=DXGI_FORMAT_R11G11B10_FLOAT||ud.Format!=sd.Format||sd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
        sd.Texture2D.MostDetailedMip||sd.Texture2D.MipLevels!=1||ud.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||ud.Texture2D.MipSlice)return reject("copy_compute_views");
    for(UINT i=1;i<8;++i){Ptr<ID3D11UnorderedAccessView> extra;c->CSGetUnorderedAccessViews(i,1,&extra);if(extra)return reject("copy_compute_extra_output");}
    Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
    if(c1)c1->CSGetConstantBuffers1(0,1,&cb,&first,&count);else c->CSGetConstantBuffers(0,1,&cb);
    const auto bytes=cb?reader(cb.Get()):nullptr;if(!bytes)return reject("copy_compute_upload");
    Ptr<ID3D11Device> d;c->GetDevice(&d);afw_compact_native_post::Program pass;
    if(!pass.Prepare(d.Get(),native.Get(),program.original,{hash,afw_compact_native_post::Pass::CopyRegion},UINT(bytes->size())))return reject("copy_compute_prepare");
    afw_compact_resources::Inputs reads;reads.stage[2].set(0);
    for(auto eye:eyes_){
        phaseStores_[eye].Flush(maps_[eye].Texture(src.Get()));phaseStores_[eye].Invalidate(maps_[eye].Texture(dst.Get()));
        afw_compact_resources::BindingScope bindings;if(!bindings.Begin(c,maps_[eye],generation_,reads,true))return reject("copy_compute_bindings");
        afw_compact_work::Dispatch plan;
        if(!pass.Begin(c,{generation_,eye,eye},{{rules.width,rules.height},{rules.width,rules.height}},
            {cb.Get(),first,count,*bytes},plan))return reject("copy_compute_begin");
        c->Dispatch(plan.x,plan.y,plan.z);pass.End();bindings.End();++computeDispatches_;
        label["compactGroups"]={plan.x,plan.y,plan.z};
    }
    valid_[dst.Get()]=true;computeOrigins_[dst.Get()]="copy_region";label["success"]=true;++commandWrites_[dst.Get()];
    computeEvents_.push_back(label);computePending_=label;computeOutputs_={dst};return true;
}
}
