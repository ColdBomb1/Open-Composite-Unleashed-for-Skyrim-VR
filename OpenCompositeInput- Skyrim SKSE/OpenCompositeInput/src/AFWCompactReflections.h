#pragma once
#include "AFWCompactDepthStream.h"
#include "AFWCompactNativePost.h"

namespace afw_compact_trial {
inline bool ReflectionDrawContract(ID3D11DeviceContext* c,const Rules& rules,
    std::span<const afw_native_targets::Slot> slots,const PostContract& post,const UploadReader& reader,
    JSON& details){
    details={{"pass",post.name},{"inputs",JSON::array()}};
    auto reject=[&](const char* why){details["reason"]=why;return false;};
    if(!rules.reflections)return reject("disabled");
    const bool down=post.name=="normal_downsample";
    if(!down&&post.name!="ssr_raytrace")return reject("unknown_pass");
    Ptr<ID3D11RenderTargetView> output;Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(1,&output,&depth);
    auto dst=Texture(output.Get());afw_compact_resources::Allocation a;
    if(!dst||depth)return reject("output_binding");
    if(!rules.Resolve(slots,dst.Get(),a,true))return reject("output_allocation");
    details["outputTarget"]=a.rule.key.id;
    if(a.rule.key.id!=(down?6u:110u))return reject("output_target");
    for(UINT i=0;i<(down?1u:4u);++i){
        Ptr<ID3D11ShaderResourceView> view;c->PSGetShaderResources(i,1,&view);auto src=Texture(view.Get());
        details["checkingInputSlot"]=i;
        if(!src||src==dst)return reject("input_binding");
        if(!rules.Resolve(slots,src.Get(),a,true))return reject("input_allocation");
        details["inputs"].push_back({{"slot",i},{"kind",unsigned(a.rule.key.kind)},{"target",a.rule.key.id}});
        if(down){if(a.rule.key.kind!=afw_compact_targets::Kind::Color||(a.rule.key.id!=4&&a.rule.key.id!=5))return reject("normal_source");}
        else if(unsigned(a.rule.key.kind)!=(i==2?1u:0u)||a.rule.key.id!=std::array<UINT,4>{6,1,0,3}[i])return reject("ray_source");
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};view->GetDesc(&vd);
        if(vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1)return reject("input_view");
    }
    Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
    if(c1)c1->PSGetConstantBuffers1(2,1,&cb,&first,&count);else c->PSGetConstantBuffers(2,1,&cb);
    auto bytes=cb?reader(cb.Get()):nullptr;
    details["constants"]={{"bound",bool(cb)},{"first",first},{"count",count},{"bytes",bytes?bytes->size():0}};
    if(!bytes||first||count<(down?17u:2u)||bytes->size()<(down?272u:32u))return reject("constant_upload");
    if(down){
        float texel[2]{};uint32_t samples=0;memcpy(texel,bytes->data(),8);memcpy(&samples,bytes->data()+8,4);
        details["samples"]=samples;details["texelSize"]={texel[0],texel[1]};
        if(!samples||samples>16||!std::isfinite(texel[0])||!std::isfinite(texel[1])||
            std::abs(texel[0]*rules.width-1.f)>.00001f||std::abs(texel[1]*rules.height-1.f)>.00001f)return reject("texel_or_sample_count");
        for(UINT i=0;i<samples*4;++i){float v;memcpy(&v,bytes->data()+16+i*4,4);if(!std::isfinite(v))return reject("nonfinite_tap");}
    }else{
        for(UINT i=0;i<7;++i){float v;memcpy(&v,bytes->data()+i*4,4);if(!std::isfinite(v))return reject("nonfinite_ray_parameter");}
    }
    details["reason"]="accepted";return true;
}

// Qualified native Gaussian bytecode; only its owned size upload and dispatch
// change. Never substitute a native reflection image if a producer is missing.
inline bool DepthStream::ReflectionBlur(ID3D11DeviceContext* c,const Rules& rules,
    std::span<const afw_native_targets::Slot> slots,const Program& program,const JSON& command,const UploadReader& reader){
    const bool horizontal=program.connectedCompute=="ssr_blur_h";
    Ptr<ID3D11ShaderResourceView> source;c->CSGetShaderResources(0,1,&source);
    Ptr<ID3D11UnorderedAccessView> output;c->CSGetUnorderedAccessViews(0,1,&output);
    auto src=Texture(source.Get()),dst=Texture(output.Get());
    auto target=[&](ID3D11Texture2D* t)->UINT{UINT result=UINT_MAX;
        for(const auto& s:slots)if(s.kind==afw_native_targets::Kind::Color&&s.texture.Get()==t){if(result!=UINT_MAX)return UINT_MAX;result=s.id;}return result;};
    const UINT from=target(src.Get()),to=target(dst.Get()),w=rules.width/2,h=rules.height/2;
    JSON label={{"event","connected_compute"},{"kernel",program.connectedCompute},{"command",command},{"success",false},
        {"nativeSeedTargets",JSON::array()},{"connectedInputTargets",JSON::array({{{"kind",0},{"target",from}}})},
        {"outputTargets",JSON::array({to})},{"performanceMeasured",false},{"connectedFrame",false},{"reducedReflection",true}};
    witness_={{"command",command},{"kernel",program.connectedCompute}};
    auto reject=[&](const char* why){if(dst)Fail(dst.Get(),why);label["reason"]=why;computeEvents_.push_back(label);return false;};
    if(!rules.reflections||!src||!dst||src==dst||from!=(horizontal?110u:111u)||to!=(horizontal?111u:109u))return reject("ssr_blur_targets");
    if(!Own(dst.Get(),rules,slots,true)||!Ready(src.Get())||
        computeOrigins_[src.Get()]!=(horizontal?"ssr_raytrace":"ssr_blur_h")||!computeOutputs_.empty())return reject("ssr_blur_provenance");
    const auto expected=horizontal?std::vector<UINT>{(w+959)/960,h,1}:std::vector<UINT>{w,(h+539)/540,1};
    if(command.value("kind",std::string())!="Dispatch"||command.value("groups",std::vector<UINT>{})!=expected)return reject("ssr_blur_coverage");
    if(afw_native_mirror::QueryGuard::Inspect(c).Blocked())return reject("ssr_blur_query");
    Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate)return reject("ssr_blur_predicate");
    Ptr<ID3D11ComputeShader> native;UINT classes=0;c->CSGetShader(&native,nullptr,&classes);Digest hash{};
    const char* expectedHash=horizontal?"514b24ca90c4e4cd804981e4fb027e05c0227e4b3c3fe52e34d3a99d86494bd2":
        "7f319d9761ae91b57a8a039b619d94a95458e8cb9d914928708dc2b54d3d7edc";
    if(!native||classes||!afw_compact_shader::Hash(program.original,hash)||afw_compact_shader::Hex(hash)!=expectedHash||
        !afw_compact_shader::NoteCreation(native.Get(),afw_compact_shader::Stage::Compute,program.original))return reject("ssr_blur_identity");
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};source->GetDesc(&sd);D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};output->GetDesc(&ud);
    if(sd.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT||ud.Format!=sd.Format||sd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
        sd.Texture2D.MostDetailedMip||sd.Texture2D.MipLevels!=1||ud.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||ud.Texture2D.MipSlice)return reject("ssr_blur_views");
    for(UINT i=1;i<8;++i){Ptr<ID3D11UnorderedAccessView> extra;c->CSGetUnorderedAccessViews(i,1,&extra);if(extra)return reject("ssr_blur_extra_output");}
    ReflectionSampling sampling;
    const bool samplerReady=sampling.Prepare(c,true,1);label["sampling"]=sampling.description;
    if(!samplerReady)return reject("ssr_blur_sampler");
    Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
    if(c1)c1->CSGetConstantBuffers1(0,1,&cb,&first,&count);else c->CSGetConstantBuffers(0,1,&cb);
    const auto bytes=cb?reader(cb.Get()):nullptr;if(!bytes)return reject("ssr_blur_upload");
    Ptr<ID3D11Device> d;c->GetDevice(&d);afw_compact_native_post::Program pass;
    if(!pass.Prepare(d.Get(),native.Get(),program.original,{hash,horizontal?afw_compact_native_post::Pass::GaussianH:
        afw_compact_native_post::Pass::GaussianV},UINT(bytes->size())))return reject("ssr_blur_prepare");
    afw_compact_resources::Inputs reads;reads.stage[2].set(0);valid_[dst.Get()]=false;
    if(nativeReflectionBatch_&&!reflectionControl_.ReplayCompute(c,program.connectedCompute,expectedHash,command,rules.width,rules.height,
        [&](ID3D11Texture2D* image){return WaterControlImage(image);}))return reject("ssr_blur_control_dispatch");
    if(nativeGaussianSampling_){
        auto& gaussian=nativeGaussians_[horizontal?0:1];
        if(!NativeGaussian::Parameters(*bytes,first,count,w,h)||!gaussian.Prepare(d.Get(),native.Get(),program.original,horizontal))
            return reject("ssr_native_gaussian_contract");
        if(!reflectionNative_.ReplayCompute(c,program.connectedCompute,expectedHash,command,rules.width,rules.height,
            [&](ID3D11Texture2D* image){return WaterControlImage(image);},
            [&](UINT eye){return gaussian.Draw(c,eye,w,h);})||
            !reflectionNative_.Export(c,program.connectedCompute,[&](ID3D11Texture2D* image){return ReflectionOutputImage(image);}))
            return reject("ssr_native_gaussian_dispatch");
        computeDispatches_+=2;label["compactGroups"]=NativeGaussian::Groups(horizontal,w,h);label["nativeCoordinateSampling"]=true;
    }else{
    if(!sampling.Begin(c))return reject("ssr_blur_sampler_begin");
    for(auto eye:eyes_){
        phaseStores_[eye].Flush(maps_[eye].Texture(src.Get()));phaseStores_[eye].Invalidate(maps_[eye].Texture(dst.Get()));
        afw_compact_resources::BindingScope bindings;if(!bindings.Begin(c,maps_[eye],generation_,reads,true))return reject("ssr_blur_bindings");
        afw_compact_work::Dispatch plan;
        if(!pass.Begin(c,{generation_,eye,eye},{{w,h},{w,h}},{cb.Get(),first,count,*bytes},plan))return reject("ssr_blur_begin");
        c->Dispatch(plan.x,plan.y,plan.z);pass.End();bindings.End();++computeDispatches_;label["compactGroups"]={plan.x,plan.y,plan.z};
    }
    }
    if(nativeReflectionBatch_&&!reflectionControl_.Capture(c,program.connectedCompute,
        [&](ID3D11Texture2D* image){return ReflectionOutputImage(image);}))return reject("ssr_blur_control_capture");
    valid_[dst.Get()]=true;computeOrigins_[dst.Get()]=program.connectedCompute;label["success"]=true;++commandWrites_[dst.Get()];
    computeEvents_.push_back(label);computePending_=label;computeOutputs_={dst};return true;
}
}
