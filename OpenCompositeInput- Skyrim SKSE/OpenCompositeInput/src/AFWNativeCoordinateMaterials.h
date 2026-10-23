#pragma once
#include "AFWNativeCoordinateDepth.h"
#include "AFWZeroTexture.h"

namespace afw_compact_trial {
// Correctness bridge for the material raster domain. Keep the source shader,
// fixed-function blending and native pixel addresses. Each single-camera draw
// writes its disjoint half of one private atlas; compact consumers receive only
// that half. Sharing address storage does not submit both cameras in one draw.
// Full-width address storage is temporary; this is not a performance benchmark.
class NativeCoordinateMaterials {
    struct Image {
        Ptr<ID3D11Texture2D> native;
        Ptr<ID3D11Texture2D> atlas;
        Ptr<ID3D11RenderTargetView> view;
        std::array<Ptr<ID3D11Texture2D>,2> seedSources;
        uint64_t sourceRevision=0;
        uint64_t writeSerial=0;
        uint64_t bytes=0;
        DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
        bool dirty=false;
        std::array<Ptr<ID3D11Texture2D>,2> auditNative,auditOwned;
        Ptr<ID3D11Texture2D> control;
        Ptr<ID3D11RenderTargetView> controlView;
        std::array<Ptr<ID3D11Texture2D>,2> controlSnapshot,seedNative,seedOwned;
        bool controlPrimary=false;
        UINT auditDraws=0;
    };
    std::map<ID3D11Texture2D*,Image> images_;
    afw_compact_resources::ZeroTexture zeroTextures_;
    NativeMaterialViews views_;
    afw_compact_work::Eyes eyes_;
    std::array<ID3D11Texture2D*,8> active_{};
    std::string failure_;
    UINT draws_=0,seeds_=0,flushes_=0,seedReuses_=0,deferredExports_=0,operationExports_=0,operationDeferred_=0;
    uint64_t bytes_=0,seedBytes_=0,avoidedSeedBytes_=0,exportBytes_=0;
    Ptr<ID3D11Texture2D> controlDepth_;
    std::map<UINT,Ptr<ID3D11DepthStencilView>> controlDepthViews_;
    uint64_t controlDepthRevision_=0;
    UINT controlDraws_=0,controlDepthCopies_=0;
    bool controlPrepared_=false;
    void Fail(const char* reason){if(failure_.empty())failure_=reason;}
    bool CaptureExport(ID3D11DeviceContext* c,Image& image){
        afw_gpu_replay::DiagnosticScope diagnostic;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        D3D11_TEXTURE2D_DESC desc{};image.native->GetDesc(&desc);desc.Width/=2;
        desc.BindFlags=desc.CPUAccessFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
        for(auto eye:eyes_){
            if(!image.auditNative[eye]&&(FAILED(device->CreateTexture2D(&desc,nullptr,&image.auditNative[eye]))||
                FAILED(device->CreateTexture2D(&desc,nullptr,&image.auditOwned[eye]))))return false;
            if(!Crop(c,image.native.Get(),image.auditNative[eye].Get(),eye)||
               !Crop(c,image.atlas.Get(),image.auditOwned[eye].Get(),eye))return false;
            if(image.controlPrimary){
                if(!image.controlSnapshot[eye]&&FAILED(device->CreateTexture2D(&desc,nullptr,&image.controlSnapshot[eye])))return false;
                if(!Crop(c,image.control.Get(),image.controlSnapshot[eye].Get(),eye))return false;
            }
        }
        image.auditDraws=draws_;return true;
    }
public:
    struct Access {
        bool complete=true;
        bool resourceOperation=false;
        std::set<ID3D11Resource*> reads,writes;
        static Access ForOperation(const afw_native_resource::Operation& op){
            Access result;result.resourceOperation=true;
            using K=afw_native_resource::Kind;
            switch(op.kind){
            case K::Map:case K::Unmap:case K::CopyRegion:case K::Copy:case K::Update:
            case K::Resolve:case K::Mips:case K::ClearColor:case K::ClearUint:case K::ClearFloat:
            case K::ClearDepth:case K::CopyRegion1:case K::Update1:case K::DiscardResource:
            case K::DiscardView:case K::ClearView:case K::DiscardView1:break;
            default:result.complete=false;return result;
            }
            // Preserve the whole affected destination, even for clears and
            // full copies. This also covers partial updates without inferring
            // overwrite coverage. Unrelated attachments may remain private.
            if(op.source)result.reads.insert(op.source);
            if(op.destination)result.writes.insert(op.destination);
            if(op.view){Ptr<ID3D11Resource> resource;op.view->GetResource(&resource);
                if(resource)result.writes.insert(resource.Get());}
            return result;
        }
        static Access Capture(ID3D11DeviceContext* c,const JSON& state){
            Access result;const auto kind=state.value("kind",std::string());
            if(!c||(kind!="raster"&&kind!="compute")){result.complete=false;return result;}
            for(const auto stage:{"gs","hs","ds"})if(state.contains(stage)&&state[stage].is_object())result.complete=false;
            auto add=[](auto& set,ID3D11View* view){if(view){Ptr<ID3D11Resource> resource;view->GetResource(&resource);set.insert(resource.Get());}};
            const char* names[]{"vs","ps","cs"};
            for(UINT stage=0;stage<3;++stage){
                if((kind=="compute")!=(stage==2))continue;
                if(!state.contains(names[stage])){result.complete=false;continue;}
                const auto& shader=state[names[stage]];if(shader.is_null())continue;
                if(!shader.is_object()||!shader.contains("bindings")||!shader["bindings"].is_array()){
                    result.complete=false;continue;}
                for(const auto& binding:shader["bindings"]){
                    if(ShaderResourceBinding(binding)){
                        const auto slot=binding.value("slot",128u);if(slot>=128){result.complete=false;continue;}
                        Ptr<ID3D11ShaderResourceView> view;
                        if(stage==0)c->VSGetShaderResources(slot,1,&view);
                        else if(stage==1)c->PSGetShaderResources(slot,1,&view);
                        else c->CSGetShaderResources(slot,1,&view);
                        add(result.reads,view.Get());
                    }else if(UnorderedAccessBinding(binding)){
                        const auto slot=binding.value("slot",8u);
                        if(stage!=2||slot>=8){result.complete=false;continue;}
                        Ptr<ID3D11UnorderedAccessView> view;c->CSGetUnorderedAccessViews(slot,1,&view);
                        // UAVs may read-modify-write even when the shader is
                        // classified as an output producer.
                        add(result.reads,view.Get());add(result.writes,view.Get());
                    }
                }
            }
            if(kind=="raster"){
                std::array<ID3D11RenderTargetView*,8> views{};c->OMGetRenderTargets(8,views.data(),nullptr);
                for(auto view:views)if(view){add(result.writes,view);view->Release();}
            }
            return result;
        }
    };
    void Reset(){zeroTextures_.Reset();images_.clear();views_={};active_={};failure_.clear();draws_=seeds_=flushes_=seedReuses_=deferredExports_=operationExports_=operationDeferred_=0;bytes_=seedBytes_=avoidedSeedBytes_=exportBytes_=0;
        controlDepth_.Reset();controlDepthViews_.clear();controlDepthRevision_=0;controlDraws_=controlDepthCopies_=0;controlPrepared_=false;}
    bool Dirty()const{return std::any_of(images_.begin(),images_.end(),[](const auto& item){return item.second.dirty;});}
    static bool Eligible(ID3D11DeviceContext* c,const JSON& state,const JSON& command){
        if(state.value("kind","")!="raster"||(command.value("kind",0u)!=2&&command.value("kind",0u)!=3))return false;
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),nullptr);
        bool all=true;for(auto view:raw){all&=view!=nullptr;if(view)view->Release();}return all;
    }
    static bool ForwardTargets(ID3D11DeviceContext* c,std::span<const afw_native_targets::Slot> slots){
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),nullptr);
        constexpr UINT ids[]{1,85,3};bool matched=true;
        for(UINT i=0;i<8;++i){
            if(i<3)matched&=raw[i]&&std::any_of(slots.begin(),slots.end(),[&](const auto& s){
                return s.kind==afw_native_targets::Kind::Color&&s.id==ids[i]&&s.texture==Texture(raw[i]);});
            else matched&=!raw[i];
            if(raw[i])raw[i]->Release();
        }return matched;
    }
    static bool ForwardEligible(ID3D11DeviceContext* c,const JSON& state,const JSON& command,
        std::span<const afw_native_targets::Slot> slots){
        return state.value("kind","")=="raster"&&(command.value("kind",0u)==2||command.value("kind",0u)==3)&&ForwardTargets(c,slots);
    }
    const NativeMaterialViews* PrepareForward(ID3D11DeviceContext* c,DepthStream& stream,const Rules& rules,
        std::span<const afw_native_targets::Slot> slots){
        if(!ForwardTargets(c,slots)){Fail("forward_target_identity");return nullptr;}
        return Prepare(c,stream,rules,false,false,true);
    }
    // Diagnostic only. The full-stereo reference starts from the SAME owned
    // color inputs as the single-camera producer. It has separate color/depth
    // destinations and never feeds the owned pipeline or native game output.
    bool PrepareMatchedAudit(ID3D11DeviceContext* c){
        afw_gpu_replay::DiagnosticScope diagnostic;
        if(Failed()||controlPrepared_||!active_[0]||!active_[1]||!active_[2])return false;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(UINT i=0;i<3;++i){auto& image=images_.at(active_[i]);
            if(!image.control){D3D11_TEXTURE2D_DESC desc{};image.atlas->GetDesc(&desc);
                D3D11_RENDER_TARGET_VIEW_DESC view{};image.view->GetDesc(&view);
                if(FAILED(device->CreateTexture2D(&desc,nullptr,&image.control))||
                   FAILED(device->CreateRenderTargetView(image.control.Get(),&view,&image.controlView)))return false;
                image.controlPrimary=i==0;
            }
            if(!image.dirty)c->CopyResource(image.control.Get(),image.atlas.Get());
            if(i==0&&!image.seedNative[eyes_.First()]){
                D3D11_TEXTURE2D_DESC desc{};image.native->GetDesc(&desc);desc.Width/=2;
                desc.BindFlags=desc.CPUAccessFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
                for(auto eye:eyes_){
                    if(FAILED(device->CreateTexture2D(&desc,nullptr,&image.seedNative[eye]))||
                       FAILED(device->CreateTexture2D(&desc,nullptr,&image.seedOwned[eye]))||
                       !Crop(c,image.native.Get(),image.seedNative[eye].Get(),eye)||
                       !Crop(c,image.atlas.Get(),image.seedOwned[eye].Get(),eye))return false;
                }
            }
        }controlPrepared_=true;return true;
    }
    bool ReplayMatchedAudit(ID3D11DeviceContext* c,const JSON& command,ID3D11Texture2D* source,
        uint64_t beforeRevision,uint64_t afterRevision){
        afw_gpu_replay::DiagnosticScope diagnostic;
        if(Failed()||!controlPrepared_||controlDraws_+1!=draws_||!source)return false;
        const UINT kind=command.value("kind",0u);if(kind!=2&&kind!=3)return false;
        struct Restore {
            ID3D11DeviceContext* c;std::array<Ptr<ID3D11RenderTargetView>,8> targets;Ptr<ID3D11DepthStencilView> depth;
            explicit Restore(ID3D11DeviceContext* context):c(context){std::array<ID3D11RenderTargetView*,8> raw{};
                c->OMGetRenderTargets(8,raw.data(),&depth);for(UINT i=0;i<8;++i)targets[i].Attach(raw[i]);}
            ~Restore(){std::array<ID3D11RenderTargetView*,8> raw{};for(UINT i=0;i<8;++i)raw[i]=targets[i].Get();c->OMSetRenderTargets(8,raw.data(),depth.Get());}
        } restore(c);
        if(!restore.depth||Texture(restore.depth.Get()).Get()!=source)return false;
        Ptr<ID3D11Device> device;c->GetDevice(&device);D3D11_DEPTH_STENCIL_VIEW_DESC view{};restore.depth->GetDesc(&view);
        if(!controlDepth_){D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
            if(FAILED(device->CreateTexture2D(&desc,nullptr,&controlDepth_)))return false;}
        if(!controlDepthViews_.contains(view.Flags)){
            Ptr<ID3D11DepthStencilView> made;if(FAILED(device->CreateDepthStencilView(controlDepth_.Get(),&view,&made)))return false;
            controlDepthViews_.emplace(view.Flags,std::move(made));}
        if(!controlDraws_||beforeRevision!=controlDepthRevision_){c->CopyResource(controlDepth_.Get(),source);++controlDepthCopies_;}
        std::array<ID3D11RenderTargetView*,3> outputs{};for(UINT i=0;i<3;++i)outputs[i]=images_.at(active_[i]).controlView.Get();
        c->OMSetRenderTargets(3,outputs.data(),controlDepthViews_.at(view.Flags).Get());
        if(kind==2)c->DrawIndexedInstanced(command.at("count"),command.at("instances"),command.at("start"),command.at("base"),command.at("firstInstance"));
        else c->DrawInstanced(command.at("count"),command.at("instances"),command.at("start"),command.at("firstInstance"));
        controlDepthRevision_=afterRevision;++controlDraws_;controlPrepared_=false;return true;
    }
    static bool WaterMaskEligible(ID3D11DeviceContext* c,const JSON& state,const JSON& command){
        if(state.value("kind","")!="raster"||(command.value("kind",0u)!=2&&command.value("kind",0u)!=3))return false;
        if(!state.contains("vs")||!state["vs"].is_object()||!state.contains("ps")||!state["ps"].is_object()||
            state["vs"].value("sha256",std::string())!="940d4fb12c7dd44f0d25559e2ed9dae6b955006ae2ec67ce77b7bb7ee07161b2"||
            state["ps"].value("sha256",std::string())!="8e5fe02e6f0681456c22a70cfbc0678f94fa36220d19c932a97664de99738c9a")return false;
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),nullptr);
        bool matched=raw[0]&&raw[1];
        for(UINT i=0;i<8;++i){if(i>=2&&raw[i])matched=false;if(raw[i])raw[i]->Release();}
        return matched;
    }
    static bool UIEligible(ID3D11DeviceContext* c,const JSON& state,const JSON& command,
                           std::span<const afw_native_targets::Slot> slots){
        if(state.value("kind","")!="raster"||(command.value("kind",0u)!=2&&command.value("kind",0u)!=3)||
            !state.contains("vs")||!state["vs"].is_object()||!state.contains("ps")||!state["ps"].is_object()||
            state["vs"].value("sha256",std::string())!="d73502ad118c3187fc70c603be4047566c30113dff71ee3d711a5d43a2db657d"||
            state["ps"].value("sha256",std::string())!="a8d064f5f45aee1f8366327329cb62b72472279e67d3385115869806b773f309")return false;
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),nullptr);
        bool matched=raw[0]&&std::any_of(slots.begin(),slots.end(),[&](const auto& s){
            return s.kind==afw_native_targets::Kind::Color&&s.id==14&&s.texture==Texture(raw[0]);});
        for(UINT i=0;i<8;++i){if(i&&raw[i])matched=false;if(raw[i])raw[i]->Release();}
        return matched&&ReadOnlyDepth(c);
    }
    static bool ReadOnlyDepth(ID3D11DeviceContext* c){
        Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(0,nullptr,&depth);
        if(!depth)return false;
        Ptr<ID3D11DepthStencilState> state;c->OMGetDepthStencilState(&state,nullptr);
        D3D11_DEPTH_STENCIL_DESC desc{};
        if(state)state->GetDesc(&desc);else {desc.DepthEnable=TRUE;desc.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;}
        const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
        const auto keepsStencil=[](const D3D11_DEPTH_STENCILOP_DESC& face){
            return face.StencilFailOp==D3D11_STENCIL_OP_KEEP&&face.StencilDepthFailOp==D3D11_STENCIL_OP_KEEP&&
                face.StencilPassOp==D3D11_STENCIL_OP_KEEP;
        };
        // Require a non-writing pipeline even when the original view itself
        // is read-only: the independent owner's private DSV is writable.
        return (!desc.DepthEnable||desc.DepthWriteMask==D3D11_DEPTH_WRITE_MASK_ZERO)&&
            (!desc.StencilEnable||!desc.StencilWriteMask||(keepsStencil(desc.FrontFace)&&keepsStencil(desc.BackFace)))&&
            !effects.depth&&!effects.stencil&&!effects.uav&&!effects.streamOutput;
    }
    const NativeMaterialViews* Prepare(ID3D11DeviceContext* c,DepthStream& stream,const Rules& rules,bool waterMask=false,bool ui=false,bool forward=false){
        views_={};active_={};if(Failed())return nullptr;
        if(!rules.eyes.Valid()||(!images_.empty()&&eyes_.Mask()!=rules.eyes.Mask())){Fail("material_eye_domain");return nullptr;}eyes_=rules.eyes;
        auto reject=[&](const char* reason)->const NativeMaterialViews*{Fail(reason);return nullptr;};
        Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(0,nullptr,&depth);
        if(!stream.IsMain(Texture(depth.Get()).Get()))return reject("material_depth_identity");
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),nullptr);
        std::array<Ptr<ID3D11RenderTargetView>,8> rt;
        for(UINT i=0;i<8;++i)rt[i].Attach(raw[i]);
        if(ui&&(waterMask||!rt[0]||!ReadOnlyDepth(c)))return reject("ui_target_contract");
        if(forward&&(waterMask||ui||!rt[0]||!rt[1]||!rt[2]||rt[3]||rt[4]||rt[5]||rt[6]||rt[7]))return reject("forward_target_layout");
        if(ui)for(UINT i=1;i<8;++i)if(rt[i])return reject("ui_extra_target");
        if(waterMask&&(!rt[0]||!rt[1]||rt[2]||rt[3]||rt[4]||rt[5]||rt[6]||rt[7]))return reject("water_mask_target_layout");
        for(UINT i=0;i<8;++i){
            if((waterMask&&i>=2)||(ui&&i>=1)||(forward&&i>=3))continue;
            auto native=Texture(rt[i].Get());if(!native)return reject("material_target_missing");
            D3D11_TEXTURE2D_DESC td{};native->GetDesc(&td);D3D11_RENDER_TARGET_VIEW_DESC vd{};rt[i]->GetDesc(&vd);
            if(td.Width!=rules.width||td.Height!=rules.height||td.ArraySize!=1||td.MipLevels!=1||td.SampleDesc.Count!=1||
                td.SampleDesc.Quality||vd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice)
                return reject("material_target_extent");
            auto found=images_.find(native.Get());
            if(found==images_.end()){
                if(images_.size()>=16)return reject("material_target_budget");
                Image image;image.native=native;image.format=vd.Format;
                td.BindFlags=D3D11_BIND_RENDER_TARGET;td.Usage=D3D11_USAGE_DEFAULT;td.CPUAccessFlags=td.MiscFlags=0;
                if(FAILED(zeroTextures_.Create(c,td,eyes_.Size()!=2,image.atlas))||
                    FAILED(device->CreateRenderTargetView(image.atlas.Get(),&vd,&image.view)))return reject("material_allocation");
                // A selected-eye atlas is zeroed on the GPU; compact seeds
                // below replace only the current eye before any draw.
                // Format-sized accounting uses the same readback pixel formats
                // supported by the surrounding material comparison pipeline.
                image.bytes=uint64_t(td.Width)*td.Height*afw_native_mirror::ImageComparison::Bytes(td.Format);bytes_+=image.bytes;
                found=images_.emplace(native.Get(),std::move(image)).first;
            }
            auto& image=found->second;if(image.format!=vd.Format)return reject("material_view_format_changed");
            const auto revision=stream.ContentRevision(native.Get());
            if(image.dirty&&image.sourceRevision!=revision)return reject("material_dirty_source_changed");
            if(!image.dirty){
                std::array<Ptr<ID3D11Texture2D>,2> sources;
                for(auto eye:eyes_){
                    sources[eye]=stream.Get(native.Get(),eye);if(!sources[eye])return reject("material_seed_provenance");
                    D3D11_TEXTURE2D_DESC sd{};sources[eye]->GetDesc(&sd);
                    if(sd.Width*2!=td.Width||sd.Height!=td.Height||sd.Format!=td.Format)return reject("material_seed_extent");
                }
                const auto bytes=uint64_t(td.Width/2)*td.Height*afw_native_mirror::ImageComparison::Bytes(td.Format)*eyes_.Size();
                if(image.seedSources==sources&&image.sourceRevision==revision){++seedReuses_;avoidedSeedBytes_+=bytes;}
                else{
                    for(auto eye:eyes_){
                        c->CopySubresourceRegion(image.atlas.Get(),0,eye*(td.Width/2),0,0,sources[eye].Get(),0,nullptr);++seeds_;
                    }
                    image.seedSources=std::move(sources);image.sourceRevision=revision;seedBytes_+=bytes;
                }
            }
            for(auto eye:eyes_)views_[eye][i]=image.view;active_[i]=native.Get();
        }return &views_;
    }
    void Commit(){if(Failed())return;for(auto target:active_)if(target){auto& image=images_.at(target);image.dirty=true;++image.writeSerial;}++draws_;}
    uint64_t WriteSerial(ID3D11Resource* source)const{if(Failed())return 0;for(const auto& [_,image]:images_)if(image.native.Get()==source)return image.writeSerial;return 0;}
    bool Flush(ID3D11DeviceContext* c,DepthStream& stream,const Access* access=nullptr,bool ownsOutputs=false,bool auditExports=false){
        if(Failed())return false;
        for(auto& [target,image]:images_)if(image.dirty){
            if(access&&access->complete&&!access->reads.contains(target)&&(ownsOutputs||!access->writes.contains(target))){
                ++deferredExports_;if(access->resourceOperation)++operationDeferred_;continue;}
            if(auditExports&&!CaptureExport(c,image)){Fail("forward_export_audit");return false;}
            if(!stream.ImportMaterialColor(c,target,{image.atlas.Get(),image.atlas.Get()})){
                Fail("material_consumer_commit");return false;}
            image.sourceRevision=stream.ContentRevision(target);image.dirty=false;++flushes_;exportBytes_+=image.bytes/2*eyes_.Size();
            if(access&&access->resourceOperation)++operationExports_;
        }return true;
    }
    bool Touches(const afw_native_resource::Operation& op)const{
        Ptr<ID3D11Resource> destination=op.destination;if(op.view)op.view->GetResource(&destination);
        for(const auto& [target,image]:images_)if(target==destination.Get()||target==op.source)return true;
        return op.kind==afw_native_resource::Kind::CommandList;
    }
    bool Failed()const{return !failure_.empty();}
    JSON ZeroInitialization()const{return zeroTextures_.Report();}
    uint64_t AuditReadbackBytes()const{uint64_t bytes=0;for(const auto& [target,image]:images_)if(image.auditNative[eyes_.First()]){
        bytes+=image.bytes*eyes_.Size();if(image.controlSnapshot[eyes_.First()])bytes+=image.bytes*eyes_.Size();if(image.seedNative[eyes_.First()])bytes+=image.bytes*eyes_.Size();}return bytes;}
    JSON MatchedAuditResults(ID3D11DeviceContext* c)const{JSON result=JSON::array();
        for(const auto& [target,image]:images_)if(image.controlPrimary)for(auto eye:eyes_)
            result.push_back({{"eye",eye},{"drawsAtCapture",image.auditDraws},
                {"comparison",SceneComparison::Compare(c,image.controlSnapshot[eye].Get(),image.auditOwned[eye].Get())}});
        return result;
    }
    JSON SeedAuditResults(ID3D11DeviceContext* c)const{JSON result=JSON::array();
        for(const auto& [target,image]:images_)if(image.controlPrimary)for(auto eye:eyes_)
            result.push_back({{"eye",eye},{"comparison",SceneComparison::Compare(c,image.seedNative[eye].Get(),image.seedOwned[eye].Get())}});
        return result;
    }
    JSON AuditResults(ID3D11DeviceContext* c,std::span<const afw_native_targets::Slot> slots)const{
        JSON result=JSON::array();
        for(const auto& [target,image]:images_){
            auto slot=std::find_if(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.texture.Get()==target;});
            if(slot==slots.end())continue;
            for(auto eye:eyes_){JSON row={{"target",slot->id},{"eye",eye},{"drawsAtCapture",image.auditDraws}};
                row["comparison"]=SceneComparison::Compare(c,image.auditNative[eye].Get(),image.auditOwned[eye].Get());result.push_back(std::move(row));}
        }return result;
    }
    JSON Report()const{return {{"zeroInitialization",zeroTextures_.Report()},{"failure",failure_},{"draws",draws_},{"images",images_.size()},
        {"activeEyeMask",eyes_.Mask()},{"compactSeeds",seeds_},{"consumerFlushes",flushes_},{"nativeColorSeeds",0},
        {"seedReuses",seedReuses_},{"seedBytes",seedBytes_},{"avoidedSeedBytes",avoidedSeedBytes_},
        {"seedCache","compact_source_identity_and_revision"},
        {"exportBytes",exportBytes_},{"deferredExportChecks",deferredExports_},{"exportPolicy","referenced_inputs_or_foreign_outputs"},
        {"operationExports",operationExports_},{"operationDeferredChecks",operationDeferred_},
        {"bytes",bytes_},{"allocationCount",images_.size()},{"previousLayoutBytes",bytes_*2},
        {"matchedAuditDraws",controlDraws_},{"auditNativeDepthCopies",controlDepthCopies_},
        {"storageLayout","shared_native_address_atlas"},{"initialClears",0},
        {"oneCameraPerImage",false},{"oneCameraPerDraw",true},{"disjointEyeRegions",true},{"nativePixelShaderPreserved",true},
        {"nativeMaterialInputsPreserved",true},{"performanceMeasured",false}};}
};
}
