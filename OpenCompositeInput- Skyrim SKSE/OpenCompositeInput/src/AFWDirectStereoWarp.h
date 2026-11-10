#pragma once
#include "AFWFinishedFrameWarp.h"
#include "AFWFinishedFramePlayer.h"
#include "AFWDirectStereoConstants.h"
#include "AFWDirectStereoPost.h"
#include "AFWDirectStereoProjection.h"
#include "AFWDirectStereoWater.h"
#include "AFWDirectStereoTiming.h"
#include "AFWDirectStereoEvidence.h"
#include <chrono>

namespace afw_direct {
// Live adapter, not the diagnostic command recorder. Original real-eye material
// draws feed retained player positions. Finished color is sealed BEFORE UI;
// only that real-eye scene can enter the existing finished-eye reconstruction.
// Native current stereo UI is kept as a separate final layer in this first
// timing integration. Its omitted-eye world occlusion is not yet certified.
class LiveWarp {
    using Bytes=afw_compact_shader::Bytes;
    using JSON=nlohmann::json;
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    afw_compact_trial::FinishedFrameWarp warp_;
    afw_compact_trial::FinishedFramePlayer player_;
    afw_compact_trial::FinishedFrameGeometry geometry_;
    afw_compact_trial::FinishedFrameOutput source_;
    afw_compact_trial::FinishedFrameCamera camera_;
    LiveWater water_;bool waterEnabled_=false,staticAppearance_=false,materialEnabled_=false;uint64_t waterFrames_=0,waterHistoryFrames_=0,appearanceFrames_=0,materialFrames_=0;
    std::shared_ptr<afw_compact_trial::FinishedFrameStorage> storage_=std::make_shared<afw_compact_trial::FinishedFrameStorage>();
    Ptr<ID3D11DeviceContext1> c_;Ptr<ID3D11Device> d_;Ptr<ID3DDeviceContextState> state_;
    Ptr<ID3D11Texture2D> final_,depth_,depthCopy_,motion_,ui_,packed_;
    Ptr<ID3D11UnorderedAccessView> packedUAV_;Ptr<ID3D11ComputeShader> compose_;Ptr<ID3D11Buffer> origin_;
    Bytes composeCode_;
    UINT width_=0,height_=0,frame_=0,eye_=0,lastFrame_=0;
    uint64_t generation_=1,completed_=0,history_=0,playerDraws_=0;
    bool enabled_=false,prepared_=false,active_=false,world_=false,observedWorld_=false,observedUI_=false,previousCameraReady_=false;
    uint64_t uiFrames_=0;
    bool specializedWorld_=false,historyPrimary_=false,cooperativeMaterial_=false,fusedFinal_=false;
    PairedEvidence evidence_;
    std::string failure_;
    static Bytes Load(const JSON& p){
        std::ifstream f(std::filesystem::path(p.at("path").get<std::string>()),std::ios::binary);
        Bytes b{std::istreambuf_iterator<char>(f),{}};afw_compact_shader::Digest hash{};
        if(b.empty()||b.size()>512*1024||!afw_compact_shader::Hash(b,hash)||afw_compact_shader::Hex(hash)!=p.at("sha256").get<std::string>())
            throw std::runtime_error("live_warp_program_hash");return b;
    }
    bool Target(void* renderer,afw_native_targets::Kind kind,UINT id,DXGI_FORMAT format,Ptr<ID3D11Texture2D>& result){
        ID3D11Texture2D* t=nullptr;D3D11_TEXTURE2D_DESC s{};
        if(!afw_native_targets::Borrow(renderer,kind,id,t,s)||!t||s.Width!=width_*2||s.Height!=height_||s.Format!=format||
            s.MipLevels!=1||s.ArraySize!=1||s.SampleDesc.Count!=1)return false;
        Ptr<ID3D11Device> owner;t->GetDevice(&owner);if(owner!=d_)return false;result=t;return true;
    }
public:
    void Enable(const JSON& manifest){
        std::array<Bytes,4> world,player;
        if(manifest.at("world").size()!=4||manifest.at("player").size()!=4)throw std::runtime_error("live_warp_program_count");
        for(unsigned i=0;i<4;++i){world[i]=Load(manifest.at("world").at(i));player[i]=Load(manifest.at("player").at(i));}
        if(manifest.contains("historySecondaryWorld")){if(manifest.at("historySecondaryWorld").size()!=2)throw std::runtime_error("live_secondary_program_count");
            for(UINT i=0;i<2;++i)world[i]=Load(manifest.at("historySecondaryWorld").at(i));}
        if(manifest.value("cacheUsability",false))warp_.EnableUsabilityCache();
        if(manifest.contains("waterFusedResolve")){
            if(!manifest.contains("historyPrimaryResolve")||!manifest.contains("waterHistoryPrimary"))throw std::runtime_error("live_fused_resolve_contract");
            warp_.EnableWaterResolve(Load(manifest.at("waterFusedResolve")));
        }
        if(manifest.value("playerDepthRanges",false)){
            Ptr<ID3D11ShaderReflection> mask,color;D3D11_SHADER_BUFFER_DESC limits{},ranges{};D3D11_SHADER_INPUT_BIND_DESC binding{};
            if(FAILED(D3DReflect(player[1].data(),player[1].size(),IID_PPV_ARGS(&mask)))||
                FAILED(D3DReflect(player[2].data(),player[2].size(),IID_PPV_ARGS(&color)))||
                FAILED(mask->GetConstantBufferByName("Limits")->GetDesc(&limits))||limits.Size!=32||
                FAILED(color->GetConstantBufferByName("HistoricalDepthRanges")->GetDesc(&ranges))||ranges.Size!=sizeof(afw_finished_player::DepthRanges)||
                FAILED(color->GetResourceBindingDescByName("HistoricalDepthRanges",&binding))||binding.BindPoint!=1)
                throw std::runtime_error("live_player_depth_range_contract");
            player_.EnableDepthRanges();
        }
        warp_.Enable(std::move(world));player_.Enable(std::move(player),Load(manifest.at("background")));
        player_.EnableEdge(Load(manifest.at("edgeCompose")),Load(manifest.at("edgeBackground")));
        if(manifest.contains("finalComposePacked")){
            auto code=Load(manifest.at("finalComposePacked"));Ptr<ID3D11ShaderReflection> reflection;
            D3D11_SHADER_BUFFER_DESC crop{};D3D11_SHADER_INPUT_BIND_DESC ui{},output{};UINT x=0,y=0,z=0;
            if(FAILED(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection))))throw std::runtime_error("live_final_compose_contract");
            reflection->GetThreadGroupSize(&x,&y,&z);
            if(x!=8||y!=8||z!=1||FAILED(reflection->GetConstantBufferByName("Crop")->GetDesc(&crop))||crop.Size!=sizeof(afw_finished_player::PackedCrop)||
                FAILED(reflection->GetResourceBindingDescByName("currentUI",&ui))||ui.Type!=D3D_SIT_TEXTURE||ui.BindPoint!=4||
                FAILED(reflection->GetResourceBindingDescByName("resultColor",&output))||output.Type!=D3D_SIT_UAV_RWTYPED||output.BindPoint!=0)
                throw std::runtime_error("live_final_compose_contract");
            player_.EnablePacked(std::move(code));fusedFinal_=true;
        }
        warp_.EnableEdge(Load(manifest.at(manifest.contains("historyPrimaryResolve")?"historyPrimaryResolve":"edgeResolve")));
        historyPrimary_=manifest.contains("historyPrimaryResolve");
        if(historyPrimary_!=manifest.contains("historyPrimaryWorld")||historyPrimary_!=manifest.contains("waterHistoryPrimary")||historyPrimary_!=manifest.contains("historySecondaryWorld"))throw std::runtime_error("live_history_primary_bundle");
        if(manifest.contains("historyWorld")){
            if(manifest.at("historyWorld").size()!=2)throw std::runtime_error("live_history_program_count");
            const auto& history=manifest.at(manifest.contains("historyPrimaryWorld")?"historyPrimaryWorld":"historyWorld");
            if(history.size()!=2)throw std::runtime_error("live_primary_history_program_count");
            warp_.EnableHistory({Load(history.at(0)),Load(history.at(1))});
            specializedWorld_=true;
        }
        if(manifest.contains("waterDetail")){
            // Separate key: old post-resolve bytecode interprets alpha as
            // ownership, whereas this current layer carries edge confidence.
            const bool primary=manifest.contains("waterHistoryPrimary");
            warp_.EnableWater(Load(manifest.at(primary?"waterHistoryPrimary":manifest.contains("waterAppearance")?"waterAppearance":"waterTemporal")),3);
            if(primary||manifest.contains("waterAppearance")){warp_.EnableStaticAppearance(primary?2:1);staticAppearance_=true;}
            for(const auto& program:manifest.at("waterMaterials"))water_.MaterialProgram(Load(program));
            waterEnabled_=true;
        }
        cooperativeMaterial_=manifest.value("cooperativeMaterial",false);
        if(cooperativeMaterial_&&!manifest.contains("materialMotion"))throw std::runtime_error("live_material_group_contract");
        if(manifest.contains("materialMotion")){
            if(!historyPrimary_||!waterEnabled_||!staticAppearance_)throw std::runtime_error("live_material_history_bundle");
            auto code=Load(manifest.at("materialMotion"));Ptr<ID3D11ShaderReflection> reflection;
            UINT x=0,y=0,z=0;
            if(FAILED(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection))))throw std::runtime_error("live_material_group_contract");
            reflection->GetThreadGroupSize(&x,&y,&z);
            if(x!=(cooperativeMaterial_?32u:8u)||y!=(cooperativeMaterial_?1u:8u)||z!=1)throw std::runtime_error("live_material_group_contract");
            warp_.EnableMaterialMotion(std::move(code),cooperativeMaterial_);
            materialEnabled_=true;
        }
        // A distinct manifest entry prevents loading the old single-eye-output
        // shader against the packed destination after a stale deployment.
        composeCode_=Load(manifest.at("uiComposePacked"));enabled_=true;
    }
    bool Enabled()const{return enabled_;}
    void EnableEvidence(const std::filesystem::path& directory){evidence_.Enable(directory);}
    void EvidenceFrame(UINT frame,UINT eye,int mode,bool settled){evidence_.Begin(c_.Get(),frame,eye,mode,settled);}
    const auto EvidenceReport()const{return evidence_.Report();}
    void EvidenceMetadata(const char* key,const JSON& value){evidence_.Metadata(key,value);}
    bool Ready()const{return prepared_&&failure_.empty()&&previousCameraReady_&&observedWorld_&&observedUI_;}
    const afw_finished_world::Camera* CurrentCamera(UINT eye)const{return camera_.Ready()&&eye<2?&camera_.Cameras()[eye]:nullptr;}
    bool Active()const{return active_&&failure_.empty();}
    bool SourceIdentity(ID3D11Texture2D* t)const{return prepared_&&t==final_.Get();}
    const auto& Failure()const{return failure_;}
    void Fail(const char* reason){if(failure_.empty())failure_=reason;active_=false;geometry_.Cancel();ClearHistory();}
    void ClearHistory(){warp_.ClearHistory();player_.ClearHistory();source_.Reset();++generation_;}
    // All image allocations occur during the unmeasured native preparation.
    bool Prepare(ID3D11DeviceContext* c,void* renderer,UINT atlasWidth,UINT height){
        if(!enabled_||!c||!atlasWidth||(atlasWidth&1))return false;
        if(prepared_){
            if(width_*2!=atlasWidth||height_!=height)Fail("live_warp_resolution_changed");
            auto same=[&](afw_native_targets::Kind kind,UINT id,ID3D11Texture2D* expected){ID3D11Texture2D* t=nullptr;D3D11_TEXTURE2D_DESC td{};
                return afw_native_targets::Borrow(renderer,kind,id,t,td)&&t==expected;};
            if(!same(afw_native_targets::Kind::Color,114,final_.Get())||!same(afw_native_targets::Kind::Depth,0,depth_.Get())||
                !same(afw_native_targets::Kind::Color,7,motion_.Get())||!same(afw_native_targets::Kind::Color,14,ui_.Get()))Fail("live_warp_targets_changed");
            return failure_.empty();
        }
        width_=atlasWidth/2;height_=height;c->GetDevice(&d_);
        if(!Target(renderer,afw_native_targets::Kind::Color,114,DXGI_FORMAT_R8G8B8A8_UNORM,final_)||
            !Target(renderer,afw_native_targets::Kind::Depth,0,DXGI_FORMAT_R24G8_TYPELESS,depth_)||
            !Target(renderer,afw_native_targets::Kind::Color,7,DXGI_FORMAT_R16G16_FLOAT,motion_)||
            !Target(renderer,afw_native_targets::Kind::Color,14,DXGI_FORMAT_R8G8B8A8_UNORM,ui_))return false;
        Ptr<ID3D11Device1> d1;if(FAILED(d_.As(&d1))||FAILED(c->QueryInterface(IID_PPV_ARGS(&c_))))return false;
        // D3D11 depth-stencil copies must cover the entire subresource. Copy
        // once into plain typeless storage before cropping the selected half.
        D3D11_TEXTURE2D_DESC depthDesc{};depth_->GetDesc(&depthDesc);depthDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(d_->CreateTexture2D(&depthDesc,nullptr,&depthCopy_)))return false;
        if(waterEnabled_&&!water_.Prepare(d_.Get(),width_,height_,depthCopy_.Get()))return false;
        auto level=d_->GetFeatureLevel();if(FAILED(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_)))return false;
        if(!warp_.Prepare(c,width_,height_)||!player_.Prepare(c,width_,height_))return false;
        std::vector<std::shared_ptr<afw_compact_trial::FinishedFrameStorage::Bank>> banks;bool reused=false;
        for(unsigned i=0;i<3;++i){auto b=storage_->Acquire(d_.Get(),width_,height_,reused,29);if(!b)return false;banks.push_back(std::move(b));}
        geometry_.Begin(c,0,generation_,0,width_,height_);geometry_.Finish(false);
        D3D11_TEXTURE2D_DESC td{};td.Width=width_*2;td.Height=height_;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(d_->CreateTexture2D(&td,nullptr,&packed_))||FAILED(d_->CreateUnorderedAccessView(packed_.Get(),nullptr,&packedUAV_)))return false;
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;const UINT zero[4]{};D3D11_SUBRESOURCE_DATA initial{zero};
        if(FAILED(d_->CreateBuffer(&bd,&initial,&origin_))||FAILED(d_->CreateComputeShader(composeCode_.data(),composeCode_.size(),nullptr,&compose_)))return false;
        prepared_=true;return true;
    }
    void Begin(UINT frame,UINT eye,bool active){
        previousCameraReady_=camera_.Ready();camera_.Reset();world_=false;active_=active&&prepared_&&failure_.empty();
        if(!active_||frame!=lastFrame_+1u)ClearHistory();
        frame_=frame;eye_=eye;lastFrame_=frame;
        if(Active()){
            if(!source_.Begin(c_.Get(),frame_,generation_,eye_,width_,height_,storage_,false,true))throw std::runtime_error("live_warp_storage");
            geometry_.Begin(c_.Get(),frame_,generation_,eye_,width_,height_);
            if(waterEnabled_)water_.Begin(frame_,eye_,generation_);
        }
    }
    void Resource(const afw_native_resource::Operation& op){if(Active()&&waterEnabled_)water_.Resource(op);}
    void WaterMaterial(ID3D11DeviceContext* c,const Constants& constants){if(Active()&&waterEnabled_)water_.MaterialDraw(c,constants);}
    void WaterBlend(ID3D11DeviceContext* c){if(Active()&&waterEnabled_)water_.Blend(c);}
    void Camera(ID3D11DeviceContext* c,const Bytes& code,const Constants& constants,int64_t frameTime=0){
        if(!prepared_||camera_.Ready()||!failure_.empty())return;
        // Explicit times let frozen fixtures test color independently of host
        // compilation/readback stalls. Live callers use the steady clock.
        const auto time=frameTime?frameTime:std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // Native shaders use previous camera of the SAME physical eye.
        camera_.Observe(c,code,[&](ID3D11Buffer* b){return constants.Bytes(b);},frame_,generation_,time,width_,height_,2);
    }
    std::unique_ptr<afw_compact_trial::FinishedFrameGeometry::Lease> PlayerDraw(ID3D11DeviceContext* c,const Bytes& code,UINT count,UINT instances,bool rasterize=true){
        if(!Active())return {};
        Ptr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);Ptr<ID3D11Resource> resource;if(rt)rt->GetResource(&resource);
        // Material color only; utility depth draws must not duplicate positions.
        if(!resource)return {};
        D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);Ptr<ID3D11RasterizerState> rs;c->RSGetState(&rs);
        if(n!=1)throw std::runtime_error("live_player_viewport");
        ++playerDraws_;
        return std::make_unique<afw_compact_trial::FinishedFrameGeometry::Lease>(&geometry_,c,eye_,true,code,count,instances,vp,rs.Get(),rasterize);
    }
    void World(ID3D11DeviceContext* c){
        if(!prepared_||!failure_.empty())return;
        Ptr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);Ptr<ID3D11Resource> r;if(rt)rt->GetResource(&r);
        if(r.Get()!=final_.Get())return;
        observedWorld_=true;
        if(Active()){if(world_||!source_.NativeWorld(c,final_.Get()))throw std::runtime_error("live_world_boundary");world_=true;}
        if(Active())evidence_.Add(c,"native_world_atlas",final_.Get());
    }
    bool MatchesProjection(const std::array<float,8>& raw)const{
        if(!camera_.Ready())return false;
        std::array<float,8> observed{};
        for(UINT e=0;e<2;++e){const auto& f=camera_.Cameras()[e].renderFov;
            observed[e*4]=f[0];observed[e*4+1]=f[1];observed[e*4+2]=f[3];observed[e*4+3]=f[2];}
        ProjectionWitness witness;witness.Observe(raw);if(!witness.Check(width_*2,height_,false))return false;
        witness.Observe(observed);return witness.Check(width_*2,height_,true);
    }
    void UI(ID3D11DeviceContext* c){
        if(!prepared_||!failure_.empty())return;
        observedUI_=true;
        if(Active()){
            if(!source_.NativeUI(c,ui_.Get()))throw std::runtime_error("live_ui_boundary");
            evidence_.Add(c,"native_ui_atlas",ui_.Get());
            ++uiFrames_;
        }
    }
    ID3D11Texture2D* Complete(ID3D11Texture2D* submitted,const std::array<float,8>& projection,DirectTimer* timer=nullptr){
        if(!Active()||!world_||submitted!=final_.Get()||!MatchesProjection(projection))throw std::runtime_error("live_finished_source_identity");
        if(timer)timer->WarpStage(0);
        c_->CopyResource(depthCopy_.Get(),depth_.Get());
        if(!source_.NativeSeal(c_.Get(),final_.Get(),depthCopy_.Get(),motion_.Get()))throw std::runtime_error("live_finished_seal");
        if(timer)timer->WarpStage(1);
        auto* mask=player_.Source(source_,camera_,geometry_);
        if(timer)timer->WarpStage(2);
        // Actual jittered matrices remain in both reprojection transforms.
        // Only history admission tolerates a bounded one-pixel center shift;
        // the runtime's fixed projection witness still forbids FOV drift.
        const auto* water=waterEnabled_?water_.Seal():nullptr;
        if(evidence_.Active()){
            evidence_.Add(c_.Get(),"native_final_atlas",final_.Get());
            evidence_.Add(c_.Get(),"source_depth",source_.View(2,frame_,generation_));
            evidence_.Add(c_.Get(),"source_motion",source_.View(3,frame_,generation_));evidence_.Add(c_.Get(),"source_player",mask);
            if(water){evidence_.Add(c_.Get(),"source_water",water->View(1,frame_,generation_,eye_));evidence_.Add(c_.Get(),"source_opaque",water->View(0,frame_,generation_,eye_));}
            const char* oldNames[]{"history_color","history_depth","history_motion","history_player"};
            for(UINT i=0;i<4;++i)if(auto* view=warp_.PreviousPlane(i))evidence_.Add(c_.Get(),oldNames[i],view);
            if(auto* view=warp_.PreviousWater())evidence_.Add(c_.Get(),"history_water",view);
            const auto& old=warp_.PreviousCamera();
            evidence_.Metadata("historyCamera",{{"view",old.view},{"vp",old.vp},{"previousVP",old.previousVP},{"origin",old.origin},
                {"previousOrigin",old.previousOrigin},{"renderFov",old.renderFov},{"displayFov",old.displayFov},{"crop",old.crop},
                {"sourceWidth",old.sourceWidth},{"sourceHeight",old.sourceHeight},{"eye",old.eye},{"sequence",old.sequence},
                {"generation",old.generation},{"sceneEpoch",old.sceneEpoch},{"displayTime",old.displayTime}});
        }
        auto report=warp_.Execute(c_.Get(),source_,camera_,false,mask,water,100000000ll,1.001f);
        evidence_.Metadata("reconstruction",report);
        evidence_.Add(c_.Get(),"warped_world",warp_.Color()->texture.Get());evidence_.Add(c_.Get(),"warped_depth",warp_.Depth()->texture.Get());
        waterFrames_+=report.at("waterDetail").value("applied",false);
        waterHistoryFrames_+=report.at("waterDetail").value("sameEyeHistoryAvailable",false);
        appearanceFrames_+=report.at("waterDetail").value("staticAppearanceAvailable",false);
        materialFrames_+=report.at("materialMotion").value("applied",false);
        if(timer)timer->WarpStage(3);
        const auto edge=warp_.Edge();
        const afw_finished_player::PackedTarget packedTarget{packedUAV_.Get(),source_.View(4,frame_,generation_),(1-eye_)*width_};
        player_.Complete(c_.Get(),warp_.Color(),warp_.Depth(),false,100000000ll,1.001f,&edge,fusedFinal_?&packedTarget:nullptr);
        if(!fusedFinal_)evidence_.Add(c_.Get(),"warped_player_composite",player_.Color()->texture.Get());
        evidence_.Metadata("finalPackedComposition",fusedFinal_);
        geometry_.Finish(false);
        if(timer)timer->WarpStage(4);
        if(!fusedFinal_){
        Ptr<ID3DDeviceContextState> old;c_->SwapDeviceContextState(state_.Get(),&old);
        struct Restore{ID3D11DeviceContext1* c;Ptr<ID3DDeviceContextState> old;~Restore(){c->ClearState();c->SwapDeviceContextState(old.Get(),nullptr);}} restore{c_.Get(),old};
        c_->ClearState();const UINT origin[]{0,(1-eye_)*width_,width_,height_};
        c_->UpdateSubresource(origin_.Get(),0,nullptr,origin,0,0);c_->CSSetConstantBuffers(0,1,origin_.GetAddressOf());
        ID3D11ShaderResourceView* inputs[]{player_.Color()->srv.Get(),source_.View(4,frame_,generation_)};
        c_->CSSetShaderResources(0,2,inputs);c_->CSSetUnorderedAccessViews(0,1,packedUAV_.GetAddressOf(),nullptr);
        c_->CSSetShader(compose_.Get(),nullptr,0);c_->Dispatch((width_+7)/8,(height_+7)/8,1);c_->ClearState();
        }
        const D3D11_BOX targetBox{(1-eye_)*width_,0,0,(2-eye_)*width_,height_,1};
        evidence_.Add(c_.Get(),"generated_final",packed_.Get(),&targetBox);evidence_.Finish(c_.Get());
        if(timer)timer->WarpStage(5);
        if(timer)timer->WarpStage(6);
        ++completed_;history_+=report.value("historyUsed",false);return packed_.Get();
    }
    JSON Report()const{return {{"enabled",enabled_},{"prepared",prepared_},{"ready",Ready()},{"failure",failure_},
        {"completed",completed_},{"historyUsed",history_},{"retainedPlayerDraws",playerDraws_},{"mixedPlayerDepthFrames",player_.MixedDepthFrames()},{"worldBoundarySeen",observedWorld_},
        {"cameraReady",camera_.Ready()},{"camera",camera_.Report()},{"storageAllocations",storage_->Allocations()},
        {"sceneInputs","selected real-eye postprocessed world, depth, motion; no native partner scene"},
        {"uiPolicy","stereo producer preserved; snapshot at native UI composite; target world occlusion not yet certified"},
        {"uiBoundarySeen",observedUI_},{"uiFrames",uiFrames_},
        {"waterDetailAdapter",waterEnabled_},{"waterFrames",waterFrames_},{"water",water_.Report()},
        {"phaseSpecializedWorld",specializedWorld_},{"worldHistoryPrimary",historyPrimary_},
        {"directPackedComposition",true},{"compositeSnapshotOmitted",true},
        {"finalPackedComposition",fusedFinal_},{"finalIntermediateBytesAvoided",fusedFinal_?uint64_t(width_)*height_*8:0},
        {"edgeConfidenceComposition",true},{"waterBeforeHistoryResolve",waterEnabled_},{"waterSameEyeHistoryAvailableFrames",waterHistoryFrames_},
        {"staticAppearanceEnabled",staticAppearance_},{"staticAppearanceAvailableFrames",appearanceFrames_},
        {"materialMotionEnabled",materialEnabled_},{"materialMotionFrames",materialFrames_},{"cooperativeMaterial",cooperativeMaterial_},
        {"staticAppearancePixelAcceptanceMeasured",false},
        {"copyBytesAvoidedPerGeneratedFrame",uint64_t(width_)*height_*8},
        {"storageOwnedBytes",storage_->OwnedBytes()},
        {"worldPostProcessingAfterWarp",false},{"historyMaxMilliseconds",100}};}
};
}
