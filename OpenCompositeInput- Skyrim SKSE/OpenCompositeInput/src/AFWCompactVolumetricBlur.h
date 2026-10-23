#pragma once
#include "AFWCompactDepthStream.h"
#include "AFWCompactNativePost.h"

namespace afw_compact_trial {
// Connect both native tiled bilateral kernels to the compact light producer.
// The original bytecode is unchanged; its owned size constants and dispatch
// extent describe one eye. Neither stage may recover from a missing producer
// by copying the corresponding native output.
inline bool DepthStream::VolumetricBlur(ID3D11DeviceContext* c,const Rules& rules,
    std::span<const afw_native_targets::Slot> slots,const Program& program,const JSON& command,const UploadReader& reader){
    const bool horizontal=program.connectedCompute=="volumetric_blur_h";
    Ptr<ID3D11ShaderResourceView> source,depth;c->CSGetShaderResources(0,1,&source);c->CSGetShaderResources(1,1,&depth);
    Ptr<ID3D11UnorderedAccessView> output;c->CSGetUnorderedAccessViews(0,1,&output);
    auto src=Texture(source.Get()),dst=Texture(output.Get()),z=Texture(depth.Get());
    auto target=[&](ID3D11Texture2D* t,unsigned kind)->UINT{
        UINT result=UINT_MAX;
        for(const auto& s:slots)if(unsigned(s.kind)==kind&&s.texture.Get()==t){if(result!=UINT_MAX)return UINT_MAX;result=s.id;}
        return result;
    };
    const UINT from=target(src.Get(),0),to=target(dst.Get(),0);
    JSON label={{"event","connected_compute"},{"kernel",program.connectedCompute},{"command",command},{"success",false},
        {"nativeSeedTargets",JSON::array()},{"connectedInputTargets",JSON::array({{{"kind",0},{"target",from}},{{"kind",1},{"target",0}}})},
        {"outputTargets",JSON::array({to})},{"performanceMeasured",false},{"connectedFrame",false}};
    witness_={{"command",command},{"kernel",program.connectedCompute}};
    auto reject=[&](const char* why){if(dst)Fail(dst.Get(),why);label["reason"]=why;computeEvents_.push_back(label);return false;};
    if(!src||!dst||!z||src==dst||target(z.Get(),1)!=0||
        (horizontal?((from!=43&&from!=44)||to!=45):(from!=45||(to!=43&&to!=44))))return reject("volumetric_blur_targets");
    if(!Own(dst.Get(),rules,slots)||!Ready(src.Get())||!Ready(z.Get())||
        computeOrigins_[src.Get()]!=(horizontal?"volumetric_apply":"volumetric_blur_h")||!computeOutputs_.empty())return reject("volumetric_blur_provenance");
    const std::vector<UINT> expected=horizontal?std::vector<UINT>{(rules.width+231)/232,rules.height,1}:
        std::vector<UINT>{rules.width,(rules.height+231)/232,1};
    if(command.value("kind",std::string())!="Dispatch"||command.value("groups",std::vector<UINT>{})!=expected)return reject("volumetric_blur_coverage");
    if(afw_native_mirror::QueryGuard::Inspect(c).Blocked())return reject("volumetric_blur_query");
    Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate)return reject("volumetric_blur_predicate");
    Ptr<ID3D11ComputeShader> native;UINT classes=0;c->CSGetShader(&native,nullptr,&classes);Digest hash{};
    const char* expectedHash=horizontal?"8925048969d683bfffac58d2b6e2fd048b8c58847bae6fa66418759b57dd7128":
        "49d07b2de10aac48e585707a0a5e4558a14ccd4c0a297dc4974cd6a63be9950f";
    if(!native||classes||!afw_compact_shader::Hash(program.original,hash)||afw_compact_shader::Hex(hash)!=expectedHash||
        !afw_compact_shader::NoteCreation(native.Get(),afw_compact_shader::Stage::Compute,program.original))return reject("volumetric_blur_identity");
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{},zd{};source->GetDesc(&sd);depth->GetDesc(&zd);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};output->GetDesc(&ud);
    if(sd.Format!=DXGI_FORMAT_R16_FLOAT||ud.Format!=sd.Format||sd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
        sd.Texture2D.MostDetailedMip||sd.Texture2D.MipLevels!=1||ud.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||ud.Texture2D.MipSlice||
        (zd.Format!=DXGI_FORMAT_R24_UNORM_X8_TYPELESS&&zd.Format!=DXGI_FORMAT_R32_FLOAT)||
        zd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||zd.Texture2D.MostDetailedMip||zd.Texture2D.MipLevels!=1)return reject("volumetric_blur_views");
    for(UINT i=1;i<8;++i){Ptr<ID3D11UnorderedAccessView> extra;c->CSGetUnorderedAccessViews(i,1,&extra);if(extra)return reject("volumetric_blur_extra_output");}
    Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
    if(c1)c1->CSGetConstantBuffers1(1,1,&cb,&first,&count);else c->CSGetConstantBuffers(1,1,&cb);
    const auto bytes=cb?reader(cb.Get()):nullptr;if(!bytes)return reject("volumetric_blur_upload");
    Ptr<ID3D11Device> d;c->GetDevice(&d);afw_compact_native_post::Program pass;
    if(!pass.Prepare(d.Get(),native.Get(),program.original,{hash,horizontal?afw_compact_native_post::Pass::TiledBilateralH:
        afw_compact_native_post::Pass::TiledBilateralV},UINT(bytes->size())))return reject("volumetric_blur_prepare");
    afw_compact_resources::Inputs reads;reads.stage[2].set(0);reads.stage[2].set(1);
    valid_[dst.Get()]=false;
    if(nativeVolumetricSampling_&&!volumetricControl_.ReplayCompute(c,program.connectedCompute,expectedHash,command,rules.width,rules.height,
        [&](ID3D11Texture2D* image){return WaterControlImage(image);}))return reject("volumetric_control_dispatch");
    if(nativeVolumetricSampling_){
        auto& blur=nativeVolumetricBlurs_[horizontal?0:1];
        if(!NativeVolumetricBlur::Parameters(*bytes,first,count,rules.width,rules.height)||!blur.Prepare(d.Get(),native.Get(),program.original,horizontal))
            return reject("volumetric_native_blur_contract");
        if(!volumetricNative_.ReplayCompute(c,program.connectedCompute,expectedHash,command,rules.width,rules.height,
            [&](ID3D11Texture2D* image){return WaterControlImage(image);},
            [&](UINT eye){return blur.Draw(c,eye,rules.width,rules.height);})||
            !volumetricNative_.Export(c,program.connectedCompute,[&](ID3D11Texture2D* image){return ReflectionOutputImage(image);}))
            return reject("volumetric_native_blur_dispatch");
        computeDispatches_+=2;label["compactGroups"]=NativeVolumetricBlur::Groups(horizontal,rules.width,rules.height);
        label["nativeCoordinateSampling"]=true;
    }else{
    for(auto eye:eyes_){
        phaseStores_[eye].Flush(maps_[eye].Texture(src.Get()));phaseStores_[eye].Flush(maps_[eye].Texture(z.Get()));
        phaseStores_[eye].Invalidate(maps_[eye].Texture(dst.Get()));
        afw_compact_resources::BindingScope bindings;if(!bindings.Begin(c,maps_[eye],generation_,reads,true,SampledDepthMap(eye)))return reject("volumetric_blur_bindings");
        ownedDepthReads_+=bindings.SampledSources();
        afw_compact_work::Dispatch plan;
        if(!pass.Begin(c,{generation_,eye,eye},{{rules.width,rules.height},{rules.width,rules.height}},
            {cb.Get(),first,count,*bytes},plan))return reject("volumetric_blur_begin");
        c->Dispatch(plan.x,plan.y,plan.z);pass.End();bindings.End();++computeDispatches_;
        label["compactGroups"]={plan.x,plan.y,plan.z};
    }
    }
    if(nativeVolumetricSampling_&&!volumetricControl_.Capture(c,program.connectedCompute,
        [&](ID3D11Texture2D* image){return ReflectionOutputImage(image);}))return reject("volumetric_control_capture");
    valid_[dst.Get()]=true;computeOrigins_[dst.Get()]=program.connectedCompute;label["success"]=true;++commandWrites_[dst.Get()];
    computeEvents_.push_back(label);computePending_=label;computeOutputs_={dst};return true;
}
}
