#pragma once
#include "AFWCompactDepthStream.h"
#include "AFWCompactConnectedCompute.h"
#include "AFWCompactDrawVisibility.h"
#include "AFWCompactRasterPhaseProbe.h"
#include "AFWCompactColorTrace.h"
#include "AFWCompactVertexCapture.h"
#include "AFWCompactNativeStore.h"
#include "AFWNativeCoordinateDepth.h"
#include "AFWNativeCoordinateMaterials.h"
#include "AFWPreviousEyeConstants.h"
#include "AFWFinishedFrameWarp.h"
#include "AFWFinishedFramePlayer.h"
#include "AFWFinishedFrameUI.h"
#include "AFWFinishedFramePair.h"
#include "AFWFinishedBoundary.h"
#include "AFWProducerContinuation.h"
#include "AFWFinishedPairConsumer.h"
#include "AFWFinishedPairRoute.h"
#include "AFWSelectedCubemap.h"
#include <chrono>

namespace afw_compact_trial {
// One draw's two camera results survive until the original draw has executed.
// The caller holds the observer recursion guard throughout Issue/Compare.
class Draw {
    std::array<afw_compact_resources::Map,2> maps_;
    std::array<Ptr<ID3D11Texture2D>,2> before_;
    std::vector<Ptr<ID3D11Texture2D>> outputs_;
    std::vector<JSON> outputLabels_;
    uint64_t generation_=0;
    DrawVisibility visibility_;
public:
    std::string failure;
    JSON pipeline;
    bool Reject(const char* why){failure=why;return false;}
    uint64_t ReadbackBytes()const{
        uint64_t bytes=0;for(const auto& t:outputs_){D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
            bytes+=uint64_t(d.Width)*d.Height*afw_native_mirror::ImageComparison::Bytes(d.Format)*2;}
        if(!outputs_.empty()){D3D11_TEXTURE2D_DESC d{};outputs_[0]->GetDesc(&d);
            bytes+=uint64_t(d.Width)*d.Height*afw_native_mirror::ImageComparison::Bytes(d.Format);}
        return bytes;
    }
    bool Issue(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,
        const Program& vs,const Program& ps,const JSON& state,const JSON& command,const UploadReader& reader,
        uint64_t generation,uint64_t remaining,const DepthStream* connected=nullptr,bool measureVisibility=false,
        std::span<const UINT> comparisonColors={},const NativeCoordinateDepth* ownedDepth=nullptr){
        if(!c||!generation||!outputs_.empty()||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return Reject("context");
        if(afw_native_mirror::QueryGuard::Inspect(c).Blocked())return Reject("query_active_or_unknown");
        Ptr<ID3D11Predicate> pred;BOOL pv=FALSE;c->GetPredication(&pred,&pv);if(pred)return Reject("predication");
        auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);if(effects.uav||effects.streamOutput)return Reject("side_effects");
        if(!effects.Writes())return Reject("no_image_writes");
        Ptr<ID3D11DepthStencilState> depthState;UINT stencilRef=0;c->OMGetDepthStencilState(&depthState,&stencilRef);
        D3D11_DEPTH_STENCIL_DESC dd{};
        if(depthState)depthState->GetDesc(&dd);else {dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_LESS;}
        pipeline={{"depthEnabled",bool(dd.DepthEnable)},{"depthFunction",unsigned(dd.DepthFunc)},
            {"depthWriteMask",unsigned(dd.DepthWriteMask)},{"stencilEnabled",bool(dd.StencilEnable)},
            {"stencilReference",stencilRef},{"colorWrites",effects.color},{"depthWrites",effects.depth},{"stencilWrites",effects.stencil},
            {"depthSource",connected?"connected compact clear/draw/copy stream":"current native stereo crop; not compact prepass"},
            {"probeRasterPhase",ps.probeRasterPhase},{"nativeRasterCoordinates",vs.nativeRasterCoordinates}};
        pipeline["nativeRasterStores"]=!ps.nativeStores[0].empty();
        if(ownedDepth)pipeline["depthSource"]="owned native-coordinate single-camera clear/draw stream";
        if(!ps.nativeStores[0].empty())pipeline["nativeStoreOutput"]=NativeStore::OutputState(c);
        if(vs.nativeRasterCoordinates&&!NativeRasterPlacement(c,vs,reader))return Reject("native_raster_placement");
        if(!command.at("kind").is_number_unsigned()&&!command.at("kind").is_number_integer())return Reject("draw_kind");
        const UINT kind=command.at("kind"),instances=command.value("instances",0u);
        if((kind!=2&&kind!=3)||instances<2||(instances&1u))return Reject("stereo_pair");
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        Ptr<ID3D11VertexShader> v;Ptr<ID3D11PixelShader> p;Ptr<ID3D11InputLayout> layout;UINT classes=0;
        c->VSGetShader(&v,nullptr,&classes);if(classes||!v)return Reject("vertex_binding");
        c->PSGetShader(&p,nullptr,&classes);if(classes||!p)return Reject("pixel_binding");c->IAGetInputLayout(&layout);
        if(!layout||!afw_compact_shader::NoteCreation(v.Get(),afw_compact_shader::Stage::Vertex,vs.original)||
           !afw_compact_shader::NoteCreation(p.Get(),afw_compact_shader::Stage::Pixel,ps.original))return Reject("shader_identity");
        std::array<afw_input_layout::Element,32> metadata{};UINT size=sizeof(metadata);
        if(FAILED(layout->GetPrivateData(afw_input_layout::Layout,&size,metadata.data()))||!size||size%sizeof(metadata[0])||size>sizeof(metadata))return Reject("layout_metadata");
        std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
        for(UINT i=0;i<size/sizeof(metadata[0]);++i){const auto& e=metadata[i];if(!memchr(e.semantic,0,sizeof(e.semantic)))return Reject("semantic");
            elements.push_back({e.semantic,e.index,DXGI_FORMAT(e.format),e.slot,e.offset,D3D11_INPUT_CLASSIFICATION(e.classification),e.step});}
        std::map<ID3D11Texture2D*,afw_compact_resources::Allocation> allocations;
        auto own=[&](ID3D11Texture2D* t){afw_compact_resources::Allocation a;if(!rules.Resolve(slots,t,a))return false;allocations.try_emplace(t,a);return true;};
        std::array<ID3D11RenderTargetView*,8> raw{};Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(8,raw.data(),&depth);
        Ptr<ID3D11BlendState> blend;c->OMGetBlendState(&blend,nullptr,nullptr);D3D11_BLEND_DESC blendDesc{};
        if(blend)blend->GetDesc(&blendDesc);else for(auto& target:blendDesc.RenderTarget)target.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        bool eligible=true;
        // Keep the first color for visibility attribution. Additional explicitly
        // selected MRTs isolate material errors without reading every G-buffer.
        auto label=[&](ID3D11Texture2D* t){for(const auto& s:slots)if(s.texture.Get()==t)
            return JSON{{"kind",unsigned(s.kind)},{"target",s.id}};return JSON();};
        for(unsigned i=0;i<raw.size();++i)if(auto rt=raw[i]){auto t=Texture(rt);rt->Release();if(!own(t.Get()))eligible=false;
            else if(effects.color&&blendDesc.RenderTarget[blendDesc.IndependentBlendEnable?i:0].RenderTargetWriteMask){
                auto id=label(t.Get());const bool selected=id.is_object()&&id["kind"]==0&&
                    std::find(comparisonColors.begin(),comparisonColors.end(),id["target"].get<UINT>())!=comparisonColors.end();
                if((outputs_.empty()||selected)&&std::find(outputs_.begin(),outputs_.end(),t)==outputs_.end()){
                    outputs_.push_back(t);outputLabels_.push_back(std::move(id));}}}
        if(depth){auto t=Texture(depth.Get());if(!own(t.Get()))eligible=false;
            else if(std::find(outputs_.begin(),outputs_.end(),t)==outputs_.end()){
                outputs_.push_back(t);outputLabels_.push_back(label(t.Get()));}}
        if(!eligible||outputs_.empty())return Reject("unqualified_output");
        for(const auto& t:outputs_){D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);if(!afw_native_mirror::ImageComparison::Bytes(d.Format))return Reject("comparison_format");}
        if(ReadbackBytes()>remaining)return Reject("readback_budget");
        Ptr<ID3D11Texture2D> root;
        for(const auto& s:slots)if(s.kind==afw_native_targets::Kind::Color&&s.id==1)root=s.texture;
        if(!own(root.Get()))return Reject("root_ownership");
        afw_compact_resources::Inputs inputs;std::vector<Ptr<ID3D11Resource>> borrowed;
        for(unsigned stage=0;stage<2;++stage){const char* name=stage?"ps":"vs";
            for(const auto& b:state.at(name).at("bindings")){
                if(!ShaderResourceBinding(b))continue;
                const UINT slot=b.at("slot");if(slot>=128)return Reject("input_slot");inputs.stage[stage].set(slot);
                Ptr<ID3D11ShaderResourceView> view;if(stage)c->PSGetShaderResources(slot,1,&view);else c->VSGetShaderResources(slot,1,&view);
                if(!view)continue;Ptr<ID3D11Resource> r;view->GetResource(&r);auto t=Texture(view.Get());
                if(t&&own(t.Get()))continue;
                afw_compact_resources::Allocation shadow;
                if(stage==1&&ShadowInput(ps,slot,view.Get(),rules,shadow)){allocations.try_emplace(t.Get(),shadow);continue;}
                if(t){D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
                    if(d.Width==rules.width&&d.Height==rules.height)return Reject("unowned_screen_input");}
                borrowed.push_back(r);
            }
        }
        std::vector<afw_compact_resources::Allocation> list;uint64_t allocationBytes=0;
        for(const auto& [t,a]:allocations){list.push_back(a);const auto b=afw_native_mirror::ImageComparison::Bytes(a.rule.compact.Format);
            allocationBytes+=uint64_t(a.rule.compact.Width)*a.rule.compact.Height*(b?b:16);}
        if(allocationBytes>1024ull*1024*1024)return Reject("allocation_budget");
        afw_compact_shared::Upload vu,pu;
        if(!SharedUpload(c,false,vs,reader,vu)||!SharedUpload(c,true,ps,reader,pu))return Reject("fresh_dimensions_upload");
        if(connected){
            if(!depth||!connected->IsMain(Texture(depth.Get()).Get()))return Reject("connected_main_depth_required");
            for(const auto& [t,a]:allocations)if((a.rule.native.BindFlags&D3D11_BIND_DEPTH_STENCIL)&&
                (!connected->Get(t,0)||!connected->Get(t,1)))return Reject("connected_depth_unavailable");
        }
        afw_compact_shader::Bank bank(device.Get());afw_compact_raster::ScenePass pass;
        if(!pass.Prepare(bank,device.Get(),v.Get(),p.Get(),layout.Get(),elements,vs.original,ps.original,vs.cameras,ps.cameras,
            UINT(vu.bytes.size()),UINT(pu.bytes.size()),generation))return Reject("scene_prepare");
        const std::array required{vs.cameras[0].key,ps.cameras[0].key};
        if(!bank.BeginEpoch(generation,required))return Reject("bank_epoch");generation_=generation;
        if(measureVisibility&&!visibility_.Prepare(device.Get()))return Reject("visibility_query");
        const UINT drawCount=command.at("count"),drawStart=command.at("start");const INT drawBase=command.value("base",0);
        for(unsigned eye=0;eye<2;++eye){auto& map=maps_[eye];if(!map.Prepare(device.Get(),generation,list))return Reject("target_map");
            for(const auto& r:borrowed)if(!map.Contains(r.Get())&&!map.ReadOnly(r.Get()))return Reject("borrowed_input");
            for(const auto& [t,a]:allocations){
                if(connected&&(a.rule.native.BindFlags&D3D11_BIND_DEPTH_STENCIL))c->CopyResource(map.Texture(t),connected->Get(t,eye));
                else if(!Crop(c,t,map.Texture(t),eye))return Reject("input_seed");
            }
            before_[eye]=Scratch(device.Get(),map.Texture(outputs_[0].Get()));if(!before_[eye])return Reject("before_snapshot");
            c->CopyResource(before_[eye].Get(),map.Texture(outputs_[0].Get()));
            Ptr<ID3D11ShaderResourceView> rootView;if(FAILED(device->CreateShaderResourceView(map.Texture(root.Get()),nullptr,&rootView)))return Reject("root_view");
            if(!bank.BeginFrame(generation,eye,eye))return Reject("bank_frame");
            afw_compact_resources::BindingScope bindings;if(!bindings.Begin(c,map,generation,inputs,false))return Reject("bindings");
            const auto plan=pass.Begin(c,bank,{generation,eye,eye},rootView.Get(),{rules.width,rules.height},{rules.width,rules.height},vu,pu,
                {instances,command.at("firstInstance")},true);
            if(!plan.valid)return Reject("scene_begin");
            if(!ps.nativeStores[eye].empty()){
                if(!vs.nativeRasterCoordinates)return Reject("native_store_requires_native_vertex_coordinates");
                if(!NativeStore::Run(c,ownedDepth?ownedDepth->Get(eye):depth.Get(),ps.nativeStores[eye],eye,rules.width/2,rules.height,command,failure))return false;
                pass.End();bindings.End();if(!bank.EndFrame())return Reject("bank_end");
                continue;
            }
            RasterPhaseProbe phase;
            if(ps.probeRasterPhase&&!phase.Begin(c,rules.width/2,rules.height,(eye*(rules.width/2))&1u))return Reject("raster_phase_probe");
            NativeRasterScope coordinates;
            if(vs.nativeRasterCoordinates&&!coordinates.Begin(c,rules.width/2,rules.height,eye,ps.probeRasterPhase?eye:0))return Reject("native_raster_begin");
            if(measureVisibility)visibility_.Begin(c,eye);
            if(kind==2)c->DrawIndexedInstanced(drawCount,plan.compact.instances,drawStart,drawBase,plan.compact.firstInstance);
            else c->DrawInstanced(drawCount,plan.compact.instances,drawStart,plan.compact.firstInstance);
            if(measureVisibility)visibility_.End(c,eye);
            coordinates.End();phase.Commit();
            pass.End();bindings.End();if(!bank.EndFrame())return Reject("bank_end");
        }return true;
    }
    JSON Visibility(ID3D11DeviceContext* c){return visibility_.Read(c,outputs_.empty()?nullptr:maps_[0].Texture(outputs_[0].Get()));}
    JSON Compare(ID3D11DeviceContext* c){
        JSON results=JSON::array();Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(unsigned eye=0;eye<2;++eye){JSON images=JSON::array();
            for(size_t i=0;i<outputs_.size();++i){auto t=maps_[eye].Texture(outputs_[i].Get());auto native=Scratch(device.Get(),t);
                if(!native||!Crop(c,outputs_[i].Get(),native.Get(),eye))throw std::runtime_error("trial_comparison_crop");
                auto result=SceneComparison::Compare(c,native.Get(),t,i==0?before_[eye].Get():nullptr);
                result["sourceTarget"]=outputLabels_[i];
                images.push_back(std::move(result));
            }results.push_back({{"eye",eye},{"images",images}});
        }return results;
    }
};

class Trial {
    SelectedCubemap selectedCubemap_;
    bool selectedCubemapEnabled_=false,lastCommandReplaced_=false;
    bool replacementAccessAudit_=false,producerReadAudit_=false,pruneInactiveMaterialInputs_=false;
    Rules rules_;std::map<std::string,Program> programs_,comparisonPrograms_,nativePrograms_;
    bool alternateRealEyes_=false;
    unsigned initialRealEye_=0,previousRealEye_=2;
    uint32_t previousRealFrame_=0;
    PreviousEyeConstants previousEyeConstants_;
    bool finishedOutputCapture_=false;
    bool imageComparisons_=true;
    bool reuseScreenAtlases_=false;
    bool producerPrograms_=false,submissionSavedOnly_=false;
    bool reflectionCache_=false,gpuWorkReplay_=false;
    afw_compact_shader::ReflectionCache::Stats reflectionStart_;
    DWORD reflectionThread_=0;
    unsigned continuationLimit_=0;
    bool continuationFrame_=false,continuationStreamActive_=false;
    bool referenceControls_=true;
    std::filesystem::path finishedOutputDirectory_;
    std::vector<FinishedFrameOutput> finishedPending_;
    FinishedFrameCamera finishedCamera_;
    FinishedFrameWarp finishedWarp_;
    FinishedFrameGeometry playerGeometry_;
    FinishedFramePlayer finishedPlayer_;
    FinishedFrameUI finishedUI_;
    FinishedFramePair finishedPair_;
    bool publishFinishedPair_=false;
    bool finishAtUIReturn_=false,frameEnded_=false,submissionPairProbe_=false,submissionBoundaryReference_=false,submissionPairDisplay_=false;
    bool submissionHistoryRequired_=false,finishedSourceTransfer_=false,finishedWaterEvidence_=false,waterMotionEyeAlias_=false;
    bool finishedWaterRefractionEvidence_=false,producerStorage_=false;
    FinishedWaterEvidence waterEvidence_;
    FinishedPairHistory submissionHistory_;
    UINT control_=0;
    FinishedPairConsumer submissionConsumer_;
    FinishedBoundary finishedBoundary_;
    Ptr<ID3D11Texture2D> finishedNativeTarget_;
    bool retainPlayerGeometry_=false;
    uint64_t cameraEpoch_=1;
    std::chrono::steady_clock::time_point frameStarted_;
    double beginWallMs_=0,commandWallMs_=0,operationWallMs_=0;
    enum class CommandPhase:unsigned { Flush,Camera,Temporal,Classification,MaterialSync,Preparation,DepthSync,Selection,NativeOwners,Stream,NativeTail,Count };
    std::array<double,unsigned(CommandPhase::Count)> commandPhases_{};
    struct PhaseTimer {
        decltype(commandPhases_)* values;
        CommandPhase phase=CommandPhase::Flush;
        std::chrono::steady_clock::time_point start;
        explicit PhaseTimer(decltype(commandPhases_)* v):values(v){if(values)start=std::chrono::steady_clock::now();}
        void Next(CommandPhase p){if(values){const auto now=std::chrono::steady_clock::now();
            (*values)[unsigned(phase)]+=std::chrono::duration<double,std::milli>(now-start).count();start=now;}phase=p;}
        ~PhaseTimer(){if(values)(*values)[unsigned(phase)]+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();}
    };
    JSON CommandPhases()const{
        if(!reflectionCache_)return JSON::object();
        const char* names[]{"flush","camera","temporal","classification","materialSync","preparation","depthSync","selection","nativeOwners","stream","nativeTail"};
        JSON out;for(unsigned i=0;i<unsigned(CommandPhase::Count);++i)out[names[i]]=commandPhases_[i];return out;
    }
    JSON ReflectionReport()const{
        if(!reflectionCache_)return {{"enabled",false}};
        const auto s=afw_compact_shader::reflectionThread.cache.Report();
        const bool same=reflectionThread_==GetCurrentThreadId();
        return {{"enabled",true},{"sameThread",same},{"entries",s.entries},{"bytes",s.bytes},
            {"hits",s.hits},{"preparations",s.preparations},{"uncached",s.uncached},{"failures",s.failures},
            {"frameHits",same?s.hits-reflectionStart_.hits:0},
            {"framePreparations",same?s.preparations-reflectionStart_.preparations:0},
            {"performanceMeasured",false}};
    }
    struct WorkTimer {
        double& total;std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
        ~WorkTimer(){total+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();}
    };
    std::map<std::string,std::string> cases_;std::set<std::string> done_;
    std::map<std::string,unsigned> attempts_,strides_;
    std::vector<UINT> comparisonColors_;bool compareNativeDepth_=false;
    bool comparisonNativeDepth_=false;
    bool captureSceneVertices_=false;
    std::set<std::string> vertexCaptured_;
    std::filesystem::path vertexCaptureDirectory_;
    UINT64 minimumSamples_=0;
    unsigned comparisonPhase_=0;
    std::set<std::string> attemptedThisFrame_;
    std::map<std::string,unsigned> occurrence_,resumeOccurrence_;
    std::vector<afw_native_targets::Slot> slots_;
    std::unique_ptr<Draw> pending_,pendingConnected_;JSON label_;
    NativeCoordinateDepth nativeDepth_;bool nativeCoordinateDepth_=false,nativeDepthOnly_=false,connectedOwnedDepth_=false;
    NativeCoordinateMaterials nativeMaterials_;bool nativeCoordinateMaterials_=false,nativeMaterialOwnedDepthInputs_=false,nativeShadowMask_=false;
    NativeCoordinateMaterials nativeWaterMasks_;
    NativeCoordinateMaterials nativeUI_;
    NativeCoordinateMaterials nativeForward_;
    bool nativeForwardMaterials_=false,nativeForwardMatchedAudit_=false,nativeWaterMatchedAudit_=false,nativeWaterSampling_=false,nativeReflectionBatch_=false,nativeGaussianSampling_=false,nativeVolumetricSampling_=false,nativeHDRSampling_=false,nativeTerminalSampling_=false,nativeLightingAudit_=false;
    bool connectedUI_=false;
    Ptr<ID3D11Texture2D> uiSource_;
    UINT uiDraws_=0,uiReads_=0;
    unsigned waterMaskDelegated_=0;
    bool nativeScreenShadows_=false;NativeScreenShadows::Programs screenShadowPrograms_;
    bool nativeScreenShadowAudit_=false,nativeScreenShadowMaterialControl_=false;
    DepthStream depthStream_;bool connectedDepth_=false,connectedRasterPhase_=false;
    VolumetricHistory volumetricHistory_;bool connectedVolumetricHistory_=false;
    AlphaHistory alphaHistory_;bool connectedAlphaHistory_=false;
    ExposureHistory exposureHistory_;bool connectedExposureHistory_=false;
    WaterHistory waterHistory_;bool connectedWaterHistory_=false;
    ColorTrace colorTrace_;bool traceEnabled_=false,traceFrame_=false,traceFullResolution_=false;unsigned traceCommand_=0;
    std::vector<UINT> colorTargets_,traceTargets_;
    bool colorFrame_=false,colorCompared_=false;
    unsigned colorFrames_=0,colorFrameLimit_=1,colorPhase_=3;
    std::ofstream stream_,continuationStream_;uint32_t frame_=0,phase_=0;unsigned issued_=0,total_=0;
    uint64_t generation_=0,bytes_=0,frameBytes_=0,forwardAuditBytes_=0;bool requested_=false;
    // Per-draw samples retain their 8-GiB ceiling. Mandatory whole-frame
    // comparisons allow 3 GiB per selected frame (at least 6 GiB), including
    // previously omitted from this ledger. The opt-in forward export audit
    // has a separate 1-GiB-per-frame ledger (at least 2 GiB), so it cannot
    // displace required comparisons. A sequence never exceeds four frames.
    bool SpendFrameReadback(uint64_t needed){
        if(!imageComparisons_)return false;
        const uint64_t limit=3ull*(std::max)(2u,colorFrameLimit_)*1024*1024*1024;
        if(needed>limit-frameBytes_)return false;frameBytes_+=needed;return true;
    }
    bool SpendForwardReadback(uint64_t needed){
        if(!imageComparisons_)return false;
        const uint64_t limit=uint64_t((std::max)(2u,colorFrameLimit_))*1024*1024*1024;
        if(needed>limit-forwardAuditBytes_)return false;forwardAuditBytes_+=needed;return true;
    }
    std::map<std::string,unsigned> skipped_;
    bool nativeMaterialSoleWriter_=false,nativeMaterialResidualDepth_=false;
    bool nativeGeometryDepthOwner_=false;
    bool connectedShadowMask_=false;
    UINT shadowConsumerReads_=0,shadowProducerDraws_=0;
    unsigned geometryDepthDelegated_=0,materialDepthDelegated_=0;
    unsigned geometrySyncBypassed_=0;
    std::map<std::string,unsigned> geometryDepthPrograms_,materialDepthPrograms_;
    unsigned materialRouteDraws_=0,materialRouteDelegated_=0,materialRouteRetained_=0,materialRouteResidual_=0;
    std::map<std::string,unsigned> materialRoutePrograms_,materialResidualPrograms_;
    void SyncOwnedDepth(ID3D11DeviceContext* c){
        if(!connectedOwnedDepth_||!colorFrame_)return;
        afw_native_mirror::Guard guard;
        if(nativeDepth_.Failed()){depthStream_.RejectOwnedMainDepth();return;}
        if(nativeDepth_.Image(rules_.eyes.First())){
            if(nativeDepth_.SharedAtlas())depthStream_.ImportOwnedMainDepthAtlas(c,nativeDepth_.Source(),nativeDepth_.Image(rules_.eyes.First()),nativeDepth_.Revision());
            else depthStream_.ImportOwnedMainDepth(c,nativeDepth_.Source(),
                {nativeDepth_.Image(0),nativeDepth_.Image(1)},nativeDepth_.Revision());
        }
    }
    unsigned materialSnapshotRequests_=0,selectedFamilyDraws_=0;
    void FlushNativeMaterials(ID3D11DeviceContext* c,const NativeCoordinateMaterials::Access* access=nullptr,
        bool material=false,bool waterMask=false,bool ui=false,bool forward=false){
        if(!nativeCoordinateMaterials_||!colorFrame_)return;
        afw_native_mirror::Guard guard;
        if(!nativeMaterials_.Flush(c,depthStream_,access,material))depthStream_.RejectOwnedMainDepth();
        if(!nativeWaterMasks_.Flush(c,depthStream_,access,waterMask))depthStream_.RejectOwnedMainDepth();
        if(!nativeUI_.Flush(c,depthStream_,access,ui))throw std::runtime_error("trial_ui_flush");
        if(nativeForwardMaterials_&&!nativeForward_.Flush(c,depthStream_,access,forward,true))
            throw std::runtime_error("trial_forward_flush");
    }
    void SyncGeometryDepth(ID3D11DeviceContext* c){
        if(!nativeGeometryDepthOwner_||!colorFrame_)return;
        afw_native_mirror::Guard guard;
        if(nativeDepth_.Failed()||!nativeDepth_.Image(rules_.eyes.First())||
            !depthStream_.ImportGeometryDepth(c,nativeDepth_.Source(),
                {nativeDepth_.Image(0),nativeDepth_.Image(1)},nativeDepth_.Revision(),nativeDepth_.SharedAtlas()))
            throw std::runtime_error("trial_geometry_depth_import_failed");
    }
    void SyncShadowMask(ID3D11DeviceContext* c,const JSON& state){
        if(!connectedShadowMask_||!colorFrame_||
           !DepthStream::ReadsResource(c,state,nativeDepth_.ShadowSource()))return;
        afw_native_mirror::Guard guard;
        if(nativeDepth_.Failed()||!depthStream_.ImportOwnedShadowMask(c,nativeDepth_.ShadowSource(),
                {nativeDepth_.ShadowImage(0),nativeDepth_.ShadowImage(1)},nativeDepth_.ShadowRevision(),nativeDepth_.SharedShadowAtlas()))
            throw std::runtime_error("trial_owned_shadow_mask_import");
        ++shadowConsumerReads_;
    }
    bool MainDepthBound(ID3D11DeviceContext* c)const{
        Ptr<ID3D11DepthStencilView> view;c->OMGetRenderTargets(0,nullptr,&view);
        return view&&Texture(view.Get()).Get()==nativeDepth_.Source();
    }
    bool DepthOnlyGeometry(ID3D11DeviceContext* c,const JSON& state)const{
        if(state.value("kind","")!="raster"||!MainDepthBound(c))return false;
        std::array<ID3D11RenderTargetView*,8> rt{};c->OMGetRenderTargets(8,rt.data(),nullptr);
        bool empty=true;for(auto view:rt)if(view){empty=false;view->Release();}
        const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
        return empty&&(effects.depth||effects.stencil);
    }
public:
    bool Requested()const{return requested_;}
    bool LastCommandReplaced()const{return lastCommandReplaced_;}
    bool ReplacementAccessAudit()const{return replacementAccessAudit_&&colorFrame_&&!finishedBoundary_.Finished();}
    bool ReplacementAccessAuditRequested()const{return replacementAccessAudit_;}
    bool ProducerReadAuditRequested()const{return producerReadAudit_;}
    uint64_t TransferRevision(ID3D11Resource* r)const{return r&&depthStream_.Ready(r)?depthStream_.ContentRevision(r):0;}
    using WriteStamp=std::array<uint64_t,8>;
    WriteStamp CommandWriteStamp(ID3D11Resource* r)const{return {nativeMaterials_.WriteSerial(r),nativeWaterMasks_.WriteSerial(r),
        nativeUI_.WriteSerial(r),nativeForward_.WriteSerial(r),depthStream_.WriteSerial(r),
        !nativeDepth_.Failed()&&r==nativeDepth_.Source()?nativeDepth_.Revision():0,
        r==nativeDepth_.ShadowSource()?nativeDepth_.ShadowRevision():0,nativeDepth_.ScreenWriteSerial(r)};}
    unsigned ColorFrameLimit()const{return requested_?colorFrameLimit_:0;}
    unsigned ColorPhase()const{return requested_?colorPhase_:3;}
    unsigned ContinuationFrames()const{return requested_?continuationLimit_:0;}
    bool GPUWorkReplay()const{return gpuWorkReplay_;}
    std::vector<ID3D11Texture2D*> GPUReplayOutputs(ID3D11DeviceContext* c)const{return {finishedPair_.View(c,0),finishedPair_.View(c,1)};}
    void Initialize(const std::filesystem::path& marker,const std::filesystem::path& report){
        if(!std::filesystem::is_regular_file(marker))return;
        finishedWarp_=FinishedFrameWarp{};
        playerGeometry_.Cancel();
        waterEvidence_.Cancel();
        finishedPlayer_=FinishedFramePlayer{};
        finishedUI_=FinishedFrameUI{};
        finishedPair_.Cancel();
        submissionConsumer_.Reset();
        finishedBoundary_.Reset();finishedNativeTarget_.Reset();frameEnded_=false;submissionHistory_.Reset();
        std::ifstream request(marker);JSON job;request>>job;
        if(job.at("schema")!=1)throw std::runtime_error("trial_manifest");
        replacementAccessAudit_=job.value("replacementAccessAudit",false);
        producerReadAudit_=job.value("producerReadAudit",false);
        pruneInactiveMaterialInputs_=job.value("pruneInactiveMaterialInputs",false);
        if(producerReadAudit_&&(!replacementAccessAudit_||job.value("gpuWorkReplay",false)))throw std::runtime_error("trial_producer_read_audit_policy");
        selectedCubemapEnabled_=job.contains("selectedCubemapPrograms");
        if(selectedCubemapEnabled_){
            const auto& cube=job.at("selectedCubemapPrograms");
            if(cube.at("nativeSHA256")!="9c68dcf864675b3e806504dcd324d9c727720e1bd06e01395581fb7d90f76712"||
               !cube.at("programs").is_array()||cube.at("programs").size()!=2)
                throw std::runtime_error("trial_selected_cube_identity");
            selectedCubemap_.Configure(cube.at("nativeSHA256"),{Binary(cube.at("programs")[0]),Binary(cube.at("programs")[1])});
            if(cube.contains("variants"))for(const auto& variant:cube.at("variants")){
                if(variant.at("nativeSHA256")!="1fd22f88129db96fa9eff56ac8ce776d7b1e1af5833dc461854a3021a77ca564"||
                   !variant.at("programs").is_array()||variant.at("programs").size()!=2)throw std::runtime_error("trial_selected_cube_variant_identity");
                selectedCubemap_.Add(variant.at("nativeSHA256"),{Binary(variant.at("programs")[0]),Binary(variant.at("programs")[1])});
            }
        }
        finishedOutputCapture_=job.value("finishedOutputCapture",false);
        imageComparisons_=job.value("captureImageComparisons",true);
        reuseScreenAtlases_=job.value("reuseScreenAtlases",false);
        referenceControls_=job.value("captureReferenceControls",true);
        finishedOutputDirectory_=report.parent_path()/"finished-frames";
        connectedDepth_=job.value("connectedDepth",false);minimumSamples_=job.value("minimumRasterSamples",0ull);
        traceEnabled_=job.value("traceColorDraws",false);
        traceFullResolution_=job.value("traceColorFullResolution",false);
        if(traceFullResolution_&&!traceEnabled_)throw std::runtime_error("trial_color_trace_disabled");
        if(traceEnabled_&&!connectedDepth_)throw std::runtime_error("trial_color_trace_depth");
        colorTargets_=job.value("connectedColorTargets",std::vector<UINT>{});
        comparisonColors_=job.value("comparisonColorTargets",std::vector<UINT>{});
        compareNativeDepth_=job.value("compareNativeDepth",false);
        captureSceneVertices_=job.value("captureSceneVertices",false);
        if(captureSceneVertices_&&!connectedDepth_)throw std::runtime_error("trial_vertex_capture_depth_required");
        vertexCaptureDirectory_=report.parent_path()/"scene-vertices";
        if(comparisonColors_.size()>8||std::set<UINT>(comparisonColors_.begin(),comparisonColors_.end()).size()!=comparisonColors_.size())
            throw std::runtime_error("trial_comparison_color_targets");
        if(compareNativeDepth_&&!connectedDepth_)throw std::runtime_error("trial_comparison_depth_required");
        colorFrameLimit_=job.value("connectedColorFrameLimit",1u);
        if(colorFrameLimit_!=1&&colorFrameLimit_!=2&&colorFrameLimit_!=4)throw std::runtime_error("trial_color_frame_limit");
        if(job.contains("connectedColorPhase")&&!job["connectedColorPhase"].is_number_integer())
            throw std::runtime_error("trial_color_phase");
        colorPhase_=job.value("connectedColorPhase",3u);
        if(colorPhase_!=3&&colorPhase_!=4)throw std::runtime_error("trial_color_phase");
        if(colorTargets_.size()>MaxRetainedColorTargets||(!colorTargets_.empty()&&!connectedDepth_)||
            std::set<UINT>(colorTargets_.begin(),colorTargets_.end()).size()!=colorTargets_.size())throw std::runtime_error("trial_color_targets");
        traceTargets_=job.value("traceColorTargets",std::vector<UINT>{});
        if(!traceTargets_.empty()&&(!traceEnabled_||traceTargets_.size()>MaxRetainedColorTargets||
            std::set<UINT>(traceTargets_.begin(),traceTargets_.end()).size()!=traceTargets_.size()))
            throw std::runtime_error("trial_color_trace_targets");
        for(auto target:traceTargets_)if(std::find(colorTargets_.begin(),colorTargets_.end(),target)==colorTargets_.end())
            throw std::runtime_error("trial_color_trace_unretained");
        connectedVolumetricHistory_=job.value("connectedVolumetricHistory",false);
        if(connectedVolumetricHistory_&&(!connectedDepth_||colorFrameLimit_<2||
            std::find(colorTargets_.begin(),colorTargets_.end(),7)==colorTargets_.end()))throw std::runtime_error("trial_volumetric_history_policy");
        connectedAlphaHistory_=job.value("connectedAlphaHistory",false);
        if(connectedAlphaHistory_&&(!connectedDepth_||colorFrameLimit_<2||!job.value("connectedReflections",false)||
            std::find(colorTargets_.begin(),colorTargets_.end(),3)==colorTargets_.end()))throw std::runtime_error("trial_alpha_history_policy");
        connectedExposureHistory_=job.value("connectedExposureHistory",false);
        if(connectedExposureHistory_&&(!connectedDepth_||colorFrameLimit_<2||!job.value("connectedHDRReduction",false)))
            throw std::runtime_error("trial_exposure_history_policy");
        comparisonPhase_=job.value("comparisonPhase",0u);
        if(comparisonPhase_!=0&&comparisonPhase_!=3&&comparisonPhase_!=4)throw std::runtime_error("trial_comparison_phase");
        if(minimumSamples_>1000000)throw std::runtime_error("trial_sample_threshold");
        rules_.width=job.at("width");rules_.height=job.at("height");
        if(job.contains("executionEyeMask")&&!job["executionEyeMask"].is_number_unsigned())throw std::runtime_error("trial_eye_mask");
        rules_.eyes=afw_compact_work::Eyes(job.value("executionEyeMask",3u));
        if(!rules_.eyes.Valid())throw std::runtime_error("trial_eye_mask");
        alternateRealEyes_=job.value("alternateRealEyes",false);initialRealEye_=rules_.eyes.First();
        rules_.followRealEyeHistory=alternateRealEyes_;
        connectedRasterPhase_=job.value("connectedRasterPhase",false);
        comparisonNativeDepth_=job.value("comparisonNativeDepth",false);
        nativeCoordinateDepth_=job.value("nativeCoordinateDepth",false);
        nativeDepthOnly_=job.value("nativeDepthOnly",false);
        connectedOwnedDepth_=job.value("connectedOwnedDepth",false);

        nativeCoordinateMaterials_=job.value("nativeCoordinateMaterials",false);
        nativeMaterialOwnedDepthInputs_=job.value("nativeMaterialOwnedDepthInputs",false);
        nativeShadowMask_=job.value("nativeShadowMask",false);
        nativeScreenShadows_=job.value("nativeScreenShadows",false);
        nativeScreenShadowAudit_=job.value("nativeScreenShadowAudit",false);
        nativeScreenShadowMaterialControl_=job.value("nativeScreenShadowMaterialControl",false);
        nativeMaterialSoleWriter_=job.value("nativeMaterialSoleWriter",false);
        if(nativeMaterialSoleWriter_&&!nativeCoordinateMaterials_)
            throw std::runtime_error("trial_native_material_sole_writer_policy");
        nativeMaterialResidualDepth_=job.value("nativeMaterialResidualDepth",false);
        if(nativeMaterialResidualDepth_&&!nativeMaterialSoleWriter_)
            throw std::runtime_error("trial_material_residual_depth_policy");
        nativeGeometryDepthOwner_=job.value("nativeGeometryDepthOwner",false);
        if(nativeGeometryDepthOwner_&&(!nativeMaterialSoleWriter_||!connectedOwnedDepth_||!nativeDepthOnly_))
            throw std::runtime_error("trial_geometry_depth_owner_policy");
        nativeForwardMaterials_=job.value("nativeForwardMaterials",false);
        connectedShadowMask_=job.value("connectedShadowMask",false);
        if(connectedShadowMask_&&(!nativeGeometryDepthOwner_||!nativeShadowMask_))
            throw std::runtime_error("trial_connected_shadow_mask_policy");
        connectedUI_=job.value("connectedUI",false);
        if(connectedUI_&&(!nativeGeometryDepthOwner_||!nativeCoordinateMaterials_||!connectedShadowMask_))
            throw std::runtime_error("trial_connected_ui_policy");
        if(nativeForwardMaterials_&&(!nativeGeometryDepthOwner_||!nativeMaterialSoleWriter_||!nativeMaterialOwnedDepthInputs_))
            throw std::runtime_error("trial_forward_material_policy");
        nativeForwardMatchedAudit_=job.value("nativeForwardMatchedAudit",false);
        if(nativeForwardMatchedAudit_&&!nativeForwardMaterials_)throw std::runtime_error("trial_forward_audit_policy");
        if((nativeScreenShadowAudit_&&!nativeScreenShadows_)||
           (nativeScreenShadowMaterialControl_&&(!nativeScreenShadowAudit_||colorFrameLimit_!=2)))
            throw std::runtime_error("trial_screen_shadow_audit_policy");
        if(nativeScreenShadows_&&!nativeShadowMask_)throw std::runtime_error("trial_screen_shadow_policy");
        if(nativeScreenShadows_){
            std::set<UINT> eyes;
            for(const auto& r:job.at("nativeScreenShadowPrograms")){
                NativeScreenShadows::Program p;p.eye=r.at("eye");p.code=Binary(r.at("original"));
                if(p.eye>1||!eyes.insert(p.eye).second||!screenShadowPrograms_.emplace(r.at("original").at("sha256"),std::move(p)).second)
                    throw std::runtime_error("trial_screen_shadow_bank");
            }if(eyes.size()!=2)throw std::runtime_error("trial_screen_shadow_eyes");
        }
        if(nativeShadowMask_&&!nativeMaterialOwnedDepthInputs_)throw std::runtime_error("trial_shadow_mask_policy");
        if(nativeMaterialOwnedDepthInputs_&&!nativeCoordinateMaterials_)throw std::runtime_error("trial_material_depth_input_policy");
        if(nativeCoordinateMaterials_&&(!connectedOwnedDepth_||traceEnabled_))throw std::runtime_error("trial_native_material_policy");
        if(connectedOwnedDepth_&&(!nativeDepthOnly_||!nativeCoordinateDepth_||!connectedDepth_||colorTargets_.empty()))
            throw std::runtime_error("trial_owned_depth_consumers_policy");
        if(nativeDepthOnly_&&!nativeCoordinateDepth_)throw std::runtime_error("trial_depth_slice_policy");
        if(nativeCoordinateDepth_&&(!comparisonNativeDepth_||!connectedDepth_))throw std::runtime_error("trial_owned_depth_policy");
        rules_.hdrReduction=job.value("connectedHDRReduction",false);
        rules_.bloomFilters=job.value("connectedBloomFilters",false);
        rules_.reflections=job.value("connectedReflections",false);
        rules_.waterInputs=job.value("probeWaterInputs",false);
        rules_.waterMaterials=job.value("probeWaterMaterials",false);
        connectedWaterHistory_=job.value("connectedWaterHistory",false);
        nativeWaterMatchedAudit_=job.value("nativeWaterMatchedAudit",false);
        nativeWaterSampling_=job.value("nativeWaterSampling",false);
        nativeReflectionBatch_=job.value("nativeReflectionBatch",false);
        nativeGaussianSampling_=job.value("nativeGaussianSampling",false);
        nativeTerminalSampling_=job.value("nativeTerminalSampling",false);
        nativeHDRSampling_=job.value("nativeHDRSampling",false);
        nativeLightingAudit_=job.value("nativeLightingAudit",false);
        if(nativeLightingAudit_&&(!connectedOwnedDepth_||std::find(colorTargets_.begin(),colorTargets_.end(),1)==colorTargets_.end()))
            throw std::runtime_error("trial_native_lighting_audit_policy");

        nativeVolumetricSampling_=job.value("nativeVolumetricSampling",false);
        if(nativeTerminalSampling_&&(!nativeHDRSampling_||!connectedUI_||!connectedOwnedDepth_))throw std::runtime_error("trial_native_terminal_policy");
        if(nativeHDRSampling_&&(!nativeVolumetricSampling_||!rules_.hdrReduction||!rules_.bloomFilters||!connectedExposureHistory_))throw std::runtime_error("trial_native_hdr_policy");
        if(nativeVolumetricSampling_&&(!nativeGaussianSampling_||!connectedVolumetricHistory_))throw std::runtime_error("trial_native_volumetric_policy");
        if(nativeGaussianSampling_&&!nativeReflectionBatch_)throw std::runtime_error("trial_native_gaussian_policy");
        if(nativeReflectionBatch_&&(!rules_.reflections||!nativeWaterSampling_))throw std::runtime_error("trial_native_reflection_policy");
        if(nativeWaterSampling_&&!nativeWaterMatchedAudit_)throw std::runtime_error("trial_native_water_sampling_policy");
        if(nativeWaterMatchedAudit_&&(!connectedWaterHistory_||!nativeGeometryDepthOwner_||!nativeMaterialSoleWriter_||colorFrameLimit_<2))
            throw std::runtime_error("trial_water_audit_policy");
        if(connectedWaterHistory_&&(!rules_.waterMaterials||!connectedDepth_||colorFrameLimit_<2))
            throw std::runtime_error("trial_water_history_policy");
        if(rules_.waterMaterials&&!rules_.waterInputs)throw std::runtime_error("trial_water_material_requirements");
        if(rules_.waterInputs&&(!connectedDepth_||!rules_.reflections||colorFrameLimit_<2))throw std::runtime_error("trial_water_input_requirements");
        // This bank specializes right-eye origin=1. Even widths need a
        // different specialization, never silently use these shaders there.
        if(connectedRasterPhase_&&(!connectedDepth_||rules_.width%2||!(rules_.width/2&1u)))throw std::runtime_error("trial_connected_phase_extent");
        for(const auto& r:job.at("rules"))rules_.keys[{r.at("kind"),r.at("target")}]=DXGI_FORMAT(r.at("format").get<UINT>());
        for(auto id:comparisonColors_)if(!rules_.keys.contains({0,id}))throw std::runtime_error("trial_comparison_color_target_unknown");
        auto loadPrograms=[&](const JSON& records,std::map<std::string,Program>& out,const std::string& tree){
        for(const auto& r:records){Program p;p.original=Binary(r.at("original"));afw_compact_shader::Key key;
            key.nativeCode=Parse(r.at("original").at("sha256"));key.stage=afw_compact_shader::Stage(r.at("stage").get<UINT>());
            key.sourceTree=Parse(tree);key.compiler=Parse(job.at("compiler"));key.recipe=Parse(r.at("recipe"));
            p.probeRasterPhase=r.value("probeRasterPhase",false);
            if(r.contains("nativeStores")){
                if(key.stage!=afw_compact_shader::Stage::Pixel||r.at("nativeStores").size()!=2||!comparisonNativeDepth_)
                    throw std::runtime_error("trial_native_store_contract");
                for(unsigned e=0;e<2;++e){
                    p.nativeStores[e]=Binary(r.at("nativeStores").at(e));
                    const auto reference=Binary(r.at("cameras").at(e));
                    if(!NativeStore::Qualified(reference,p.nativeStores[e]))throw std::runtime_error("trial_native_store_abi");
                }
            }
            if(r.contains("nativeRasterPixels")){
                if(key.stage!=afw_compact_shader::Stage::Pixel||r.at("nativeRasterPixels").size()!=2||
                    !nativeGeometryDepthOwner_||!rules_.waterMaterials||!p.probeRasterPhase||
                    (r.at("original").at("sha256")!="040d2824e9509026f0b897614ebdb39da8d4aa32886409c619da7a24c9a54681"&&
                     r.at("original").at("sha256")!="c742f2f303a5cf8aa7c5a1f56dd565958a1d5533018f5165b5e51dd4083a4d73"))
                    throw std::runtime_error("trial_native_water_contract");
                for(UINT eye=0;eye<2;++eye){
                    p.nativeRasterPixels[eye]=Binary(r.at("nativeRasterPixels").at(eye));
                    const auto reference=Binary(r.at("cameras").at(eye));
                    Ptr<ID3D11ShaderReflection> a,b;
                    if(!afw_compact_shader::Reflection(reference,key.stage,a)||
                        !afw_compact_shader::Reflection(p.nativeRasterPixels[eye],key.stage,b)||
                        !afw_compact_shader::Compatible(a.Get(),b.Get()))throw std::runtime_error("trial_native_water_abi");
                }
            }
            p.nativeRasterCoordinates=r.value("nativeRasterCoordinates",false);
            if(r.contains("depthOnly")){
                p.depthOnly=Binary(r.at("depthOnly"));
                if(key.stage!=afw_compact_shader::Stage::Pixel||!afw_compact_shader::DepthOnlyCompatible(p.original,p.depthOnly))
                    throw std::runtime_error("trial_depth_slice_abi");
            }
            if(r.contains("residualDepthCameras")){
                if(key.stage!=afw_compact_shader::Stage::Pixel||p.depthOnly.empty()||r.at("residualDepthCameras").size()!=2)
                    throw std::runtime_error("trial_material_residual_depth_abi");
                for(UINT eye=0;eye<2;++eye){p.residualDepthCameras[eye]=Binary(r.at("residualDepthCameras").at(eye));
                    if(!afw_compact_shader::DepthOnlyCompatible(p.depthOnly,p.residualDepthCameras[eye]))
                        throw std::runtime_error("trial_material_residual_depth_abi");
                }
            }
            if(p.nativeRasterCoordinates&&key.stage!=afw_compact_shader::Stage::Vertex)throw std::runtime_error("trial_native_raster_stage");
            p.connectedCompute=r.value("connectedCompute",std::string());
            if(!p.connectedCompute.empty()&&(key.stage!=afw_compact_shader::Stage::Compute||
                (p.connectedCompute!="burley_sss"&&p.connectedCompute!="deferred_composite"&&p.connectedCompute!="copy_region"&&
                 p.connectedCompute!="volumetric_blur_h"&&p.connectedCompute!="volumetric_blur_v"&&
                 p.connectedCompute!="ssr_blur_h"&&p.connectedCompute!="ssr_blur_v")))throw std::runtime_error("trial_compute_contract");
            p.connectedRaster=r.value("connectedRaster",std::string());
            if(!p.connectedRaster.empty()&&(key.stage!=afw_compact_shader::Stage::Pixel||
                !FindPostContract(p.connectedRaster)))throw std::runtime_error("trial_raster_contract");
            if(p.probeRasterPhase&&key.stage!=afw_compact_shader::Stage::Pixel)throw std::runtime_error("trial_raster_phase_stage");
            for(unsigned eye=0;eye<2;++eye)p.cameras[eye]={key,eye,Binary(r.at("cameras").at(eye))};out.emplace(afw_compact_shader::Hex(key.nativeCode),std::move(p));}};
        loadPrograms(job.at("programs"),programs_,job.at("sourceTree"));
        // An explicitly opted-in deferred replacement leaves the established
        // bank and its provenance intact in the manifest. Only the reviewed
        // compute cameras may differ; its source, ABI and original identity
        // are independently checked before entering the execution bank.
        if(job.contains("deferredCoordinateProgram")){
            if(!nativeLightingAudit_)throw std::runtime_error("trial_deferred_coordinate_policy");
            const auto& record=job.at("deferredCoordinateProgram");
            constexpr auto hash="d7653261e18ac7163c17fae0f4d9e0b2ea3fe252d19ab9e4756ce945a5c8fb26";
            auto baseline=std::find_if(job.at("programs").begin(),job.at("programs").end(),[&](const auto& p){return p.at("original").at("sha256")==hash;});
            if(baseline==job.at("programs").end()||record.at("original").at("sha256")!=hash||
                !record.at("cameras").is_array()||record.at("cameras").size()!=2)
                throw std::runtime_error("trial_deferred_coordinate_identity");
            auto metadata=record;metadata["cameras"]=baseline->at("cameras");
            if(metadata!=*baseline)throw std::runtime_error("trial_deferred_coordinate_metadata");
            std::map<std::string,Program> replacement;
            loadPrograms(JSON::array({record}),replacement,job.at("deferredCoordinateSourceTree"));
            auto& p=replacement.at(hash);Ptr<ID3D11ShaderReflection> native;
            if(p.connectedCompute!="deferred_composite"||!afw_compact_shader::Reflection(p.original,afw_compact_shader::Stage::Compute,native))
                throw std::runtime_error("trial_deferred_coordinate_shader");
            for(const auto& camera:p.cameras){Ptr<ID3D11ShaderReflection> candidate;
                if(!afw_compact_shader::Reflection(camera.bytes,afw_compact_shader::Stage::Compute,candidate)||
                    !afw_compact_shader::Compatible(native.Get(),candidate.Get()))
                    throw std::runtime_error("trial_deferred_coordinate_abi");}
            programs_.at(hash).cameras=std::move(p.cameras);
        }
        // This reviewed Burley variant uses native numeric dimensions but
        // single-eye storage and dispatch. Keep the exception tied to the
        // exact original program, compatible cameras, and independent audit.
        if(job.contains("burleyCoordinateProgram")){
            if(!nativeLightingAudit_)throw std::runtime_error("trial_burley_coordinate_policy");
            const auto& record=job.at("burleyCoordinateProgram");
            constexpr auto hash="e2b60e58b8b88ee4a0e4659fc8d4769b771e23f318da305972805a04812261d5";
            auto baseline=std::find_if(job.at("programs").begin(),job.at("programs").end(),[&](const auto& p){return p.at("original").at("sha256")==hash;});
            if(baseline==job.at("programs").end()||record.at("original").at("sha256")!=hash||
                !record.at("cameras").is_array()||record.at("cameras").size()!=2)
                throw std::runtime_error("trial_burley_coordinate_identity");
            auto metadata=record;metadata["cameras"]=baseline->at("cameras");
            if(metadata!=*baseline)throw std::runtime_error("trial_burley_coordinate_metadata");
            std::map<std::string,Program> replacement;
            loadPrograms(JSON::array({record}),replacement,job.at("burleyCoordinateSourceTree"));
            auto& p=replacement.at(hash);Ptr<ID3D11ShaderReflection> native;
            if(p.connectedCompute!="burley_sss"||!afw_compact_shader::Reflection(p.original,afw_compact_shader::Stage::Compute,native))
                throw std::runtime_error("trial_burley_coordinate_shader");
            for(const auto& camera:p.cameras){Ptr<ID3D11ShaderReflection> candidate;
                if(!afw_compact_shader::Reflection(camera.bytes,afw_compact_shader::Stage::Compute,candidate)||
                    !afw_compact_shader::Compatible(native.Get(),candidate.Get()))
                    throw std::runtime_error("trial_burley_coordinate_abi");}
            programs_.at(hash).cameras=std::move(p.cameras);
            programs_.at(hash).nativeBurleyCoordinates=true;
        }
        for(const auto& [hash,program]:programs_){
            const bool pixel=program.cameras[0].key.stage==afw_compact_shader::Stage::Pixel;
            if(program.probeRasterPhase!=(pixel&&connectedRasterPhase_))throw std::runtime_error("trial_raster_phase_bank");
        }
        nativePrograms_=programs_;
        // Native-coordinate material draws preserve the original pixel shader.
        // Keep their identity-only library separate from compact camera programs.
        if(job.contains("nativeMaterialPrograms")){
            if(!nativeGeometryDepthOwner_||!nativeMaterialSoleWriter_)
                throw std::runtime_error("trial_native_material_bank_policy");
            const auto& records=job.at("nativeMaterialPrograms");
            if(!records.is_array()||records.empty()||records.size()>256)
                throw std::runtime_error("trial_native_material_bank_size");
            std::map<std::string,Program> extra;
            loadPrograms(records,extra,job.at("nativeMaterialSourceTree"));
            if(extra.size()!=records.size())throw std::runtime_error("trial_native_material_bank_duplicate");
            for(auto& [hash,p]:extra){
                if(nativePrograms_.contains(hash)||p.cameras[0].key.stage!=afw_compact_shader::Stage::Pixel||
                    p.probeRasterPhase||!p.connectedCompute.empty()||!p.connectedRaster.empty()||p.depthOnly.empty()||
                    p.cameras[0].bytes!=p.original||p.cameras[1].bytes!=p.original)
                    throw std::runtime_error("trial_native_material_bank_contract");
                nativePrograms_.emplace(hash,std::move(p));
            }
        }
        if(nativeShadowMask_){
            std::map<std::string,Program> extra;
            loadPrograms(job.at("nativeShadowPrograms"),extra,job.at("nativeShadowSourceTree"));
            if(extra.empty()||extra.size()>8)throw std::runtime_error("trial_shadow_bank_size");
            for(auto& [hash,p]:extra){
                const auto stage=p.cameras[0].key.stage;
                if(nativePrograms_.contains(hash)||p.probeRasterPhase||!p.connectedCompute.empty()||!p.connectedRaster.empty()||
                    (stage==afw_compact_shader::Stage::Vertex&&!p.nativeRasterCoordinates)||
                    (stage==afw_compact_shader::Stage::Pixel&&(p.cameras[0].bytes!=p.original||p.cameras[1].bytes!=p.original))||
                    (stage!=afw_compact_shader::Stage::Vertex&&stage!=afw_compact_shader::Stage::Pixel))
                    throw std::runtime_error("trial_shadow_bank_contract");
                nativePrograms_.emplace(hash,std::move(p));
            }
        }
        if(job.contains("comparisonPrograms")){
            if(!connectedDepth_)throw std::runtime_error("trial_variant_depth_required");
            loadPrograms(job.at("comparisonPrograms"),comparisonPrograms_,job.at("comparisonSourceTree"));
            for(const auto& [hash,program]:comparisonPrograms_)
                if(!programs_.contains(hash)||program.original!=programs_.at(hash).original)
                    throw std::runtime_error("trial_variant_native_identity");
        }
        if(rules_.eyes.Size()!=2&&(!nativeGeometryDepthOwner_||!nativeMaterialSoleWriter_||
            nativeScreenShadowMaterialControl_||captureSceneVertices_||minimumSamples_!=1000000))
            throw std::runtime_error("trial_selected_eye_policy");
        if(alternateRealEyes_&&(rules_.eyes.Size()!=1||colorFrameLimit_!=4||!connectedVolumetricHistory_||
            !connectedAlphaHistory_||!connectedExposureHistory_||!connectedWaterHistory_))
            throw std::runtime_error("trial_alternating_history_policy");
        if(finishedOutputCapture_&&(rules_.eyes.Size()!=1||!nativeTerminalSampling_||!connectedOwnedDepth_||!connectedUI_))
            throw std::runtime_error("trial_finished_output_policy");
        if(!imageComparisons_&&(!finishedOutputCapture_||!alternateRealEyes_||colorFrameLimit_!=4||traceEnabled_))
            throw std::runtime_error("trial_reduced_capture_policy");
        if(!referenceControls_&&(imageComparisons_||!finishedOutputCapture_||nativeScreenShadowAudit_||nativeForwardMatchedAudit_))
            throw std::runtime_error("trial_reference_capture_policy");
        if(job.value("finishedWorldWarp",false)){
            if(!finishedOutputCapture_||imageComparisons_||!alternateRealEyes_)throw std::runtime_error("trial_finished_warp_policy");
            const auto list=job.value("finishedWarpPrograms",JSON::array());const char* entries[]{"ScatterSeeds","GatherSeeds","Resolve","BuildSourceCameraMotion"};
            if(!list.is_array()||list.size()!=4)throw std::runtime_error("trial_finished_warp_programs");
            std::array<Bytes,4> codes;
            for(unsigned i=0;i<4;++i){
                if(list[i].value("entry",std::string())!=entries[i])throw std::runtime_error("trial_finished_warp_entry");
                codes[i]=Binary(list[i]);Ptr<ID3D11ShaderReflection> reflection;
                if(!afw_compact_shader::Reflection(codes[i],afw_compact_shader::Stage::Compute,reflection))throw std::runtime_error("trial_finished_warp_shader");
            }finishedWarp_.Enable(std::move(codes));
        }
        retainPlayerGeometry_=job.value("finishedPlayerGeometry",false);
        if(retainPlayerGeometry_&&!finishedWarp_.Enabled())throw std::runtime_error("trial_finished_player_policy");
        if(job.value("finishedPlayerReconstruction",false)){
            if(!retainPlayerGeometry_)throw std::runtime_error("trial_finished_player_reconstruction_policy");
            const auto list=job.value("finishedPlayerPrograms",JSON::array());const char* entries[]{"vertex","mask","color","compose"};
            const afw_compact_shader::Stage stages[]{afw_compact_shader::Stage::Vertex,afw_compact_shader::Stage::Pixel,afw_compact_shader::Stage::Pixel,afw_compact_shader::Stage::Compute};
            if(!list.is_array()||list.size()!=4)throw std::runtime_error("trial_finished_player_programs");
            std::array<Bytes,4> codes;
            for(unsigned i=0;i<4;++i){
                if(list[i].value("entry",std::string())!=entries[i])throw std::runtime_error("trial_finished_player_entry");
                codes[i]=Binary(list[i]);Ptr<ID3D11ShaderReflection> reflection;
                if(!afw_compact_shader::Reflection(codes[i],stages[i],reflection))throw std::runtime_error("trial_finished_player_shader");
            }finishedPlayer_.Enable(std::move(codes));
        }
        if(job.contains("finishedBackgroundProgram")){
            if(!finishedPlayer_.Enabled())throw std::runtime_error("trial_background_policy");
            const auto& program=job.at("finishedBackgroundProgram");
            if(program.value("entry",std::string())!="background")throw std::runtime_error("trial_background_entry");
            auto code=Binary(program);Ptr<ID3D11ShaderReflection> reflection;
            if(!afw_compact_shader::Reflection(code,afw_compact_shader::Stage::Compute,reflection))throw std::runtime_error("trial_background_shader");
            finishedPlayer_.EnableBackground(std::move(code));
        }
        if(job.value("finishedTargetUI",false)){
            if(!finishedPlayer_.Enabled())throw std::runtime_error("trial_finished_ui_policy");
            const auto list=job.value("finishedUIPrograms",JSON::array());const char* entries[]{"Vertex","Pixel","Main"};
            const afw_compact_shader::Stage stages[]{afw_compact_shader::Stage::Vertex,afw_compact_shader::Stage::Pixel,afw_compact_shader::Stage::Compute};
            if(!list.is_array()||list.size()!=3)throw std::runtime_error("trial_finished_ui_programs");
            std::array<Bytes,3> codes;
            for(unsigned i=0;i<3;++i){
                if(list[i].value("entry",std::string())!=entries[i])throw std::runtime_error("trial_finished_ui_entry");
                codes[i]=Binary(list[i]);Ptr<ID3D11ShaderReflection> reflection;
                if(!afw_compact_shader::Reflection(codes[i],stages[i],reflection))throw std::runtime_error("trial_finished_ui_shader");
            }finishedUI_.Enable(std::move(codes));
        }
        publishFinishedPair_=job.value("finishedPairPublication",false);
        if(publishFinishedPair_&&!finishedUI_.Enabled())throw std::runtime_error("trial_finished_pair_policy");
        finishAtUIReturn_=job.value("finishAtUIReturn",false);
        if(finishAtUIReturn_&&!publishFinishedPair_)throw std::runtime_error("trial_finished_boundary_policy");
        submissionPairProbe_=job.value("submissionPairProbe",false);
        if(submissionPairProbe_&&!finishAtUIReturn_)throw std::runtime_error("trial_submission_pair_policy");
        submissionBoundaryReference_=job.value("submissionBoundaryReference",false);
        if(submissionBoundaryReference_&&!submissionPairProbe_)throw std::runtime_error("trial_submission_reference_policy");
        submissionPairDisplay_=job.value("submissionPairDisplay",false);
        if(submissionPairDisplay_&&(!submissionBoundaryReference_||!alternateRealEyes_))throw std::runtime_error("trial_submission_display_policy");
        submissionHistoryRequired_=job.value("submissionHistoryRequired",false);
        if(submissionHistoryRequired_&&!submissionPairDisplay_)throw std::runtime_error("trial_submission_history_policy");
        finishedSourceTransfer_=job.value("finishedSourceTransfer",false);
        if(finishedSourceTransfer_&&(!finishAtUIReturn_||!finishedOutputCapture_))throw std::runtime_error("trial_finished_transfer_policy");
        producerStorage_=job.value("reusableProducerStorage",false);
        if(producerStorage_&&(!finishedSourceTransfer_||!alternateRealEyes_))throw std::runtime_error("trial_producer_storage_policy");
        depthStream_.EnableProducerStorage(producerStorage_);
        producerPrograms_=job.value("reusableProducerPrograms",false);
        if(producerPrograms_&&!producerStorage_)throw std::runtime_error("trial_producer_program_policy");
        depthStream_.EnableProducerPrograms(false);
        depthStream_.EnableProducerPrograms(producerPrograms_);
        submissionSavedOnly_=job.value("observeSavedSubmissionOnly",false);
        finishedWaterEvidence_=job.value("finishedWaterEvidence",false);
        if(finishedWaterEvidence_&&(!finishedSourceTransfer_||!rules_.waterMaterials||!connectedWaterHistory_))
            throw std::runtime_error("trial_finished_water_evidence_policy");
        finishedWaterRefractionEvidence_=job.value("finishedWaterRefractionEvidence",false);
        if(finishedWaterRefractionEvidence_&&(!finishedWaterEvidence_||!nativeWaterSampling_))
            throw std::runtime_error("trial_finished_water_refraction_policy");
        waterMotionEyeAlias_=job.value("waterMotionEyeAlias",false);
        if(waterMotionEyeAlias_&&(!finishedWaterEvidence_||!alternateRealEyes_||!nativeGeometryDepthOwner_))
            throw std::runtime_error("trial_water_motion_eye_policy");
        const bool waterColorDisparity=job.value("finishedWaterColorDisparity",false);
        if(waterColorDisparity&&!job.contains("finishedWaterDetailProgram"))throw std::runtime_error("trial_water_color_disparity_policy");
        if(job.contains("finishedWaterDetailProgram")){
            if(!finishedWarp_.Enabled()||!nativeWaterSampling_||!waterMotionEyeAlias_||!finishedSourceTransfer_||!alternateRealEyes_)
                throw std::runtime_error("trial_finished_water_detail_policy");
            auto code=Binary(job.at("finishedWaterDetailProgram"));Ptr<ID3D11ShaderReflection> reflection;
            if(job.at("finishedWaterDetailProgram").value("entry",std::string())!="main"||!afw_compact_shader::Reflection(code,afw_compact_shader::Stage::Compute,reflection))
                throw std::runtime_error("trial_finished_water_detail_shader");
            D3D11_SHADER_BUFFER_DESC buffer{};D3D11_SHADER_INPUT_BIND_DESC binding{};
            if(FAILED(reflection->GetConstantBufferByName("Water")->GetDesc(&buffer))||buffer.Size!=sizeof(afw_finished_water::Parameters)||
                FAILED(reflection->GetResourceBindingDescByName("Water",&binding))||binding.Type!=D3D_SIT_CBUFFER||binding.BindPoint!=0)
                throw std::runtime_error("trial_finished_water_detail_shader");
            const char* textures[]{"sourceDepth","sourceColor","waterMask","opaqueDepth","warpedColor","warpedDepth"};
            for(UINT slot=0;slot<6;++slot)if(FAILED(reflection->GetResourceBindingDescByName(textures[slot],&binding))||binding.Type!=D3D_SIT_TEXTURE||binding.BindPoint!=slot||binding.Dimension!=D3D_SRV_DIMENSION_TEXTURE2D)
                throw std::runtime_error("trial_finished_water_detail_shader");
            finishedWarp_.EnableWater(std::move(code),waterColorDisparity?1:0);
        }
        for(const auto& r:job.at("cases")){
            const auto key=r.at("vs").get<std::string>()+r.at("ps").get<std::string>();cases_.emplace(key,r.at("family"));
            strides_[key]=r.value("sampleStride",1u);if(!strides_[key]||strides_[key]>100000)throw std::runtime_error("trial_sample_stride");
        }
        if(cases_.empty()||cases_.size()>24)throw std::runtime_error("trial_cases");
        if(captureSceneVertices_&&cases_.size()>2)throw std::runtime_error("trial_vertex_capture_case_limit");
        if(submissionSavedOnly_&&(!producerPrograms_||!submissionPairProbe_||!submissionBoundaryReference_||!submissionPairDisplay_))
            throw std::runtime_error("trial_submission_observation_policy");
        continuationLimit_=job.value("producerContinuationFrames",0u);
        if(continuationLimit_&&(!ProducerContinuation::ValidLimit(continuationLimit_)||!submissionSavedOnly_||!producerStorage_||
            !producerPrograms_||!alternateRealEyes_||colorPhase_!=3||colorFrameLimit_!=4||imageComparisons_||
            referenceControls_||traceEnabled_||captureSceneVertices_||!submissionHistoryRequired_))
            throw std::runtime_error("trial_producer_continuation_policy");
        reflectionCache_=job.value("cacheProducerReflection",false);
        gpuWorkReplay_=job.value("gpuWorkReplay",false);
        if(reflectionCache_&&(!producerPrograms_||!continuationLimit_))throw std::runtime_error("trial_reflection_cache_policy");
        if(gpuWorkReplay_&&(!reflectionCache_||continuationLimit_<4))throw std::runtime_error("trial_gpu_work_replay_policy");
        if(continuationLimit_){
            continuationStream_.open(report.parent_path()/"producer-continuation.jsonl");
            if(!continuationStream_)throw std::runtime_error("trial_continuation_report");
            continuationStream_<<JSON({{"event","header"},{"frames",continuationLimit_},
                {"nativeExtent",{rules_.width,rules_.height}},{"nativeRenderingSuppressed",false},
                {"commandCapture",false},{"imageCapture",false},{"performanceMeasured",false}}).dump()<<'\n';
        }
        stream_.open(report);if(!stream_)throw std::runtime_error("trial_report");requested_=true;
        stream_<<JSON({{"event","header"},{"nativeExtent",{rules_.width,rules_.height}},
            {"alternateRealEyes",alternateRealEyes_},{"historyEyePolicy",alternateRealEyes_?"previous_real_eye":"fixed_eye"},
            {"finishedOutputCapture",finishedOutputCapture_},
            {"finishedWorldWarp",finishedWarp_.Enabled()},
            {"finishedPlayerGeometry",retainPlayerGeometry_},
            {"finishedPlayerReconstruction",finishedPlayer_.Enabled()},
            {"finishedBackgroundRepair",job.contains("finishedBackgroundProgram")},
            {"finishedTargetUI",finishedUI_.Enabled()},
            {"finishedPairPublication",publishFinishedPair_},
            {"finishAtUIReturn",finishAtUIReturn_},{"submissionPairProbe",submissionPairProbe_},{"submissionBoundaryReference",submissionBoundaryReference_},
            {"submissionPairDisplay",submissionPairDisplay_},
            {"submissionHistoryRequired",submissionHistoryRequired_},
            {"finishedSourceTransfer",finishedSourceTransfer_},{"finishedWaterEvidence",finishedWaterEvidence_},{"waterMotionEyeAlias",waterMotionEyeAlias_},
            {"reusableProducerStorage",producerStorage_},
            {"reusableProducerPrograms",producerPrograms_},
            {"producerContinuationFrames",continuationLimit_},
            {"cacheProducerReflection",reflectionCache_},
            {"gpuWorkReplay",gpuWorkReplay_},
            {"observeSavedSubmissionOnly",submissionSavedOnly_},
            {"finishedWaterRefractionEvidence",finishedWaterRefractionEvidence_},
            {"finishedWaterDetail",finishedWarp_.WaterEnabled()},
            {"finishedWaterColorDisparity",waterColorDisparity},
            {"captureImageComparisons",imageComparisons_},
            {"captureReferenceControls",referenceControls_},
            {"nativeMaterialPrograms",job.value("nativeMaterialPrograms",JSON::array()).size()},
            {"deferredCoordinateCameras",job.contains("deferredCoordinateProgram")?job.at("deferredCoordinateProgram").at("cameras"):JSON()},
            {"burleyCoordinateCameras",job.contains("burleyCoordinateProgram")?job.at("burleyCoordinateProgram").at("cameras"):JSON()},
            {"activeEyeMask",rules_.eyes.Mask()},{"compactExtent",{rules_.width/2,rules_.height}},{"cases",cases_.size()},
            {"comparisonPhase",comparisonPhase_},
            {"captureSceneVertices",captureSceneVertices_},
            {"comparisonNativeDepth",comparisonNativeDepth_},
            {"nativeGeometryDepthOwner",nativeGeometryDepthOwner_},{"nativeCoordinateDepth",nativeCoordinateDepth_},
            {"nativeDepthOnly",nativeDepthOnly_},{"nativeCoordinateMaterials",nativeCoordinateMaterials_},
            {"nativeMaterialOwnedDepthInputs",nativeMaterialOwnedDepthInputs_},{"nativeShadowMask",nativeShadowMask_},
            {"nativeForwardMaterials",nativeForwardMaterials_},
            {"nativeForwardMatchedAudit",nativeForwardMatchedAudit_},
            {"nativeWaterMatchedAudit",nativeWaterMatchedAudit_},
            {"nativeWaterSampling",nativeWaterSampling_},{"nativeReflectionBatch",nativeReflectionBatch_},{"nativeGaussianSampling",nativeGaussianSampling_},{"nativeVolumetricSampling",nativeVolumetricSampling_},{"nativeHDRSampling",nativeHDRSampling_},{"nativeTerminalSampling",nativeTerminalSampling_},{"nativeLightingAudit",nativeLightingAudit_},
            {"connectedOwnedDepth",connectedOwnedDepth_},
            {"connectedRasterPhase",connectedRasterPhase_},
            {"connectedVolumetricHistory",connectedVolumetricHistory_},{"connectedAlphaHistory",connectedAlphaHistory_},{"connectedExposureHistory",connectedExposureHistory_},{"connectedWaterHistory",connectedWaterHistory_},
            {"connectedColorTargets",colorTargets_},{"traceColorTargets",traceTargets_},{"colorSequenceFrameLimit",colorFrameLimit_},{"connectedColorPhase",colorPhase_},
            {"comparedAttachments","first_color_and_depth"},{"allBoundOutputsRendered",true},
            {"connectedFrame",false},{"performanceMeasured",false}}).dump()<<'\n';
    }
    void Flush(ID3D11DeviceContext* c){
        afw_native_mirror::Guard guard;
        if(nativeScreenShadowAudit_){
            if(auto result=nativeDepth_.FlushScreenShadowAudit(c,imageComparisons_);!result.is_null()){
                result["event"]="native_screen_shadow_audit";result["frame"]=frame_;result["phase"]=phase_;
                stream_<<result.dump()<<'\n';stream_.flush();
            }
        }
        if(traceFrame_)colorTrace_.Flush(c);
        if(auto result=depthStream_.FlushCompute(c);!result.is_null()){
            result["frame"]=frame_;result["phase"]=phase_;stream_<<result.dump()<<'\n';stream_.flush();
        }
        if(auto result=depthStream_.FlushPost(c);!result.is_null()){
            result["frame"]=frame_;result["phase"]=phase_;stream_<<result.dump()<<'\n';stream_.flush();
        }
        if(!pending_)return;
        const auto key=label_.at("vs").get<std::string>()+label_.at("ps").get<std::string>();
        if(minimumSamples_){
            auto coverage=pending_->Visibility(c);label_["rasterCoverage"]=coverage;
            if(pendingConnected_)label_["connectedRasterCoverage"]=pendingConnected_->Visibility(c);
            auto belowMinimum=[&](const JSON& value){return value.value("available",false)&&
                value.at("samples").at(0).get<UINT64>()<minimumSamples_&&value.at("samples").at(1).get<UINT64>()<minimumSamples_;};
            // A disagreement between the two paths must still be compared.
            // On exhaustion, read back the last candidate even if both are
            // small, so an entirely missing compact draw cannot evade review.
            label_["belowSampleThreshold"]=belowMinimum(coverage)&&(!pendingConnected_||belowMinimum(label_["connectedRasterCoverage"]));
            if(label_["belowSampleThreshold"].get<bool>()&&attempts_[key]<8){
                label_["event"]="coverage_rejected";label_["attempt"]=attempts_[key];label_["exhausted"]=attempts_[key]>=8;
                // No full image readbacks have occurred; refund only these
                // pending estimates. Sampling overhead is not a timing result.
                bytes_-=pending_->ReadbackBytes();if(pendingConnected_)bytes_-=pendingConnected_->ReadbackBytes();
                if(attempts_[key]<8){done_.erase(key);attemptedThisFrame_.erase(key);}
                stream_<<label_.dump()<<'\n';stream_.flush();pending_.reset();pendingConnected_.reset();return;
            }
        }
        label_["event"]="comparison";label_["results"]=pending_->Compare(c);
        if(pendingConnected_)label_["connectedResults"]=pendingConnected_->Compare(c);
        bool exercised=true,exact=true;
        for(const auto& eye:label_["results"]){
            exercised&=eye.at("images").at(0).at("nativeDrawWork").value("changedPixels",0ull)>0;
            for(const auto& image:eye.at("images"))exact&=image.value("available",false)&&image.value("changedBytes",1ull)==0;
        }
        label_["bothEyesExercised"]=exercised;
        // A fully occluded draw can produce exact equality without testing
        // shading. Retry up to three occurrences inside this same batch.
        // Never hide a mismatching result by trying later geometry.
        label_["retryOccludedDraw"]=!exercised&&exact&&attempts_[key]<3;
        if(label_["retryOccludedDraw"].get<bool>())done_.erase(key);
        stream_<<label_.dump()<<'\n';stream_.flush();pending_.reset();pendingConnected_.reset();
    }
    bool SubmissionRequested()const{return submissionPairProbe_;}
    bool SubmissionDisplayRequested()const{return submissionPairDisplay_&&(!submissionHistoryRequired_||submissionHistory_.Ready(frame_));}
    bool ExpectsSubmission()const{return requested_&&submissionPairProbe_&&colorFrame_;}
    UINT SubmissionControl()const{return finishedBoundary_.Control();}
    void Begin(ID3D11DeviceContext* c,uint32_t frame,uint32_t phase,std::span<const afw_native_targets::Slot> slots,uint32_t control=0,bool continuation=false){
        if(continuation&&(!continuationLimit_||phase!=3||colorFrames_<colorFrameLimit_||
            colorFrames_>=colorFrameLimit_+continuationLimit_||uint32_t(frame-previousRealFrame_)!=1))
            throw std::runtime_error("trial_continuation_frame");
        if(continuation&&!continuationStreamActive_){stream_.flush();stream_.swap(continuationStream_);continuationStreamActive_=true;}
        if(!continuation&&continuationStreamActive_)throw std::runtime_error("trial_continuation_reentry");
        continuationFrame_=continuation;
        if(!requested_)return;Flush(c);slots_.assign(slots.begin(),slots.end());frame_=frame;phase_=phase;issued_=0;attemptedThisFrame_.clear();occurrence_.clear();
        control_=control;
        frameStarted_=std::chrono::steady_clock::now();
        beginWallMs_=commandWallMs_=operationWallMs_=0;
        commandPhases_.fill(0);
        if(reflectionCache_){reflectionStart_=afw_compact_shader::reflectionThread.cache.Report();reflectionThread_=GetCurrentThreadId();}
        finishedCamera_.Reset();
        finishedPair_.Begin();
        // Capture selection only: menu and world use the same owned pipeline.
        // A frame outside the requested phase cannot consume its frame budget.
        colorFrame_=!colorTargets_.empty()&&phase==colorPhase_&&colorFrames_<colorFrameLimit_+(continuation?continuationLimit_:0);colorCompared_=false;
        frameEnded_=false;finishedNativeTarget_.Reset();submissionHistory_.Reset();
        if(!finishedBoundary_.Begin(finishAtUIReturn_&&colorFrame_,frame_))throw std::runtime_error("trial_unclosed_finished_boundary");
        if(finishAtUIReturn_&&colorFrame_){
            for(const auto& slot:slots_)if(slot.kind==afw_native_targets::Kind::Color&&slot.id==114)finishedNativeTarget_=slot.texture;
            if(!finishedNativeTarget_)throw std::runtime_error("trial_finished_native_target");
        }
        if(alternateRealEyes_&&colorFrame_){
            if(colorFrames_&&uint32_t(frame_-previousRealFrame_)!=1)throw std::runtime_error("trial_alternating_frame_gap");
            rules_.eyes=afw_compact_work::Eyes(1u<<(initialRealEye_^(colorFrames_&1)));
        }
        if(!colorFrame_)previousRealEye_=2;
        stream_<<JSON({{"event","query_checkpoint"},{"boundary","frame_begin"},{"frame",frame_},{"phase",phase_},
            {"activeEyeMask",rules_.eyes.Mask()},
            {"state",afw_native_mirror::QueryGuard::Describe(afw_native_mirror::QueryGuard::Inspect(c))}}).dump()<<'\n';
        if(colorFrame_)++colorFrames_;
        nativeMaterials_.Reset();nativeWaterMasks_.Reset();nativeUI_.Reset();nativeForward_.Reset();uiSource_.Reset();uiDraws_=uiReads_=0;waterMaskDelegated_=0;
        previousEyeConstants_.Reset();
        materialSnapshotRequests_=selectedFamilyDraws_=0;
        traceFrame_=traceEnabled_&&colorFrame_&&colorFrames_==1;traceCommand_=0;
        if(traceFrame_){afw_native_mirror::Guard guard;if(!colorTrace_.Begin(c,traceFullResolution_)){
            traceFrame_=false;stream_<<JSON({{"event","color_trace_begin_failed"},{"frame",frame_}}).dump()<<'\n';}}
        if(nativeCoordinateDepth_&&colorFrame_){afw_native_mirror::Guard guard;
            nativeDepth_.Begin(c,rules_,slots_,++generation_,nativeDepthOnly_,nativeMaterialOwnedDepthInputs_,nativeShadowMask_,nativeScreenShadows_,
                nativeScreenShadowAudit_,nativeScreenShadowMaterialControl_&&colorFrames_==2,nativeMaterialSoleWriter_&&nativeGeometryDepthOwner_);
            nativeDepth_.PruneInactiveInputs(pruneInactiveMaterialInputs_,slots_);}
        materialRouteDraws_=materialRouteDelegated_=materialRouteRetained_=materialRouteResidual_=0;
        materialRoutePrograms_.clear();materialResidualPrograms_.clear();
        geometryDepthDelegated_=materialDepthDelegated_=geometrySyncBypassed_=0;geometryDepthPrograms_.clear();materialDepthPrograms_.clear();
        shadowConsumerReads_=shadowProducerDraws_=0;
        if(connectedDepth_){afw_native_mirror::Guard guard;
            if(!colorFrame_){volumetricHistory_.Reset();alphaHistory_.Reset();exposureHistory_.Reset();waterHistory_.Reset();}
            if(!depthStream_.Begin(c,rules_,slots_,++generation_,colorFrame_?std::span<const UINT>(colorTargets_):std::span<const UINT>(),connectedRasterPhase_,
                connectedVolumetricHistory_&&colorFrame_?&volumetricHistory_:nullptr,frame_,
                connectedAlphaHistory_&&colorFrame_?&alphaHistory_:nullptr,
                connectedExposureHistory_&&colorFrame_?&exposureHistory_:nullptr,connectedWaterHistory_&&colorFrame_?&waterHistory_:nullptr))stream_<<JSON({{"event","depth_stream_begin_failed"},{"frame",frame_}}).dump()<<'\n';
            if(connectedOwnedDepth_&&colorFrame_)depthStream_.UseOwnedMainDepth();
            if(nativeWaterMatchedAudit_&&colorFrame_)depthStream_.EnableWaterControl();
            if(nativeWaterSampling_&&colorFrame_)depthStream_.EnableNativeWaterSampling();
            if(nativeReflectionBatch_&&colorFrame_)depthStream_.EnableNativeReflectionBatch();
            if(nativeGaussianSampling_&&colorFrame_)depthStream_.EnableNativeGaussianSampling();
            if(nativeVolumetricSampling_&&colorFrame_)depthStream_.EnableNativeVolumetricSampling();
            if(nativeHDRSampling_&&colorFrame_)depthStream_.EnableNativeHDRSampling();
            if(nativeLightingAudit_&&colorFrame_)depthStream_.EnableNativeLightingAudit();
            if(nativeTerminalSampling_&&colorFrame_)depthStream_.EnableNativeTerminalSampling();
            depthStream_.EnableImageComparisons(imageComparisons_);
            depthStream_.EnableReferenceControls(referenceControls_);
            depthStream_.EnableScreenAtlasReuse(reuseScreenAtlases_);
            if(finishedOutputCapture_&&colorFrame_&&!depthStream_.EnableFinishedOutput(c,frame_,rules_,finishedSourceTransfer_))
                throw std::runtime_error("trial_finished_output_begin");
            if(finishedWarp_.WaterEnabled()&&colorFrame_)depthStream_.EnableWaterDetail(c,frame_,rules_);
            if(finishedWaterEvidence_&&colorFrame_&&!continuationFrame_){
                if(!waterEvidence_.Begin(frame_,generation_,rules_.eyes.First(),rules_.width/2,rules_.height,colorFrames_+1>=colorFrameLimit_,finishedWaterRefractionEvidence_))
                    throw std::runtime_error("trial_finished_water_evidence_begin");
                depthStream_.CaptureWaterEvidence(&waterEvidence_);
            }
            if(finishedWarp_.Enabled()&&colorFrame_&&!finishedWarp_.Prepare(c,rules_.width/2,rules_.height))
                throw std::runtime_error("trial_finished_warp_prepare");
            if(finishedPlayer_.Enabled()&&colorFrame_&&!finishedPlayer_.Prepare(c,rules_.width/2,rules_.height))
                throw std::runtime_error("trial_finished_player_prepare");
            if(finishedUI_.Enabled()&&colorFrame_){
                if(!finishedUI_.Prepare(c,rules_.width/2,rules_.height))throw std::runtime_error("trial_finished_ui_prepare");
                finishedUI_.Begin(slots_,frame_,generation_,rules_.eyes.First());
            }
            if(retainPlayerGeometry_&&colorFrame_){
                playerGeometry_.Begin(c,frame_,generation_,rules_.eyes.First(),rules_.width/2,rules_.height);
                nativeDepth_.RetainPlayerGeometry(&playerGeometry_);
            }
            if(nativeGeometryDepthOwner_&&colorFrame_){
                for(UINT id:{4u,5u})if(std::any_of(slots_.begin(),slots_.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==id;})&&
                    !depthStream_.RetainAuxiliaryColor(rules_,slots_,id))throw std::runtime_error("trial_water_mask_lineage");
            }
            if(connectedShadowMask_&&colorFrame_&&!depthStream_.RetainAuxiliaryColor(rules_,slots_,18))
                throw std::runtime_error("trial_shadow_mask_lineage");
            if(connectedUI_&&colorFrame_){
                for(const auto& slot:slots_)if(slot.kind==afw_native_targets::Kind::Color&&slot.id==14)uiSource_=slot.texture;
                if(!uiSource_||!depthStream_.RetainAuxiliaryColor(rules_,slots_,14))throw std::runtime_error("trial_ui_lineage");
            }
            if(nativeForwardMaterials_&&colorFrame_&&!depthStream_.RetainAuxiliaryColor(rules_,slots_,85))
                throw std::runtime_error("trial_forward_lineage");}
        beginWallMs_=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-frameStarted_).count();
    }
    bool CanFinalize(UINT frame,const char* stage,bool before)const{
        if(!requested_||!finishAtUIReturn_||!colorFrame_||!stage)return false;
        const auto state=depthStream_.FinishedOutput().Report();
        return finishedBoundary_.Ready(frame,stage,before,state.value("uiPasses",0u));
    }
    bool Final(ID3D11DeviceContext* c,UINT frame,const char* stage,bool before,UINT control=0){
        if(!CanFinalize(frame,stage,before))return false;
        if(!finishedBoundary_.Finish(frame,stage,before,depthStream_.FinishedOutput().Report().value("uiPasses",0u),control))return false;
        // Early renderer housekeeping can precede WaitGetPoses/control advancement.
        // Bind the finished pair to the observed completion counter, never a guessed offset.
        control_=finishedBoundary_.Control();End(c);return true;
    }
    void End(ID3D11DeviceContext* c){
        if(!requested_)return;
        if(frameEnded_){
            if(finishedBoundary_.Finished()&&!finishedBoundary_.Closed()){
                if(submissionPairProbe_&&colorFrame_){
                    submissionConsumer_.Close();
                    stream_<<JSON({{"event","finished_pair_submit_closed"},{"frame",frame_},{"control",control_},{"complete",true}}).dump()<<'\n';
                    if(colorFrames_==colorFrameLimit_){afw_native_mirror::Guard guard;
                        for(auto row:submissionConsumer_.SavePending(c,finishedOutputDirectory_.parent_path()/"submission-frames",frame_))stream_<<row.dump()<<'\n';}
                }
                const bool complete=finishedBoundary_.Close();
                stream_<<JSON({{"event","finished_boundary_tail"},{"frame",frame_},{"phase",phase_},{"complete",complete},
                    {"commands",finishedBoundary_.Commands()},{"operations",finishedBoundary_.Operations()},{"writes",finishedBoundary_.Writes()}}).dump()<<'\n';stream_.flush();
                if(!complete)throw std::runtime_error("trial_finished_boundary_late_write");
            }return;
        }
        if(finishAtUIReturn_&&colorFrame_&&!finishedBoundary_.Finished())throw std::runtime_error("trial_finished_boundary_not_seen");
        frameEnded_=true;const auto endStarted=std::chrono::steady_clock::now();Flush(c);
        FlushNativeMaterials(c);
        if(nativeTerminalSampling_&&colorFrame_){afw_native_mirror::Guard guard;
            auto result=depthStream_.FinishTerminalBatch(c);result["event"]="native_terminal_batch_end";result["frame"]=frame_;
            result["performanceMeasured"]=false;stream_<<result.dump()<<'\n';}
        if(nativeLightingAudit_&&colorFrame_){afw_native_mirror::Guard guard;
            auto result=depthStream_.FinishLightingAudit(c);result["event"]="native_lighting_audit_end";result["frame"]=frame_;
            result["performanceMeasured"]=false;stream_<<result.dump()<<'\n';}
        if(nativeHDRSampling_&&colorFrame_){afw_native_mirror::Guard guard;
            auto result=depthStream_.FinishHDRBatch(c);result["event"]="native_hdr_batch_end";result["frame"]=frame_;
            result["performanceMeasured"]=false;stream_<<result.dump()<<'\n';}
        if(nativeVolumetricSampling_&&colorFrame_){afw_native_mirror::Guard guard;
            auto result=depthStream_.FinishVolumetricBatch(c);result["event"]="native_volumetric_batch_end";result["frame"]=frame_;
            result["performanceMeasured"]=false;stream_<<result.dump()<<'\n';}
        if(nativeReflectionBatch_&&colorFrame_){afw_native_mirror::Guard guard;
            auto result=depthStream_.FinishReflectionBatch(c);result["event"]="native_reflection_batch_end";result["frame"]=frame_;
            result["performanceMeasured"]=false;stream_<<result.dump()<<'\n';}
        if(nativeWaterMatchedAudit_&&colorFrame_){afw_native_mirror::Guard guard;
            auto result=depthStream_.FinishWaterControl(c);result["event"]="native_water_control_end";result["frame"]=frame_;
            result["performanceMeasured"]=false;stream_<<result.dump()<<'\n';}
        if(nativeForwardMaterials_&&colorFrame_){afw_native_mirror::Guard guard;
            const auto auditBytes=nativeForward_.AuditReadbackBytes();
            const bool withinBudget=SpendForwardReadback(auditBytes);
            stream_<<JSON({{"event","native_forward_materials_end"},{"frame",frame_},{"owner",nativeForward_.Report()},
                {"depthDraws",nativeDepth_.ForwardDrawCount()},{"readbackBudgetAvailable",withinBudget},
                {"auditReadbackBytes",withinBudget?auditBytes:0},{"auditReadbackTotal",forwardAuditBytes_},
                {"results",withinBudget?nativeForward_.AuditResults(c,slots_):JSON::array()},
                {"matchedStartingColors",nativeForwardMatchedAudit_},
                {"matchedHDRResults",withinBudget&&nativeForwardMatchedAudit_?nativeForward_.MatchedAuditResults(c):JSON::array()},
                {"initialHDRResults",withinBudget&&nativeForwardMatchedAudit_?nativeForward_.SeedAuditResults(c):JSON::array()},
                {"referenceBoundary","last_forward_export_per_target"},{"performanceMeasured",false}}).dump()<<'\n';}
        if(connectedShadowMask_&&colorFrame_)stream_<<JSON({{"event","owned_shadow_consumers_end"},{"frame",frame_},
            {"producerDraws",shadowProducerDraws_},{"consumerReads",shadowConsumerReads_},
            {"revision",nativeDepth_.ShadowRevision()},{"nativeColorSeeds",0},{"performanceMeasured",false}}).dump()<<'\n';
        if(connectedUI_&&colorFrame_){afw_native_mirror::Guard guard;
            const bool withinBudget=SpendFrameReadback(uint64_t(rules_.width)*rules_.height*8);
            stream_<<JSON({{"event","owned_ui_end"},{"frame",frame_},{"phase",phase_},{"producerDraws",uiDraws_},{"consumerReads",uiReads_},
                {"owner",nativeUI_.Report()},{"depthDraws",nativeDepth_.UIDrawCount()},{"nativeColorSeeds",0},
                {"readbackBudgetAvailable",withinBudget},{"results",withinBudget?depthStream_.CompareAuxiliaryColor(c,uiSource_.Get(),14):JSON::array()},
                {"performanceMeasured",false}}).dump()<<'\n';}
        SyncOwnedDepth(c);
        SyncGeometryDepth(c);
        CompareColorSequence(c,"frame_end",JSON());
        if(traceFrame_){afw_native_mirror::Guard guard;auto r=colorTrace_.Finish(c);r["frame"]=frame_;stream_<<r.dump()<<'\n';colorTrace_.Reset();traceFrame_=false;}
        if(nativeCoordinateDepth_&&colorFrame_){afw_native_mirror::Guard guard;
            const uint64_t needed=nativeDepth_.Get(rules_.eyes.First())?uint64_t(rules_.width)*rules_.height*8:0;
            const bool withinBudget=SpendFrameReadback(needed);
            auto depthResults=withinBudget?nativeDepth_.Compare(c):JSON::array();
            stream_<<JSON({{"event","native_coordinate_depth_end"},{"frame",frame_},
                {"report",nativeDepth_.Report()},{"readbackBudgetAvailable",withinBudget},
                {"results",depthResults}}).dump()<<'\n';}
        if(nativeShadowMask_&&colorFrame_){afw_native_mirror::Guard guard;
            const uint64_t needed=uint64_t(rules_.width)*rules_.height*8;
            const bool withinBudget=SpendFrameReadback(needed);
            auto results=withinBudget?nativeDepth_.CompareShadow(c):JSON::array();
            stream_<<JSON({{"event","native_shadow_mask_end"},{"frame",frame_},{"report",nativeDepth_.ShadowReport()},
                {"readbackBudgetAvailable",withinBudget},{"results",results}}).dump()<<'\n';}
        if(nativeScreenShadows_&&colorFrame_){afw_native_mirror::Guard guard;
            const bool withinBudget=SpendFrameReadback(uint64_t(rules_.width)*rules_.height*2);
            stream_<<JSON({{"event","native_screen_shadows_end"},{"frame",frame_},{"report",nativeDepth_.ScreenShadowReport()},
                {"readbackBudgetAvailable",withinBudget},{"results",withinBudget?nativeDepth_.CompareScreenShadows(c):JSON::array()}}).dump()<<'\n';}
        if(nativeCoordinateMaterials_&&colorFrame_)stream_<<JSON({{"event","native_coordinate_materials_end"},
            {"frame",frame_},{"report",nativeMaterials_.Report()}}).dump()<<'\n';
        if(nativeGeometryDepthOwner_&&colorFrame_)stream_<<JSON({{"event","native_water_mask_end"},
            {"frame",frame_},{"delegatedDraws",waterMaskDelegated_},{"report",nativeWaterMasks_.Report()}}).dump()<<'\n';
        if(nativeMaterialSoleWriter_&&colorFrame_)stream_<<JSON({{"event","native_material_route_end"},{"frame",frame_},
            {"report",{{"materialDraws",materialRouteDraws_},{"delegatedReadOnlyDraws",materialRouteDelegated_},
                {"retainedDepthWritingDraws",materialRouteRetained_},{"delegatedPrograms",materialRoutePrograms_},
                {"residualDepthDraws",materialRouteResidual_},{"residualDepthPrograms",materialResidualPrograms_},
                {"nativeOwnerCommittedDraws",nativeMaterials_.Report()["draws"]},
                {"nativeReferencePreserved",true},{"performanceMeasured",false}}}}).dump()<<'\n';
        if(nativeGeometryDepthOwner_&&colorFrame_)stream_<<JSON({{"event","native_geometry_route_end"},{"frame",frame_},
            {"report",{{"depthOnlyDelegated",geometryDepthDelegated_},{"depthOnlyPrograms",geometryDepthPrograms_},
                {"geometrySyncBypassed",geometrySyncBypassed_},{"geometrySyncPolicy","enabled_depth_or_stencil_tests"},
                {"materialDepthDelegated",materialDepthDelegated_},{"materialDepthPrograms",materialDepthPrograms_},
                {"geometryDepthImports",depthStream_.geometryDepthImports_},{"performanceMeasured",false}}}}).dump()<<'\n';
        if(connectedOwnedDepth_&&colorFrame_){afw_native_mirror::Guard guard;
            const uint64_t needed=uint64_t(rules_.width)*rules_.height*8;
            const bool withinBudget=SpendFrameReadback(needed);
            auto results=withinBudget?depthStream_.CompareMainDepth(c):JSON::array();
            stream_<<JSON({{"event","owned_depth_consumers_end"},{"frame",frame_},
                {"readbackBudgetAvailable",withinBudget},{"results",results}}).dump()<<'\n';}
        if(connectedDepth_){afw_native_mirror::Guard guard;
            if(connectedVolumetricHistory_&&colorFrame_){const bool committed=depthStream_.CommitHistory();
                stream_<<JSON({{"event","volumetric_history_commit"},{"frame",frame_},{"success",committed},{"history",volumetricHistory_.Describe()}}).dump()<<'\n';}
            if(connectedWaterHistory_&&colorFrame_){const bool committed=depthStream_.CommitWaterHistory();
                stream_<<JSON({{"event","water_history_commit"},{"frame",frame_},{"success",committed},{"history",waterHistory_.Describe()}}).dump()<<'\n';}
            if(connectedExposureHistory_&&colorFrame_){const bool committed=depthStream_.CommitExposureHistory();
                stream_<<JSON({{"event","exposure_history_commit"},{"frame",frame_},{"success",committed},{"history",exposureHistory_.Describe()}}).dump()<<'\n';}
            if(connectedAlphaHistory_&&colorFrame_){const bool committed=depthStream_.CommitAlphaHistory();
                const bool withinBudget=committed&&SpendFrameReadback(uint64_t(rules_.width)*rules_.height*8);
                stream_<<JSON({{"event","alpha_history_commit"},{"frame",frame_},{"success",committed},{"history",alphaHistory_.Describe()},
                    {"readbackBudgetAvailable",withinBudget},{"results",withinBudget?depthStream_.CompareAlphaHistory(c):JSON::array()}}).dump()<<'\n';}
            stream_<<JSON({{"event","depth_stream_end"},{"frame",frame_},{"report",depthStream_.Report()}}).dump()<<'\n';}
        if(finishedOutputCapture_&&colorFrame_){afw_native_mirror::Guard guard;
            const bool keep=!continuationFrame_&&colorFrames_+1>=colorFrameLimit_;
            auto output=depthStream_.FinishOutput(c,slots_,imageComparisons_&&keep?finishedOutputDirectory_:std::filesystem::path{});
            if(finishedWarp_.Enabled()){
                auto* mask=finishedPlayer_.Enabled()?finishedPlayer_.Source(depthStream_.FinishedOutput(),finishedCamera_,playerGeometry_):nullptr;
                auto warp=finishedWarp_.Execute(c,depthStream_.FinishedOutput(),finishedCamera_,keep,mask,finishedWarp_.WaterEnabled()?&depthStream_.WaterDetailSource():nullptr);
                warp["phase"]=phase_;stream_<<warp.dump()<<'\n';
                if(finishedPlayer_.Enabled()){
                    auto player=finishedPlayer_.Complete(c,finishedWarp_.Color(),finishedWarp_.Depth(),keep);
                    player["phase"]=phase_;stream_<<player.dump()<<'\n';
                    submissionHistory_.Observe(frame_,warp.value("historyUsed",false),player.value("historyUsed",false));
                    stream_<<JSON({{"event","finished_pair_readiness"},{"frame",frame_},
                        {"worldHistory",warp.value("historyUsed",false)},{"playerHistory",player.value("historyUsed",false)},
                        {"historyRequired",submissionHistoryRequired_},{"displayReady",SubmissionDisplayRequested()}}).dump()<<'\n';
                    if(finishedUI_.Enabled()){
                        auto ui=finishedUI_.Complete(c,depthStream_.FinishedOutput(),finishedPlayer_.Color()->srv.Get(),finishedPlayer_.Depth()->srv.Get(),keep);
                        ui["phase"]=phase_;stream_<<ui.dump()<<'\n';
                        if(publishFinishedPair_){
                            auto pair=finishedPair_.Publish(c,depthStream_.FinishedOutput(),finishedCamera_.Cameras(),finishedUI_,rules_.eyes.First(),keep);
                            pair["phase"]=phase_;stream_<<pair.dump()<<'\n';
                            if(submissionPairProbe_&&!submissionConsumer_.Arm(c,frame_,control_,rules_.eyes.First(),finishedPair_.View(c,0),finishedPair_.View(c,1),keep,submissionBoundaryReference_?finishedNativeTarget_.Get():nullptr,finishedPair_.Pin(),!submissionSavedOnly_||keep))
                                throw std::runtime_error("trial_submission_pair_arm");
                        }
                    }
                }
            }
            if(retainPlayerGeometry_){auto geometry=playerGeometry_.Finish(keep);geometry["phase"]=phase_;stream_<<geometry.dump()<<'\n';}
            if(!imageComparisons_&&keep)finishedPending_.push_back(depthStream_.TakeFinishedOutput());
            output["filesPending"]=!imageComparisons_&&keep;
            output["event"]="finished_frame_output";output["phase"]=phase_;stream_<<output.dump()<<'\n';}
        if(finishedWaterEvidence_&&colorFrame_&&!continuationFrame_)stream_<<waterEvidence_.Finish().dump()<<'\n';
        stream_<<JSON({{"event","frame_end"},{"frame",frame_},{"phase",phase_},{"colorFrame",colorFrame_},{"colorPhase",colorPhase_},
            {"producerContinuation",continuationFrame_},
            {"reflectionCache",ReflectionReport()},
            {"zeroInitialization",{{"materials",nativeMaterials_.ZeroInitialization()},
                {"waterMasks",nativeWaterMasks_.ZeroInitialization()},{"ui",nativeUI_.ZeroInitialization()},
                {"forward",nativeForward_.ZeroInitialization()},{"screen",depthStream_.ZeroInitialization()}}},
            {"commandPhasesCpuMs",CommandPhases()},
            {"completionBoundary",finishedBoundary_.Finished()?"final_ui_return":"next_native_frame"},{"issued",issued_},{"total",total_},{"skipped",skipped_},{"readbackBytes",bytes_+frameBytes_+forwardAuditBytes_},
            {"activeEyeMask",rules_.eyes.Mask()},{"previousRealEye",previousRealEye_<2?JSON(previousRealEye_):JSON()},
            {"previousEyeConstants",previousEyeConstants_.Report()},
            {"captureImageComparisons",imageComparisons_},
            {"diagnosticFrameWallMs",std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-frameStarted_).count()},
            {"diagnosticWorkWallMs",{{"begin",beginWallMs_},{"commands",commandWallMs_},{"operations",operationWallMs_},
                {"end",std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-endStarted).count()}}},
            {"materialSnapshotRequests",materialSnapshotRequests_},{"selectedFamilyDraws",selectedFamilyDraws_},
            {"sampleReadbackBytes",bytes_},{"frameReadbackBytes",frameBytes_},{"forwardAuditReadbackBytes",forwardAuditBytes_},
            {"queryState",afw_native_mirror::QueryGuard::Describe(afw_native_mirror::QueryGuard::Inspect(c))}}).dump()<<'\n';stream_.flush();
        if(alternateRealEyes_&&colorFrame_){previousRealEye_=rules_.eyes.First();previousRealFrame_=frame_;}
        // All four real-eye frames are now frozen. Disk work cannot separate
        // the two saved temporal frames, even if mapping/writing stalls here.
        if(colorFrame_&&colorFrames_==colorFrameLimit_&&!finishedPending_.empty()){
            afw_native_mirror::Guard guard;
            for(auto& output:finishedPending_){auto event=output.Report();const auto start=std::chrono::steady_clock::now();
                event["planes"]=output.Save(c,finishedOutputDirectory_);event["event"]="finished_frame_files";
                event["afterCaptureFrame"]=frame_;event["saveWallMs"]=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                stream_<<event.dump()<<'\n';stream_.flush();}
            finishedPending_.clear();}
        if(colorFrame_&&colorFrames_==colorFrameLimit_&&finishedWarp_.Enabled()){
            afw_native_mirror::Guard guard;
            for(auto event:finishedWarp_.SavePending(c,finishedOutputDirectory_.parent_path()/"warped-frames",frame_))stream_<<event.dump()<<'\n';
            stream_.flush();}
        if(colorFrame_&&colorFrames_==colorFrameLimit_&&retainPlayerGeometry_){
            afw_native_mirror::Guard guard;
            for(auto event:playerGeometry_.SavePending(c,finishedOutputDirectory_.parent_path()/"player-geometry",frame_))stream_<<event.dump()<<'\n';
            if(finishedPlayer_.Enabled())for(auto event:finishedPlayer_.SavePending(c,finishedOutputDirectory_.parent_path()/"player-frames",frame_))stream_<<event.dump()<<'\n';
            if(finishedUI_.Enabled())for(auto event:finishedUI_.SavePending(c,finishedOutputDirectory_.parent_path()/"ui-frames",frame_))stream_<<event.dump()<<'\n';
            if(publishFinishedPair_)for(auto event:finishedPair_.SavePending(c,finishedOutputDirectory_.parent_path()/"pair-frames",frame_))stream_<<event.dump()<<'\n';
            stream_.flush();}
        if(colorFrame_&&colorFrames_==colorFrameLimit_&&finishedWaterEvidence_){
            afw_native_mirror::Guard guard;
            for(auto event:waterEvidence_.SavePending(c,finishedOutputDirectory_.parent_path()/"water-evidence",frame_))stream_<<event.dump()<<'\n';
            stream_.flush();}}
    bool PrepareSubmissionRoute(ID3D11DeviceContext* c,UINT frame,UINT control,const std::array<std::array<float,4>,2>& observed,
        int colorSpace,unsigned flags,FinishedPairRoute& route){
        if(!ExpectsSubmission()||!SubmissionDisplayRequested()||!finishedBoundary_.Finished()||finishedBoundary_.Closed()||
            frame!=frame_||control!=control_)return false;
        std::array<std::array<float,4>,2> expected;
        for(UINT eye=0;eye<2;++eye)expected[eye]=finishedCamera_.Cameras()[eye].displayFov;
        const bool ready=route.Arm(c,frame,control,rules_.width/2,rules_.height,finishedPair_.View(c,0),finishedPair_.View(c,1),expected,observed,colorSpace,flags,finishedPair_.Pin());
        stream_<<JSON({{"event","finished_pair_route"},{"frame",frame},{"control",control},{"ready",ready},
            {"width",rules_.width/2},{"height",rules_.height},{"expectedFov",expected},{"runtimeFov",observed},
            {"colorSpace",colorSpace},{"flags",flags},{"wholePairPinned",ready},{"performanceMeasured",false}}).dump()<<'\n';
        return ready;
    }
    bool Submission(ID3D11DeviceContext* c,UINT frame,UINT control,UINT eye,ID3D11Texture2D* native,const D3D11_BOX& box,bool flip,bool before,int result,bool forwarded=false){
        if(!ExpectsSubmission())return false;
        afw_native_mirror::Guard guard;
        if(!finishedBoundary_.Finished()||finishedBoundary_.Closed())throw std::runtime_error("trial_submission_before_completion");
        const bool ok=before?submissionConsumer_.Before(c,frame,control,eye,native,box,flip):submissionConsumer_.After(c,frame,control,eye,result,forwarded);
        if(!ok)throw std::runtime_error(before?"trial_submission_identity_or_bounds":"trial_submission_result_or_order");
        if(!before)stream_<<submissionConsumer_.Receipts().back().dump()<<'\n';
        return true;
    }
    void Abort(){waterEvidence_.Cancel();submissionConsumer_.Reset();submissionHistory_.Reset();finishedBoundary_.Reset();finishedNativeTarget_.Reset();frameEnded_=false;finishedPair_.Cancel();finishedUI_.Reset();finishedPlayer_.Reset();playerGeometry_.Cancel();finishedPending_.clear();finishedCamera_.Reset();finishedWarp_.Reset();pending_.reset();pendingConnected_.reset();colorTrace_.Reset();traceFrame_=false;depthStream_.Reset();nativeDepth_.Reset();nativeMaterials_.Reset();nativeWaterMasks_.Reset();nativeUI_.Reset();nativeForward_.Reset();uiSource_.Reset();volumetricHistory_.Reset();alphaHistory_.Reset();exposureHistory_.Reset();waterHistory_.Reset();previousEyeConstants_.Reset();previousRealEye_=2;slots_.clear();}
    void Operation(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){
        if(!requested_)return;
        if(finishedBoundary_.Finished()){
            Ptr<ID3D11Resource> destination=op.destination;if(op.view)op.view->GetResource(&destination);
            using K=afw_native_resource::Kind;
            const bool read=op.kind==K::Unmap||(op.kind==K::Map&&(op.map==D3D11_MAP_READ||FAILED(op.result)));
            const bool writes=!read&&(destination.Get()==finishedNativeTarget_.Get()||op.kind==K::CommandList);
            if(!finishedBoundary_.Tail(writes,true))throw std::runtime_error("trial_finished_boundary_operation_write");return;
        }
        WorkTimer timing{operationWallMs_};
        Flush(c);
        if(finishedUI_.Enabled()&&colorFrame_)finishedUI_.Operation(op);
        if(nativeCoordinateMaterials_&&colorFrame_&&(nativeMaterials_.Touches(op)||nativeWaterMasks_.Touches(op)||nativeUI_.Touches(op)||nativeForward_.Touches(op))){
            if(nativeMaterialSoleWriter_&&nativeGeometryDepthOwner_){
                const auto access=NativeCoordinateMaterials::Access::ForOperation(op);FlushNativeMaterials(c,&access);
            }else FlushNativeMaterials(c);
        }
        if(connectedOwnedDepth_&&op.source==nativeDepth_.Source())SyncOwnedDepth(c);
        if(nativeCoordinateDepth_&&colorFrame_){afw_native_mirror::Guard guard;nativeDepth_.Operation(c,op);}
        if(connectedDepth_){afw_native_mirror::Guard guard;depthStream_.Operation(c,rules_,slots_,op);}
    }
    void Command(ID3D11DeviceContext* c,const JSON& state,const JSON& command,const UploadReader& nativeReader){
        lastCommandReplaced_=false;
        if(!requested_)return;
        if(finishedBoundary_.Finished()){
            bool writes=false;
            if(state.value("kind",std::string())=="compute"){
                std::array<ID3D11UnorderedAccessView*,64> outputs{};Ptr<ID3D11Device> d;c->GetDevice(&d);
                const UINT count=d->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:D3D11_PS_CS_UAV_REGISTER_COUNT;
                c->CSGetUnorderedAccessViews(0,count,outputs.data());
                for(auto raw:outputs){Ptr<ID3D11UnorderedAccessView> view;view.Attach(raw);if(view&&Texture(view.Get())==finishedNativeTarget_)writes=true;}
            }else{
                const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
                if(effects.color){std::array<ID3D11RenderTargetView*,8> outputs{};c->OMGetRenderTargets(8,outputs.data(),nullptr);
                    for(auto raw:outputs){Ptr<ID3D11RenderTargetView> view;view.Attach(raw);if(view&&Texture(view.Get())==finishedNativeTarget_)writes=true;}}
                if(effects.uav){std::array<ID3D11UnorderedAccessView*,64> outputs{};Ptr<ID3D11Device> d;c->GetDevice(&d);
                    const UINT count=d->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:D3D11_PS_CS_UAV_REGISTER_COUNT;
                    c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,count,outputs.data());
                    for(auto raw:outputs){Ptr<ID3D11UnorderedAccessView> view;view.Attach(raw);if(view&&Texture(view.Get())==finishedNativeTarget_)writes=true;}}
            }
            if(!finishedBoundary_.Tail(writes,false))throw std::runtime_error("trial_finished_boundary_draw_write");return;
        }
        WorkTimer timing{commandWallMs_};
        afw_compact_shader::ReflectionScope reflectionScope(reflectionCache_);
        PhaseTimer phases(reflectionCache_?&commandPhases_:nullptr);
        try{Flush(c);phases.Next(CommandPhase::Camera);
        if(finishedWarp_.Enabled()&&colorFrame_&&!finishedCamera_.Ready()&&MainDepthBound(c)&&state.value("kind",std::string())=="raster"){
            const auto vertex=state.value("vs",JSON::object());
            if(vertex.is_object())if(auto found=nativePrograms_.find(vertex.value("sha256",std::string()));found!=nativePrograms_.end())
                finishedCamera_.Observe(c,found->second.original,nativeReader,frame_,cameraEpoch_,
                    std::chrono::duration_cast<std::chrono::nanoseconds>(frameStarted_.time_since_epoch()).count(),rules_.width/2,rules_.height,previousRealEye_);
        }
        phases.Next(CommandPhase::Temporal);
        PreviousEyeConstants::Scope previousScope;UploadReader reader=nativeReader;
        if(alternateRealEyes_&&colorFrame_&&previousRealEye_<2){
            std::array<const Bytes*,3> codes{};const char* names[]{"vs","ps","cs"};
            for(UINT stage=0;stage<3;++stage){
                if(!state.contains(names[stage])||!state[names[stage]].is_object())continue;
                const auto hash=state[names[stage]].value("sha256",std::string());
                if(auto p=nativePrograms_.find(hash);p!=nativePrograms_.end())codes[stage]=&p->second.original;
                else if(stage==2){if(auto p=screenShadowPrograms_.find(hash);p!=screenShadowPrograms_.end())codes[stage]=&p->second.code;}
            }
            const bool waterPixelEyeZero=waterMotionEyeAlias_&&MainDepthBound(c)&&NativeCoordinateMaterials::WaterMaskEligible(c,state,command);
            if(!previousScope.Begin(previousEyeConstants_,c,codes,nativeReader,rules_.eyes.First(),previousRealEye_,waterPixelEyeZero))
                throw std::runtime_error("trial_previous_eye_constants");
            reader=[&](ID3D11Buffer* buffer){auto bytes=previousEyeConstants_.Read(buffer);return bytes?bytes:nativeReader(buffer);};
        }
        phases.Next(CommandPhase::Classification);++traceCommand_;
        const bool material=nativeCoordinateMaterials_&&colorFrame_&&NativeCoordinateMaterials::Eligible(c,state,command);
        const bool depthDelegated=nativeGeometryDepthOwner_&&colorFrame_&&DepthOnlyGeometry(c,state);
        const bool waterMask=nativeGeometryDepthOwner_&&colorFrame_&&MainDepthBound(c)&&NativeCoordinateMaterials::WaterMaskEligible(c,state,command);
        const bool shadowProducer=connectedShadowMask_&&colorFrame_&&state.value("kind",std::string())=="raster"&&
            (command.value("kind",0u)==2||command.value("kind",0u)==3)&&nativeDepth_.IsShadowOutput(c);
        const bool ui=connectedUI_&&colorFrame_&&MainDepthBound(c)&&NativeCoordinateMaterials::UIEligible(c,state,command,slots_);
        if(ui&&finishedUI_.Enabled()){
            auto vs=nativePrograms_.find(state.at("vs").at("sha256"));auto ps=nativePrograms_.find(state.at("ps").at("sha256"));
            if(vs==nativePrograms_.end()||ps==nativePrograms_.end())throw std::runtime_error("trial_finished_ui_identity");
            afw_native_mirror::Guard guard;finishedUI_.Capture(c,vs->second,ps->second.original,state,command,reader);
        }
        const bool forward=nativeForwardMaterials_&&colorFrame_&&MainDepthBound(c)&&NativeCoordinateMaterials::ForwardEligible(c,state,command,slots_);
        if(connectedUI_&&colorFrame_){
            std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),nullptr);
            bool writes=false;for(auto v:raw)if(v){writes|=Texture(v).Get()==uiSource_.Get();v->Release();}
            if(writes&&!ui)throw std::runtime_error("trial_ui_unqualified_writer");
            if(DepthStream::ReadsResource(c,state,uiSource_.Get())){
                FlushNativeMaterials(c);
                // A clear-only UI is valid when no widgets are visible. The
                // retained images still require an observed current-frame clear.
                if(nativeUI_.Failed()||!depthStream_.Ready(uiSource_.Get()))
                    throw std::runtime_error("trial_ui_unowned_consumer");
                ++uiReads_;
            }
        }
        bool selected=false;
        if(material&&state.contains("vs")&&state["vs"].is_object()&&state.contains("ps")&&state["ps"].is_object())
            selected=cases_.contains(state["vs"].value("sha256",std::string())+state["ps"].value("sha256",std::string()));
        if(selected)++selectedFamilyDraws_;
        phases.Next(CommandPhase::MaterialSync);
        if(nativeMaterialSoleWriter_&&nativeGeometryDepthOwner_&&colorFrame_){
            // The first G-buffer read needs a complete snapshot. A selected
            // comparison requests its snapshot only after sampling gates pass
            // in SelectCommand; later draws of that family need normal access.
            if(!colorCompared_&&depthStream_.ReadsColor(c,state))FlushNativeMaterials(c);
            else if(nativeMaterials_.Dirty()||nativeWaterMasks_.Dirty()||nativeUI_.Dirty()||nativeForward_.Dirty()){
                const auto access=NativeCoordinateMaterials::Access::Capture(c,state);
                FlushNativeMaterials(c,&access,material,waterMask,ui,forward);
            }
        }else if(!material||selected||depthStream_.ReadsColor(c,state))FlushNativeMaterials(c);
        phases.Next(CommandPhase::Preparation);
        const NativeMaterialViews* materialViews=nullptr;
        if(material){afw_native_mirror::Guard guard;materialViews=nativeMaterials_.Prepare(c,depthStream_,rules_);
            if(!materialViews)depthStream_.RejectOwnedMainDepth();}
        const NativeMaterialViews* waterMaskViews=nullptr;
        if(waterMask){afw_native_mirror::Guard guard;waterMaskViews=nativeWaterMasks_.Prepare(c,depthStream_,rules_,true);
            if(!waterMaskViews)throw std::runtime_error("trial_native_water_mask_prepare_failed");}
        const NativeMaterialViews* uiViews=nullptr;
        if(ui){afw_native_mirror::Guard guard;uiViews=nativeUI_.Prepare(c,depthStream_,rules_,false,true);
            if(!uiViews)throw std::runtime_error("trial_ui_prepare");}
        const NativeMaterialViews* forwardViews=nullptr;
        if(forward){afw_native_mirror::Guard guard;forwardViews=nativeForward_.PrepareForward(c,depthStream_,rules_,slots_);
            if(!forwardViews)throw std::runtime_error("trial_forward_prepare");
            if(nativeForwardMatchedAudit_&&!nativeForward_.PrepareMatchedAudit(c))throw std::runtime_error("trial_forward_audit_prepare");}
        // Import only when an image consumer needs the latest revision, not
        // for each depth-only geometry draw. Color+depth sees the BEFORE state;
        // the independent producer advances only after the consumer executes.
        phases.Next(CommandPhase::DepthSync);
        if(connectedOwnedDepth_&&depthStream_.ReadsMainDepth(c,state))SyncOwnedDepth(c);
        SyncShadowMask(c,state);
        if(nativeGeometryDepthOwner_&&colorFrame_&&!material&&!depthDelegated&&!waterMask&&!shadowProducer&&!ui&&!forward&&MainDepthBound(c)){
            if(state.value("kind",std::string())!="raster"||DepthStream::RasterDepthTests(c))SyncGeometryDepth(c);
            else ++geometrySyncBypassed_;
        }
        if(selectedCubemapEnabled_&&colorFrame_&&state.value("kind",std::string())=="compute"&&
           state.contains("cs")&&state["cs"].is_object()&&selectedCubemap_.Matches(state["cs"].value("sha256",std::string()))){
            if(rules_.eyes.Size()!=1||command.value("kind",std::string())!="Dispatch"||
               afw_native_mirror::QueryGuard::Blocked(c))throw std::runtime_error("trial_selected_cube_command");
            FlushNativeMaterials(c);
            std::array<ID3D11Texture2D*,2> expected{},compact{};
            for(const auto& slot:slots_){
                if(slot.kind==afw_native_targets::Kind::Depth&&slot.id==7)expected[0]=slot.texture.Get();
                if(slot.kind==afw_native_targets::Kind::Color&&slot.id==1)expected[1]=slot.texture.Get();
            }
            std::array<uint64_t,2> revisions{};
            for(UINT i=0;i<2;++i){
                if(!expected[i]||!depthStream_.Ready(expected[i]))throw std::runtime_error("trial_selected_cube_stale_input");
                auto image=depthStream_.WaterControlImage(expected[i]);compact[i]=image.eyes[rules_.eyes.First()].Get();revisions[i]=image.revision;
                if(!compact[i]||!revisions[i])throw std::runtime_error("trial_selected_cube_missing_input");
            }
            const auto groups=command.at("groups").get<std::array<UINT,3>>();
            {afw_native_mirror::Guard guard;
                if(!selectedCubemap_.Execute(c,rules_.eyes.First(),groups[0],groups[1],groups[2],expected,compact,state["cs"].at("sha256")))
                    throw std::runtime_error(selectedCubemap_.Failure());}
            // Set before logging: failure in diagnostic I/O must never execute
            // the original dispatch again after updating shared history once.
            lastCommandReplaced_=true;
            stream_<<JSON({{"event","selected_cubemap_replacement"},{"frame",frame_},{"eye",rules_.eyes.First()},
                {"groups",groups},{"inputRevisions",revisions},{"dispatches",selectedCubemap_.Calls()},
                {"nativeDispatchSuppressed",true},{"privateInputs",true},{"sharedOutputs",true}}).dump()<<'\n';
            return;
        }
        if(colorFrame_&&!colorCompared_&&depthStream_.ReadsColor(c,state))CompareColorSequence(c,"first_consumer",command);
        phases.Next(CommandPhase::Selection);SelectCommand(c,state,command,reader);
        if(nativeCoordinateDepth_&&colorFrame_&&!connectedOwnedDepth_){afw_native_mirror::Guard guard;nativeDepth_.Draw(c,rules_,nativePrograms_,state,command,reader);}
        // A read-only material draw has no contribution to the translated
        // geometry DSV. Once the independent owner commits it, that owner is
        // its sole color writer. Depth-writing/auxiliary draws retain their
        // existing route until their own raster-domain contracts are replaced.
        const bool delegated=nativeMaterialSoleWriter_&&material&&NativeCoordinateMaterials::ReadOnlyDepth(c);
        const bool delegatedMaterialDepth=nativeGeometryDepthOwner_&&material&&!delegated;
        const bool residual=nativeMaterialResidualDepth_&&material&&!delegated&&!delegatedMaterialDepth;
        phases.Next(CommandPhase::NativeOwners);
        if(depthDelegated){
            afw_native_mirror::Guard guard;const auto before=nativeDepth_.Revision();
            nativeDepth_.Draw(c,rules_,nativePrograms_,state,command,reader,nullptr,&screenShadowPrograms_);
            if(nativeDepth_.Failed()||nativeDepth_.Revision()==before)
                throw std::runtime_error("trial_geometry_depth_owner_failed");
            ++geometryDepthDelegated_;
            const auto ps=state.value("ps",JSON());
            ++geometryDepthPrograms_[ps.is_object()?ps.value("sha256",std::string()):"none"];
        }
        if(waterMask){
            // Mask, velocity, depth and stencil must share the same hardware
            // raster coordinates. This replaces the translated producer; it
            // is not a repair draw or an import of native reference color.
            afw_native_mirror::Guard guard;const auto before=nativeDepth_.Revision();
            nativeDepth_.Draw(c,rules_,nativePrograms_,state,command,reader,waterMaskViews,&screenShadowPrograms_,true);
            if(nativeDepth_.Failed()||nativeDepth_.Revision()!=before+1)throw std::runtime_error("trial_native_water_mask_draw_failed");
            nativeWaterMasks_.Commit();++waterMaskDelegated_;
        }
        if(shadowProducer){
            afw_native_mirror::Guard guard;const auto before=nativeDepth_.ShadowRevision();
            nativeDepth_.Draw(c,rules_,nativePrograms_,state,command,reader,nullptr,&screenShadowPrograms_);
            if(nativeDepth_.Failed()||nativeDepth_.ShadowRevision()!=before+1)
                throw std::runtime_error("trial_owned_shadow_mask_producer");
            ++shadowProducerDraws_;
        }
        if(ui){
            afw_native_mirror::Guard guard;const auto before=nativeDepth_.UIDrawCount();
            nativeDepth_.Draw(c,rules_,nativePrograms_,state,command,reader,uiViews,&screenShadowPrograms_,false,true);
            if(nativeDepth_.Failed()||nativeDepth_.UIDrawCount()!=before+1)throw std::runtime_error("trial_ui_producer");
            nativeUI_.Commit();++uiDraws_;
        }
        if(forward){
            afw_native_mirror::Guard guard;const auto before=nativeDepth_.ForwardDrawCount();const auto revision=nativeDepth_.Revision();
            nativeDepth_.Draw(c,rules_,nativePrograms_,state,command,reader,forwardViews,&screenShadowPrograms_,false,false,true);
            if(nativeDepth_.Failed()||nativeDepth_.ForwardDrawCount()!=before+1)throw std::runtime_error("trial_forward_producer");
            nativeForward_.Commit();
            if(nativeForwardMatchedAudit_&&!nativeForward_.ReplayMatchedAudit(c,command,nativeDepth_.Source(),revision,nativeDepth_.Revision()))
                throw std::runtime_error("trial_forward_audit_replay");
        }
        if(delegated||delegatedMaterialDepth){
            afw_native_mirror::Guard guard;const auto before=nativeDepth_.MaterialDrawCount();
            if(!materialViews)throw std::runtime_error("trial_native_material_owner_missing");
            nativeDepth_.Draw(c,rules_,nativePrograms_,state,command,reader,materialViews,&screenShadowPrograms_);
            if(nativeDepth_.Failed()||nativeDepth_.MaterialDrawCount()!=before+1)
                throw std::runtime_error("trial_native_material_owner_failed");
            nativeMaterials_.Commit();
            if(nativeMaterials_.Failed())throw std::runtime_error("trial_native_material_commit_failed");
            if(delegated){++materialRouteDelegated_;++materialRoutePrograms_[state.at("ps").at("sha256").get<std::string>()];}
            else {++materialDepthDelegated_;++materialDepthPrograms_[state.at("ps").at("sha256").get<std::string>()];}
        }
        if(nativeMaterialSoleWriter_&&material){++materialRouteDraws_;if(!delegated&&!residual&&!delegatedMaterialDepth)++materialRouteRetained_;}
        if(residual){
            afw_native_mirror::Guard guard;
            if(!materialViews||!depthStream_.DrawMaterialDepth(c,rules_,slots_,programs_,state,command,reader))
                throw std::runtime_error("trial_material_residual_depth_failed");
            ++materialRouteResidual_;++materialResidualPrograms_[state.at("ps").at("sha256").get<std::string>()];
        }
        // A selected depth-writing draw must see the stream BEFORE its own
        // contribution. Advance only after preparing both comparisons.
        phases.Next(CommandPhase::Stream);
        if(connectedDepth_&&!delegated&&!residual&&!depthDelegated&&!delegatedMaterialDepth&&!waterMask&&!shadowProducer&&!ui&&!forward){afw_native_mirror::Guard guard;const auto before=depthStream_.DrawCount();
            depthStream_.Draw(c,rules_,slots_,programs_,state,command,reader);
            if(traceFrame_&&!colorCompared_&&depthStream_.DrawCount()!=before){
                std::array<ID3D11RenderTargetView*,8> rt{};c->OMGetRenderTargets(8,rt.data(),nullptr);
                std::set<ID3D11Texture2D*> seen;
                for(auto raw:rt){Ptr<ID3D11RenderTargetView> view;view.Attach(raw);auto t=Texture(view.Get());if(!t||!seen.insert(t.Get()).second)continue;
                    for(const auto& slot:slots_)if(slot.kind==afw_native_targets::Kind::Color&&slot.texture==t){
                        if(!traceTargets_.empty()&&std::find(traceTargets_.begin(),traceTargets_.end(),slot.id)==traceTargets_.end())break;
                        for(auto eye:rules_.eyes){UINT origin=0;if(auto sample=depthStream_.SampleColor(t.Get(),eye,origin)){
                            JSON label={{"commandIndex",traceCommand_},{"draw",depthStream_.DrawCount()},{"target",slot.id},{"command",command}};
                            for(auto stage:{"vs","ps"})if(state.contains(stage)&&state[stage].is_object())label[stage]=state[stage].value("sha256",std::string());
                            colorTrace_.Queue(t.Get(),sample,eye,origin,std::move(label));}}
                        break;}
                }
            }
        }
        phases.Next(CommandPhase::NativeTail);
        if(connectedOwnedDepth_&&colorFrame_&&!delegated&&!depthDelegated&&!delegatedMaterialDepth&&!waterMask&&!shadowProducer&&!ui&&!forward){afw_native_mirror::Guard guard;nativeDepth_.Draw(c,rules_,nativePrograms_,state,command,reader,materialViews,&screenShadowPrograms_);
            if(materialViews&&!nativeDepth_.Failed())nativeMaterials_.Commit();}
        }catch(const std::exception& error){
            // The native census records commands after the trial returns.
            // Preserve the failing command too, instead of losing its inputs.
            stream_<<JSON({{"event","command_failure"},{"frame",frame_},{"phase",phase_},
                {"reason",error.what()},{"state",state},{"command",command},
                {"previousEyeConstants",previousEyeConstants_.Report()},
                {"depthStream",depthStream_.Report()},{"nativeDepth",nativeDepth_.Report()},
                {"queryState",afw_native_mirror::QueryGuard::Describe(afw_native_mirror::QueryGuard::Inspect(c))},{"materialOwner",nativeMaterials_.Report()},
                {"waterMaskOwner",nativeWaterMasks_.Report()},{"uiOwner",nativeUI_.Report()},{"forwardOwner",nativeForward_.Report()}}).dump()<<'\n';stream_.flush();throw;
        }
    }
private:
    void CompareColorSequence(ID3D11DeviceContext* c,const char* boundary,const JSON& command){
        if(!colorFrame_||colorCompared_)return;colorCompared_=true;afw_native_mirror::Guard guard;
        uint64_t needed=0;for(UINT target:colorTargets_)needed+=uint64_t(rules_.width)*rules_.height*2*
            afw_native_mirror::ImageComparison::Bytes(rules_.keys.at({0,target}));
        const bool withinBudget=SpendFrameReadback(needed);
        stream_<<JSON({{"event","color_sequence"},{"frame",frame_},{"phase",phase_},{"boundary",boundary},
            {"command",command},{"depthStream",depthStream_.Report()},{"readbackBudgetAvailable",withinBudget},
            {"results",withinBudget?depthStream_.CompareColors(c):JSON::array()},
            {"performanceMeasured",false},{"connectedFrame",false}}).dump()<<'\n';stream_.flush();
    }
    void SelectCommand(ID3D11DeviceContext* c,const JSON& state,const JSON& command,const UploadReader& reader){
        // The selected-eye suite uses whole-stage controls. Legacy per-draw
        // stereo probes must not add a second private camera behind its back.
        if(rules_.eyes.Size()!=2)return;
        // Metadata/depth may be observed in an earlier menu. Do not spend the
        // requested world's material samples there; retain identical kernels.
        if(comparisonPhase_&&phase_!=comparisonPhase_)return;
        if(issued_>=(minimumSamples_?32u:12u)||total_>=(minimumSamples_?64u:24u)||state.at("kind")!="raster")return;
        if(!state.at("vs").is_object()||!state.at("ps").is_object())return;
        const auto v=state.at("vs").at("sha256").get<std::string>(),p=state.at("ps").at("sha256").get<std::string>(),key=v+p;
        // Normally one attempt per material/frame; the bounded visibility
        // sampler may advance over small draws before a full comparison.
        if(!cases_.contains(key)||done_.contains(key)||attemptedThisFrame_.contains(key))return;
        if(command.value("instances",0u)<2)return;
        // Move past the previous occluded occurrence on a later frame. Merely
        // resampling the first object every frame would often test the same
        // invisible geometry three times. This changes sampling only.
        const unsigned occurrence=occurrence_[key]++;
        if(occurrence<resumeOccurrence_[key])return;
        if(nativeMaterialSoleWriter_&&nativeGeometryDepthOwner_&&colorFrame_){
            FlushNativeMaterials(c);++materialSnapshotRequests_;
        }
        afw_native_mirror::Guard guard;auto draw=std::make_unique<Draw>();
        const bool variantComparison=!comparisonPrograms_.empty();
        if(!draw->Issue(c,rules_,slots_,programs_.at(v),programs_.at(p),state,command,reader,++generation_,8ull*1024*1024*1024-bytes_,
            !compareNativeDepth_&&(variantComparison||connectedRasterPhase_)?&depthStream_:nullptr,minimumSamples_!=0,comparisonColors_)){
            ++skipped_[draw->failure];
            // Query-dependent draws can be retried later; structural failures
            // are emitted once and never fall through to native stereo code.
            if(draw->failure!="query_active_or_unknown"&&draw->failure!="unqualified_output"&&draw->failure!="no_image_writes"){
                done_.insert(key);stream_<<JSON({{"event","rejected"},{"family",cases_.at(key)},{"vs",v},{"ps",p},{"reason",draw->failure},{"frame",frame_},{"phase",phase_},{"state",state},{"command",command}}).dump()<<'\n';stream_.flush();}
            return;
        }
        ++issued_;++total_;++attempts_[key];done_.insert(key);attemptedThisFrame_.insert(key);bytes_+=draw->ReadbackBytes();
        resumeOccurrence_[key]=occurrence+strides_.at(key);
        label_={{"frame",frame_},{"phase",phase_},{"family",cases_.at(key)},{"vs",v},{"ps",p},{"command",command},
            {"comparisonMode",comparisonNativeDepth_?"native_raster_stores_vs_translated_raster_native_depth":compareNativeDepth_?"native_and_compact_depth":connectedRasterPhase_?"connected_raster_phase_vs_native":variantComparison?"shader_variants_same_compact_depth":"native_crop_vs_compact_depth"},
            {"occurrence",occurrence},
            {"pipeline",draw->pipeline},
            {"nativeInstances",command.at("instances")},{"compactInstances",command.at("instances").get<UINT>()/2}};
        if(connectedDepth_)label_["depthStream"]=depthStream_.Report();
        if(connectedDepth_&&(!connectedRasterPhase_||variantComparison||compareNativeDepth_)){
            auto linked=std::make_unique<Draw>();
            const auto& candidateVS=comparisonPrograms_.contains(v)?comparisonPrograms_.at(v):programs_.at(v);
            const auto& candidatePS=comparisonPrograms_.contains(p)?comparisonPrograms_.at(p):programs_.at(p);
            label_["candidateRasterPhase"]=candidatePS.probeRasterPhase;
            if(!candidatePS.nativeStores[0].empty())label_["candidateOutputState"]=NativeStore::OutputState(c);
            if(linked->Issue(c,rules_,slots_,candidateVS,candidatePS,state,command,reader,++generation_,8ull*1024*1024*1024-bytes_,comparisonNativeDepth_?nullptr:&depthStream_,minimumSamples_!=0,comparisonColors_,nativeCoordinateDepth_?&nativeDepth_:nullptr)){
                label_["comparisonPipeline"]=linked->pipeline;
                bytes_+=linked->ReadbackBytes();pendingConnected_=std::move(linked);
            }else label_["connectedFailure"]=linked->failure;
        }
        if(captureSceneVertices_&&vertexCaptured_.insert(key).second){
            label_["vertexCapture"]=VertexCapture::Run(c,programs_.at(v),command,++generation_,
                vertexCaptureDirectory_/(std::to_string(frame_)+"-"+v.substr(0,12)+"-"+p.substr(0,12)));
        }
        pending_=std::move(draw);
    }
};
inline Trial trial;
}
