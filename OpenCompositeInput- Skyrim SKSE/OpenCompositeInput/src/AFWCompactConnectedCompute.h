#pragma once
#include "AFWCompactDepthStream.h"

namespace afw_compact_trial {
// The normal/TAA mask is a ping-pong pair. Resolve the actual bound image on
// every dispatch; frame parity and the previous dispatch are not ownership.
inline std::optional<UINT> ConnectedComputeOutputTarget(std::span<const afw_native_targets::Slot> slots,
    ID3D11Texture2D* image,UINT output){
    if(!image||output>2)return {};
    std::optional<UINT> target;
    for(const auto& s:slots)if(s.kind==afw_native_targets::Kind::Color&&s.texture.Get()==image&&
        (output==0?s.id==1:output==1?(s.id==4||s.id==5):s.id==7)){
        if(target)return {}; // Ambiguous aliases cannot establish the role.
        target=s.id;
    }
    return target;
}
// Bounded offscreen continuation of the retained raster stream. Contracts are
// attached to source-reproduced bytecode in the manifest. The named public D3D
// bindings, target identities and view descriptors are rechecked at execution;
// no Community Shaders private address, object layout or global is consulted.
inline bool DepthStream::Compute(ID3D11DeviceContext* c,const Rules& rules,
    std::span<const afw_native_targets::Slot> slots,const Program& program,const JSON& command,const UploadReader& reader){
    const auto& name=program.connectedCompute;const bool sss=name=="burley_sss",deferred=name=="deferred_composite";
    JSON label={{"event","connected_compute"},{"kernel",name},{"command",command},
        {"nativeSeedTargets",JSON::array()},{"connectedInputTargets",JSON::array()},
        {"outputTargets",JSON::array()},{"success",false},{"performanceMeasured",false},{"connectedFrame",false}};
    std::array<Ptr<ID3D11UnorderedAccessView>,8> outputs;
    for(UINT i=0;i<outputs.size();++i)c->CSGetUnorderedAccessViews(i,1,&outputs[i]);
    label["boundOutputs"]=JSON::array();
    for(UINT i=0;i<outputs.size();++i)if(outputs[i]){
        auto t=Texture(outputs[i].Get());D3D11_UNORDERED_ACCESS_VIEW_DESC v{};outputs[i]->GetDesc(&v);
        JSON targets=JSON::array();for(const auto& s:slots)if(s.texture.Get()==t.Get())targets.push_back({{"kind",unsigned(s.kind)},{"target",s.id}});
        label["boundOutputs"].push_back({{"slot",i},{"format",unsigned(v.Format)},{"dimension",unsigned(v.ViewDimension)},{"nativeTargets",targets}});
    }
    auto reject=[&](const char* why){
        for(const auto& u:outputs){auto t=Texture(u.Get());if(t&&valid_.contains(t.Get()))Fail(t.Get(),why);}
        label["reason"]=why;computeEvents_.push_back(label);return false;
    };
    if((!sss&&!deferred)||!main_||colors_.empty()||!computeOutputs_.empty())return reject("compute_contract");
    if(!computeAttempted_.insert(name).second)return reject("compute_repeat");
    witness_={{"command",command},{"stage","compute"},{"kernel",name}};
    if(command.value("kind",std::string())!="Dispatch"||command.value("groups",std::vector<UINT>{})!=
        std::vector<UINT>{(rules.width+7)/8,(rules.height+7)/8,1})return reject("compute_native_coverage");
    const auto queryState=afw_native_mirror::QueryGuard::Inspect(c);
    if(queryState.Blocked()){
        label["queryState"]=afw_native_mirror::QueryGuard::Describe(queryState);
        return reject("compute_query");
    }
    Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate)return reject("compute_predicate");
    Ptr<ID3D11ComputeShader> native;UINT classes=0;c->CSGetShader(&native,nullptr,&classes);
    if(!native||classes||!afw_compact_shader::NoteCreation(native.Get(),afw_compact_shader::Stage::Compute,program.original))return reject("compute_identity");
    Ptr<ID3D11Buffer> legacy;c->CSGetConstantBuffers(7,1,&legacy);
    if(legacy)return reject("compute_legacy_eye_control");
    Ptr<ID3D11ShaderReflection> reflection;
    if(!afw_compact_shader::Reflection(program.original,afw_compact_shader::Stage::Compute,reflection))return reject("compute_reflection");
    UINT tx=0,ty=0,tz=0;reflection->GetThreadGroupSize(&tx,&ty,&tz);
    if(tx!=8||ty!=8||tz!=1)return reject("compute_threadgroup");
    struct Input {const char* name;UINT slot;unsigned kind;UINT target;bool seed;};
    const std::vector<Input> inputs=sss?std::vector<Input>{
        {"ColorTexture",0,0,1,true},{"DepthTexture",1,1,7,false},{"MaskTexture",2,0,72,false},
        {"AlbedoTexture",3,0,68,false},{"NormalTexture",4,0,71,false}}:std::vector<Input>{
        {"SpecularTexture",0,0,69,false},{"NormalRoughnessTexture",2,0,71,false},
        {"DepthTexture",4,1,7,false},{"ReflectanceTexture",5,0,70,false}};
    auto nativeTarget=[&](ID3D11Texture2D* t,unsigned kind,UINT id){
        return std::any_of(slots.begin(),slots.end(),[&](const auto& s){return unsigned(s.kind)==kind&&s.id==id&&s.texture.Get()==t;});
    };
    auto seed=[&](ID3D11Texture2D* t,UINT target){
        // These are explicit remaining native producers, not a substitute for
        // the six connected G-buffers or their depth. Never reseed the SSS result.
        for(auto e:eyes_){phaseStores_[e].Invalidate(maps_[e].Texture(t));
            if(!Crop(c,t,maps_[e].Texture(t),e))return false;}
        valid_[t]=true;computeOrigins_[t]="native_seed";++computeSeeds_;
        label["nativeSeedTargets"].push_back(target);return true;
    };
    afw_compact_resources::Inputs reads;std::set<UINT> expectedInputs;
    for(const auto& input:inputs){
        D3D11_SHADER_INPUT_BIND_DESC b{};
        if(FAILED(reflection->GetResourceBindingDescByName(input.name,&b))||b.Type!=D3D_SIT_TEXTURE||b.BindPoint!=input.slot||
            b.BindCount!=1||b.Dimension!=D3D_SRV_DIMENSION_TEXTURE2D)return reject("compute_input_binding");
        Ptr<ID3D11ShaderResourceView> view;c->CSGetShaderResources(input.slot,1,&view);auto t=Texture(view.Get());
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};if(view)view->GetDesc(&vd);
        if(!t||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1||
            !nativeTarget(t.Get(),input.kind,input.target)||!Own(t.Get(),rules,slots))return reject("compute_input_target");
        // A retained MAIN image is a real producer contract. Missing/poisoned
        // provenance must reject; it must never silently fall back to a crop.
        if(input.seed&&!colors_.contains(t.Get())){if(!seed(t.Get(),input.target))return reject("compute_input_seed");}
        else {
            if(!Ready(t.Get()))return reject("compute_input_provenance");
            label["connectedInputTargets"].push_back({{"kind",input.kind},{"target",input.target}});
        }
        for(auto e:eyes_)phaseStores_[e].Flush(maps_[e].Texture(t.Get()));
        reads.stage[2].set(input.slot);expectedInputs.insert(input.slot);
    }
    // Only the reviewed environment/probe inputs remain independent images.
    // A newly enabled screen-space feature must acquire its own contract first.
    D3D11_SHADER_DESC sd{};if(FAILED(reflection->GetDesc(&sd)))return reject("compute_shader_desc");
    for(UINT i=0;i<sd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};reflection->GetResourceBindingDesc(i,&b);
        if(b.Type==D3D_SIT_CBUFFER||b.Type==D3D_SIT_SAMPLER)continue;
        if(b.Type==D3D_SIT_UAV_RWTYPED){
            const std::array<const char*,3> names{"MainRW","NormalTAAMaskSpecularMaskRW","MotionVectorsRW"};
            if(b.BindCount!=1||b.Dimension!=D3D_SRV_DIMENSION_TEXTURE2D||
                (sss?(b.BindPoint!=0||std::string(b.Name)!="SSSRW"):
                (b.BindPoint>=names.size()||std::string(b.Name)!=names[b.BindPoint])))return reject("compute_unqualified_output");
            continue;
        }
        if(b.Type!=D3D_SIT_TEXTURE||b.BindCount!=1)return reject("compute_extra_binding");
        if(expectedInputs.contains(b.BindPoint))continue;
        const bool environment=deferred&&((b.BindPoint==6&&std::string(b.Name)=="EnvTexture"&&b.Dimension==D3D_SRV_DIMENSION_TEXTURECUBE)||
            (b.BindPoint==7&&std::string(b.Name)=="EnvReflectionsTexture"&&b.Dimension==D3D_SRV_DIMENSION_TEXTURECUBE)||
            (b.BindPoint==8&&std::string(b.Name)=="Skylighting::SkylightingProbeArray"&&b.Dimension==D3D_SRV_DIMENSION_TEXTURE3D)||
            (b.BindPoint==14&&std::string(b.Name)=="ImageBasedLighting::EnvIBLTexture"&&b.Dimension==D3D_SRV_DIMENSION_TEXTURE2D));
        if(!environment)return reject("compute_unqualified_input");
        Ptr<ID3D11ShaderResourceView> v;c->CSGetShaderResources(b.BindPoint,1,&v);reads.stage[2].set(b.BindPoint);
        if(v){D3D11_SHADER_RESOURCE_VIEW_DESC vd{};v->GetDesc(&vd);Ptr<ID3D11Resource> r;v->GetResource(&r);
            if(unsigned(vd.ViewDimension)!=unsigned(b.Dimension))return reject("compute_global_view");
            if(auto t=Texture(v.Get());t&&b.Dimension==D3D_SRV_DIMENSION_TEXTURE2D){D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
                if(td.Width==rules.width&&td.Height==rules.height)return reject("compute_global_screen_alias");}
            for(auto e:eyes_)if(!maps_[e].ReadOnly(r.Get()))return reject("compute_global_ownership");}
    }
    const UINT outputCount=sss?1:3;
    const std::array<const char*,3> names=sss?std::array<const char*,3>{"SSSRW",nullptr,nullptr}:
        std::array<const char*,3>{"MainRW","NormalTAAMaskSpecularMaskRW","MotionVectorsRW"};
    const std::array<DXGI_FORMAT,3> formats{DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R16G16_FLOAT};
    std::vector<Ptr<ID3D11Texture2D>> resultImages;
    for(UINT i=0;i<outputs.size();++i){
        if(i>=outputCount){if(outputs[i])return reject("compute_extra_output");continue;}
        D3D11_SHADER_INPUT_BIND_DESC b{};
        if(FAILED(reflection->GetResourceBindingDescByName(names[i],&b))||b.Type!=D3D_SIT_UAV_RWTYPED||b.BindPoint!=i||b.BindCount!=1||
            b.Dimension!=D3D_SRV_DIMENSION_TEXTURE2D)return reject("compute_output_binding");
        auto t=Texture(outputs[i].Get());D3D11_UNORDERED_ACCESS_VIEW_DESC vd{};if(outputs[i])outputs[i]->GetDesc(&vd);
        if(!t||vd.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice||vd.Format!=formats[i])return reject("compute_output_view");
        if(sss){
            D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
            if(d.Width!=rules.width||d.Height!=rules.height||d.Format!=formats[i]||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||d.SampleDesc.Quality||
                d.Usage!=D3D11_USAGE_DEFAULT||d.CPUAccessFlags||d.MiscFlags||d.BindFlags!=(D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS))return reject("compute_temporary_descriptor");
            // Only this source-reviewed all-pixel producer can introduce the
            // temporary. Its identity thereafter follows public copy events.
            afw_compact_resources::Allocation a;a.native=t.Get();a.rule.key={afw_compact_targets::Kind::Provider,168};
            a.rule.storage=afw_compact_work::Storage::CompactScene;a.rule.native=a.rule.compact=d;a.rule.compact.Width=rules.width/2;
            if(!Own(a))return reject("compute_temporary_allocation");
            label["outputTargets"].push_back("sss_temporary");
        }else{
            const auto target=ConnectedComputeOutputTarget(slots,t.Get(),i);
            if(!target)return reject("compute_output_target");
            if(!Own(t.Get(),rules,slots))return reject("compute_output_allocation");
            if(i==0){
                const auto origin=computeOrigins_.find(t.Get());
                const bool scattered=origin!=computeOrigins_.end()&&origin->second=="burley_sss";
                // SSS is conditional in the native stream (including visible
                // menus). Without an SSS dispatch, deferred lighting reads
                // the same retained MAIN clear/raster result directly. Once
                // SSS was attempted, require its successful copy as before.
                // Neither route can import native MAIN or revive invalid data.
                const bool raster=colors_.contains(t.Get())&&origin==computeOrigins_.end()&&
                    !computeAttempted_.contains("burley_sss");
                if(!Ready(t.Get())||(!scattered&&!raster))return reject("compute_sss_copy_missing");
                label["mainInputOrigin"]=scattered?"burley_sss":"owned_raster";
                label["connectedInputTargets"].push_back({{"kind",0},{"target",*target}});
            }
            // Mask u1 is fully overwritten. Motion u2 only writes sky. A
            // retained motion attachment must preserve the geometry produced
            // above; it must never be overwritten with the native stereo crop.
            else if(i==2){
                if(colors_.contains(t.Get())){
                    if(!Ready(t.Get()))return reject("compute_motion_provenance");
                    label["connectedInputTargets"].push_back({{"kind",0},{"target",*target}});
                    label["motionCoverageRequired"]=true;
                }else if(!seed(t.Get(),*target))return reject("compute_output_seed");
            }
            label["outputTargets"].push_back(*target);
        }
        valid_[t.Get()]=false;resultImages.push_back(t);
        for(auto e:eyes_){phaseStores_[e].Flush(maps_[e].Texture(t.Get()));phaseStores_[e].Invalidate(maps_[e].Texture(t.Get()));}
    }
    afw_compact_shared::Upload upload;
    if(!SharedUpload(c,afw_compact_shader::Stage::Compute,program,reader,upload))return reject("compute_upload");
    Ptr<ID3D11Device> device;c->GetDevice(&device);afw_compact_shader::Bank bank(device.Get());afw_compact_shared::ShaderLease shader;
    if(!shader.Prepare(bank,device.Get(),native.Get(),afw_compact_shader::Stage::Compute,program.original,program.cameras[0],program.cameras[1],UINT(upload.bytes.size())))return reject("compute_prepare");
    if(nativeLightingAudit_){
        std::set<UINT> activeInputs;
        for(UINT slot=0;slot<128;++slot)if(reads.stage[2].test(slot))activeInputs.insert(slot);
        auto resolve=[&](ID3D11Texture2D* source){
            // Output ownership was validated above, before marking it pending.
            // Preserve its current private contents for UAV read/modify/write.
            if(std::any_of(resultImages.begin(),resultImages.end(),[&](const auto& image){return image.Get()==source;}))
                return ReflectionOutputImage(source);
            return WaterControlImage(source);
        };
        if(!lightingControl_.ReplayLighting(c,name,afw_compact_shader::Hex(program.cameras[0].key.nativeCode),
            command,rules.width,rules.height,resolve,activeInputs))return reject("lighting_control_dispatch");
    }
    const std::array required{program.cameras[0].key};if(!bank.BeginEpoch(generation_,required,eyes_.Mask()))return reject("compute_epoch");
    for(auto eye:eyes_){
        const auto kernel=afw_compact_work::Kernel::Prepare(program.cameras[eye].bytes);
        if(!kernel.Valid()||kernel.BlockX()!=8||kernel.BlockY()!=8)return reject("compute_compact_coverage");
        const afw_compact_work::Frame frame{generation_,eye,eye};
        Ptr<ID3D11UnorderedAccessView> root;if(!maps_[eye].Resolve(outputs[0].Get(),root))return reject("compute_output_map");
        const auto plan=afw_compact_work::PlanDispatch(frame,root.Get(),kernel);if(!plan.valid)return reject("compute_plan");
        if(!bank.BeginFrame(generation_,eye,eye))return reject("compute_frame");
        afw_compact_resources::BindingScope bindings;
        if(!bindings.Begin(c,maps_[eye],generation_,reads,true,SampledDepthMap(eye)))return reject("compute_bindings");
        ownedDepthReads_+=bindings.SampledSources();
        if(!shader.Begin(c,bank,frame,roots_[eye].Get(),{rules.width,rules.height},upload,program.nativeBurleyCoordinates))return reject("compute_dimensions");
        c->Dispatch(plan.x,plan.y,plan.z);shader.End();bindings.End();if(!bank.EndFrame())return reject("compute_end");
        label["compactGroups"]={plan.x,plan.y,plan.z};++computeDispatches_;
    }
    for(const auto& t:resultImages){valid_[t.Get()]=true;computeOrigins_[t.Get()]=name;++commandWrites_[t.Get()];}
    if(nativeLightingAudit_&&!lightingControl_.Capture(c,name,[&](ID3D11Texture2D* image){return WaterControlImage(image);}))
        return reject("lighting_control_capture");
    label["success"]=true;computeEvents_.push_back(label);computePending_=label;computeOutputs_=std::move(resultImages);return true;
}
inline JSON DepthStream::FlushCompute(ID3D11DeviceContext* c){
    if(computeOutputs_.empty())return nullptr;
    auto result=computePending_;result["results"]=JSON::array();Ptr<ID3D11Device> d;c->GetDevice(&d);
    result["imageComparisons"]=imageComparisons_;
    if(!imageComparisons_){
        if(result.value("motionCoverageRequired",false)){
            bool complete=true;result["motionValidity"]=JSON::array();
            for(auto eye:eyes_){auto stats=afw_native_mirror::ImageComparison::FiniteMotion(c,Get(computeOutputs_.at(2).Get(),eye));
                complete&=stats.value("available",false)&&stats.value("nonfinitePixels",UINT64_MAX)==0;
                stats["eye"]=eye;result["motionValidity"].push_back(stats);}
            result["motionCoverageComplete"]=complete;
            if(!complete){Fail(computeOutputs_.at(2).Get(),"motion_unwritten_pixels");result["success"]=false;result["reason"]="motion_unwritten_pixels";}
            if(!computeEvents_.empty()){computeEvents_.back()["motionCoverageComplete"]=complete;computeEvents_.back()["success"]=complete;}
        }
        result["depthStream"]=Report();computeOutputs_.clear();computePending_=nullptr;return result;
    }
    for(size_t i=0;i<computeOutputs_.size();++i)for(auto eye:eyes_){
        const auto native=computeOutputs_[i].Get();auto compact=Get(native,eye);
        JSON row={{"output",i},{"eye",eye},{"available",false}};
        if(compact){auto reference=Scratch(d.Get(),compact);
            if(reference&&Crop(c,native,reference.Get(),eye,result.value("reducedReflection",false))){row["comparison"]=SceneComparison::Compare(c,reference.Get(),compact);row["available"]=row["comparison"].value("available",false);}}
        result["results"].push_back(row);
    }
    if(result.value("motionCoverageRequired",false)){
        bool complete=true;unsigned eyes=0;
        for(const auto& row:result["results"])if(row["output"]==2){
            ++eyes;
            const auto stats=row.value("comparison",JSON::object()).value("motionVectorDifference",JSON::object());
            complete=complete&&row.value("available",false)&&stats.value("compactNonfinitePixels",UINT64_MAX)==0;
        }
        complete=complete&&eyes==eyes_.Size();result["motionCoverageComplete"]=complete;
        if(!complete){
            Fail(computeOutputs_.at(2).Get(),"motion_unwritten_pixels");
            result["success"]=false;result["reason"]="motion_unwritten_pixels";
        }
        if(!computeEvents_.empty()){
            computeEvents_.back()["motionCoverageComplete"]=complete;
            computeEvents_.back()["success"]=complete;
        }
    }
    result["depthStream"]=Report();computeOutputs_.clear();computePending_=nullptr;return result;
}
}
