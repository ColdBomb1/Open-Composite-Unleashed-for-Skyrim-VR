#pragma once
#include "AFWLateColorIdentity.h"
#include "AFWUIShaderCapture.h"
#include "AFWDirectStereoPost.h"
#include "AFWEngineEyeShader.h"
#include "AFWFinishedEyeGeometry.h"
#include "AFWFinishedEyePipelineState.h"
// Experimental engine draw expansion control. No camera/global eye-index edits.
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <MinHook.h>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <cstdint>
#include "AFWDeferredEye.h"
#include "AFWBurleyEye.h"
#include "AFWVolumetricBlur.h"
#include "AFWShadowEye.h"
#include <intrin.h>
#include "AFWComputeCatalog.h"
#include "AFWRenderDetail.h"
#include "AFWDrawDetail.h"
#include "AFWTransferObserver.h"
#include "AFWColorClearObserver.h"
#include "AFWDepthClearObserver.h"
#include "AFWFinalColorHooks.h"
#include "AFWFinishedEyePost.h"
#include "AFWPendingTone.h"
#include "AFWPostOperationGuard.h"
#include "AFWPostAuditTimer.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeTiming.h"
#include "AFWBatchSchedule.h"
#include "AFWSceneEye.h"
#include "AFWSceneBindings.h"
#include "AFWFrameScope.h"
#include "AFWEarlyDepthAudit.h"
#include "AFWDepthEye.h"
#include "AFWVegetationEye.h"
#include "AFWWorldWorkAudit.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRuntimeProfile.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWTrialGpuTimer.h"
#include "AFWComputeReadObserver.h"
#include "AFWDrawObserver.h"
#include "AFWNativeExecutionCapture.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRenderIsolation.h"

#include "AFWEngineEyeScope.h"

namespace afw_engine {
class Controller {
public:
    // frameOnly avoids target classification before the world has bound main RTs.
    using Query=bool(*)(bool frameOnly,ID3D11DeviceContext*& context,uint32_t& eye,uint32_t& seq);
    using ReportGpu=void(*)(bool enabled);
    using DiscoveryEpoch=uint32_t(*)();
    using TraceHooks=bool(*)(ID3D11DeviceContext*);
    using ComputeTargets=bool(*)(ID3D11Resource*& main,ID3D11Resource*& motion);
private:
    using Draw=void(*)(void*,void*,uint32_t,uint32_t);
    using DrawDynamic=void(*)(void*,void*,uint32_t,uint32_t,void*);
    using World=void(*)(bool);
    using PlayerView=void(*)(void*,uint32_t,bool);
    using DepthView=void(*)(bool,bool);
    using NativeLight=void(*)();
    using WaterView=void(*)(void*);
    static inline PlayerView playerView_=nullptr;
    static inline DepthView depthView_=nullptr,firstPerson_=nullptr;
    static inline World shadowMasks_=nullptr;
    static inline NativeLight lightProjection_=nullptr;
    static inline WaterView waterView_=nullptr;
    static inline bool frameProfile_=false,frameHooksReady_=false;
    static inline bool finishedDepthTagging_=false;
    static inline bool finishedPipeline_=false,finishedPost_=false;
    using FullScreen=uint32_t(*)(void*,uint32_t,uint32_t);
    static inline FullScreen fullScreen_=nullptr;
    static inline thread_local bool inFullScreen_=false;
    static inline afw_finished_post::FinalColor finishedFinal_;
    static inline bool lazyPost_=false,lazyReady_=false;
    static inline afw_finished_post::PendingTone pendingTone_;
    using FullScreenParams=uintptr_t(*)(void*,const float*);
    static inline FullScreenParams fullScreenParams_=nullptr;
    static uintptr_t UploadFullScreenParams(void* object,const float* params){
        const bool native=lazyPost_&&inFullScreen_&&reinterpret_cast<uintptr_t>(_ReturnAddress())==base_+0x132c822&&
            GetCurrentThreadId()==owner_;
        const bool uploaded=native&&object&&!*reinterpret_cast<const uint8_t*>(reinterpret_cast<uintptr_t>(object)+0x1a1);
        const auto result=fullScreenParams_(object,params);
        if(uploaded)pendingTone_.SetMap(params);
        else if(native)pendingTone_.Flush(renderContext_.Get());
        return result;
    }
    static void PostOperation(ID3D11DeviceContext* c){
        if(lazyReady_&&c==renderContext_.Get()&&GetCurrentThreadId()==owner_)pendingTone_.Flush(c);
    }
    static void PostMutation(ID3D11DeviceContext* c,ID3D11Resource* r,bool write){
        if(!lazyReady_||c!=renderContext_.Get()||GetCurrentThreadId()!=owner_)return;
        if(write)pendingTone_.BeforeWrite(c,r);else pendingTone_.Flush(c);
    }
    static bool ConsumeTone(ID3D11DeviceContext* c,void*){return pendingTone_.Consume(c);}
    static void PrepareLazyPost(){
        if(!lazyPost_)return;
        auto* c=renderContext_.Get();
        const bool ok=pendingTone_.Init(c)&&afw_finished_post::PostOperationGuard<>::Attach(c,PostMutation)&&
            afw_probe::TransferObserver::Attach(c)&&afw_probe::ColorClearObserver<>::AttachProfiler(c)&&
            afw_probe::DepthClearObserver<>::AttachProfiler(c);
        if(lazyReady_&&!ok)pendingTone_.Flush(c);
        static bool logged=false;
        if(!logged||lazyReady_!=ok)SKSE::log::info("AFW LazyPost V124 ready={} originalTone=1 currentFinalMap=1 GPUConstantSnapshot=1 fullFallback=1 reason={}",ok,ok?"ready":"initialization_or_operation_guard");
        logged=true;
        lazyReady_=ok;
        afw_render_detail::beforeOperation=ok?PostOperation:nullptr;
    }

    static uint32_t RenderFullScreen(void* object,uint32_t source,uint32_t target){
        const bool prior=inFullScreen_;inFullScreen_=true;
        struct Leave {bool prior;~Leave(){inFullScreen_=prior;}} leave{prior};
        return fullScreen_(object,source,target);
    }
    static inline thread_local afw_finished_pipeline::Frame finishedFrame_;
    static inline thread_local bool inPlayer_=false;
    static inline thread_local FrameScope frameScope_;
    static inline thread_local uint32_t frameTraceSeq_=0,frameTraceEpoch_=0,frameTraceVS_=0,frameTracePS_=0;
    static inline thread_local const char* frameTraceStart_="player_view";
    static inline afw_scene_depth::TrialGpuTimer frameTimer_;
    static inline bool frameTimingOwned_=false,frameTimingKeep_=false;
    static inline uint32_t frameToken_=0,frameOwnerBusyLogged_=UINT32_MAX;
    static inline bool runtime_=false,runtimeProfile_=false;
    static inline afw_runtime::Identity runtimeIdentity_;
    static inline afw_runtime::ControlFn runtimeControl_=nullptr;
    static inline afw_runtime::BindingsReadyFn bindingsReady_=nullptr;
    static inline bool runtimeBindingsReady_=false;
    static inline uint32_t runtimeBindingsWaits_=0;
    static inline std::array<uint32_t,2> runtimeFrames_{};
    static inline DWORD runtimeInstallThread_=0;
    static inline std::atomic<uint32_t> runtimeWrongThreadLogs_=0,runtimeQueryLogs_=0;
    static inline uint32_t runtimePlayerEntries_=0,runtimeBindFailures_=0;
    static bool RuntimeProfile(afw_runtime::Op op,ID3D11DeviceContext* c=nullptr,uint32_t seq=0,uint32_t eye=2){
        if(!runtime_||!runtimeProfile_)return false;
        if(!runtimeControl_)if(auto m=GetModuleHandleW(L"openvr_api.dll"))
            runtimeControl_=reinterpret_cast<afw_runtime::ControlFn>(GetProcAddress(m,afw_runtime::Export));
        return runtimeControl_&&runtimeControl_(op,c,seq,eye);
    }
    static inline thread_local bool runtimeStageSample_=false;
    static inline bool runtimeProfilerReady_=false;
    struct RuntimeStage {
        afw_runtime::Stage stage;bool active;
        explicit RuntimeStage(afw_runtime::Stage s):stage(s),active(runtimeStageSample_&&
            GetCurrentThreadId()==owner_&&RuntimeProfile(afw_runtime::Op::BeginRenderStage,nullptr,s)){}
        ~RuntimeStage(){if(active)RuntimeProfile(afw_runtime::Op::EndRenderStage,nullptr,stage);}
    };
    static bool RuntimeDetail(ID3D11DeviceContext* c,afw_runtime::Stage s,uint32_t id,bool enter){
        if(!runtimeStageSample_||!inPlayer_||GetCurrentThreadId()!=owner_||c!=renderContext_.Get())return false;
        const bool accepted=RuntimeProfile(enter?afw_runtime::Op::BeginRenderDetail:afw_runtime::Op::EndRenderDetail,nullptr,s,id);
        if(accepted&&enter)afw_post_draw::catalog.Mark(s,id);
        return accepted;
    }
    static bool RuntimeLedgerActive(ID3D11DeviceContext* c){
        return runtimeStageSample_&&inPlayer_&&GetCurrentThreadId()==owner_&&c==renderContext_.Get()&&
            RuntimeProfile(afw_runtime::Op::RenderStagesActive);
    }
    static void RuntimeFinal(ID3D11DeviceContext* c,const char* label,bool before){
        if(!runtimeStageSample_)return;
        for(size_t i=0;i<afw_probe::FinalColorHooks::StageCount;++i)
            if(!std::strcmp(label,afw_probe::FinalColorHooks::StageLabel(i))){RuntimeDetail(c,afw_runtime::GameFinal,uint32_t(i+1),before);return;}
    }
    static uint32_t RuntimeFinalMethod(){
        const auto* name=afw_probe::FinalColorHooks::ActiveStage();if(!name)return 0;
        for(uint32_t i=0;i<afw_probe::FinalColorHooks::StageCount;++i)if(!std::strcmp(name,afw_probe::FinalColorHooks::StageLabel(i)))return i+1;
        return 0;
    }
    static void RuntimeCatalog(){if(RuntimeProfile(afw_runtime::Op::ReportReady))EmitCatalog();}
    static void EmitCatalog(){
        afw_compute_catalog::catalog.Prepare([](const afw_compute_catalog::Info& info){
            SKSE::log::info("AFW RenderCatalog V79 id={} bytes={} hash={} label={} name={} groups={},{},{} bindings={}",
                info.id,info.bytes,info.fingerprint,info.label,info.objectName,info.x,info.y,info.z,info.bindings);
        });
        static bool emitted=false;if(emitted)return;emitted=true;
        // Join every graphics output resource to the existing copy/compute IDs
        // BEFORE emitting that resource catalog. Zero means non-resource.
        afw_draw_detail::catalog.Emit([](uint32_t,const afw_draw_detail::Catalog::Object& o){
            Ptr<ID3D11Resource> resource;if(SUCCEEDED(o.object.As(&resource)))afw_copy_ledger::catalog.ResourceId(resource.Get());
        },[](uint32_t,const auto&){});
        for(uint32_t i=0;i<afw_probe::FinalColorHooks::StageCount;++i)
            SKSE::log::info("AFW PostMethod V85 id={} name={}",i+1,afw_probe::FinalColorHooks::StageLabel(i));
        afw_copy_ledger::catalog.Emit([](const afw_copy_ledger::Resource& r){
            SKSE::log::info("AFW CopyResource V81 id={} dimension={} width={} height={} depth={} format={} mips={} array={} samples={} bind={} usage={} misc={} cpu={} name={}",
                r.id,r.dimension,r.width,r.height,r.depth,r.format,r.mips,r.array,r.samples,r.bind,r.usage,r.misc,r.cpu,r.name[0]?r.name.data():"unnamed");
        },[](const afw_copy_ledger::Copy& c,const auto& site){
            auto module=site.module;for(auto& ch:module)if(ch==' '||ch=='\t'||ch=='=')ch='_';
            SKSE::log::info("AFW CopyCall V81 id={} kind={} src={} dst={} srcSub={} dstSub={} offset={},{},{} hasBox={} box={},{},{},{},{},{} module={} rva={} flags={} observed={}",
                c.id,c.kind,c.src,c.dst,c.srcSub,c.dstSub,c.x,c.y,c.z,c.hasBox,c.box.left,c.box.top,c.box.front,c.box.right,c.box.bottom,c.box.back,
                module[0]?module.data():"unresolved",site.rva,site.flags,c.observed);
        },[](const afw_copy_ledger::Binding& b){
            SKSE::log::info("AFW CopyBinding V81 shader={} kind={} slot={} resource={} format={} dimension={} range={},{},{},{},{},{}",
                b.shader,b.kind,b.slot,b.resource,b.format,b.dimension,b.range[0],b.range[1],b.range[2],b.range[3],b.range[4],b.range[5]);
        });
        afw_draw_detail::catalog.Emit([](uint32_t id,const afw_draw_detail::Catalog::Object& o){
            std::array<char,1024> raw{};UINT bytes=UINT(raw.size()-1);
            if(FAILED(o.object->GetPrivateData(afw_compute_catalog::DebugName,&bytes,raw.data())))raw[0]=0;
            D3D11_TEXTURE2D_DESC desc{};Ptr<ID3D11Texture2D> texture;
            if(SUCCEEDED(o.object.As(&texture)))texture->GetDesc(&desc);
            const auto fingerprint=ReadDepthShader(o.object.Get());
            Ptr<ID3D11Resource> resource;uint32_t resourceId=0;
            if(SUCCEEDED(o.object.As(&resource)))resourceId=afw_copy_ledger::catalog.ResourceId(resource.Get());
            SKSE::log::info("AFW DrawIdentity V85 id={} hash={} bytes={} resource={}",id,fingerprint.hash,fingerprint.bytes,resourceId);
            SKSE::log::info("AFW DrawObject V84 id={} kind={} name={} width={} height={} format={} bind={}",
                id,o.kind,afw_compute_catalog::Catalog::Token(raw.data()),desc.Width,desc.Height,uint32_t(desc.Format),desc.BindFlags);
        },[](uint32_t id,const afw_draw_detail::Catalog::Draw& d){
            SKSE::log::info("AFW DrawCall V84 id={} kind={} vs={} ps={} gs={} rt={} ds={} observed={} elements={} instances={} indirect={}",
                id,d.key.kind,d.key.objects[0],d.key.objects[1],d.key.objects[2],d.key.objects[3],d.key.objects[4],d.calls,d.elements,d.instances,d.indirect);
        });
        SKSE::log::info("AFW DrawLedger V84 objects={} draws={} events={} failures={} complete=1",
            afw_draw_detail::catalog.Objects(),afw_draw_detail::catalog.Draws(),afw_draw_detail::catalog.Events(),afw_draw_detail::catalog.Failures());
        afw_post_draw::EmitReport([](auto format,const auto&... args){SKSE::log::info(fmt::runtime(format),args...);});
        const auto& ledger=afw_copy_ledger::catalog;
        SKSE::log::info("AFW CopyLedger V81 resources={} copies={} bindings={} failures={} copyEvents={} computeEvents={} complete=1",
            ledger.Resources(),ledger.Copies(),ledger.Bindings(),ledger.Failures(),ledger.CopyEvents(),ledger.ComputeEvents());
    }
    static inline thread_local uint32_t runtimeComputeId_=0;
    static inline thread_local afw_runtime::Stage runtimeComputeStage_=afw_runtime::Count;
    static void RuntimeComputeBefore(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&){
        if(!runtimeStageSample_||!inPlayer_||GetCurrentThreadId()!=owner_||c!=renderContext_.Get())return;
        Ptr<ID3D11ComputeShader> shader;UINT classes=0;c->CSGetShader(&shader,nullptr,&classes);
        // Dynamically linked or untagged shaders keep explicit unknown ID zero.
        const auto stage=afw_deferred::Supports(shader.Get())?afw_runtime::GameDeferred:
            afw_burley::Supports(shader.Get())?afw_runtime::GameBurley:
            afw_shadow::ShaderEye(shader.Get())<2?afw_runtime::GameShadowRaymarch:afw_runtime::GameOtherCompute;
        runtimeComputeId_=classes?0:afw_compute_catalog::Catalog::Read(shader.Get());
        if(afw_copy_ledger::Enabled(c))afw_copy_ledger::catalog.ComputeBindings(c,runtimeComputeId_);
        if(RuntimeDetail(c,stage,runtimeComputeId_,true))runtimeComputeStage_=stage;
    }
    static void RuntimeComputeAfter(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){
        if(runtimeComputeStage_==afw_runtime::Count)return;
        RuntimeProfile(afw_runtime::Op::EndRenderDetail,nullptr,runtimeComputeStage_,runtimeComputeId_);
        runtimeComputeStage_=afw_runtime::Count;
    }
    static inline bool postAuditRequested_=false,postAuditHooksReady_=false,postAuditEmitted_=false;
    static inline afw_post_audit::QueryFn postAuditQuery_=nullptr;
    static inline afw_post_audit::Timer postAuditTimer_;
    static inline uint32_t postAuditFrames_=0,postAuditResults_=0,postAuditFailures_=0;
    static inline thread_local uint32_t postAuditComputeId_=0,postAuditComputeStage_=afw_runtime::Count;
    static inline thread_local bool postAuditActive_=false;
    static bool PostActive(ID3D11DeviceContext* c){return postAuditActive_&&inPlayer_&&
        GetCurrentThreadId()==owner_&&c==renderContext_.Get();}
    static bool PostMark(ID3D11DeviceContext* c,afw_runtime::Stage stage,uint32_t id,bool enter){
        if(!PostActive(c))return false;
        const bool marked=postAuditTimer_.Mark(c,uint32_t(stage),id,enter);
        if(marked&&enter)afw_post_draw::catalog.Mark(stage,id);return marked;
    }
    static void PostMethod(ID3D11DeviceContext* c,const char* label,bool enter){
        if(!PostActive(c))return;
        for(uint32_t i=0;i<afw_probe::FinalColorHooks::StageCount;++i)
            if(!std::strcmp(label,afw_probe::FinalColorHooks::StageLabel(i))){PostMark(c,afw_runtime::GameFinal,i+1,enter);return;}
    }
    static void PostComputeBefore(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&){
        if(!PostActive(c))return;
        Ptr<ID3D11ComputeShader> shader;UINT classes=0;c->CSGetShader(&shader,nullptr,&classes);
        postAuditComputeId_=classes?0:afw_compute_catalog::Catalog::Read(shader.Get());
        afw_copy_ledger::catalog.ComputeBindings(c,postAuditComputeId_);
        if(PostMark(c,afw_runtime::GameOtherCompute,postAuditComputeId_,true))postAuditComputeStage_=afw_runtime::GameOtherCompute;
    }
    static void PostComputeAfter(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&){
        if(postAuditComputeStage_==afw_runtime::Count)return;
        PostMark(c,afw_runtime::Stage(postAuditComputeStage_),postAuditComputeId_,false);postAuditComputeStage_=afw_runtime::Count;
    }
    static void PreparePostAudit(){
        if(!postAuditRequested_||GetCurrentThreadId()!=owner_)return;
        if(!postAuditQuery_)if(auto m=GetModuleHandleW(L"openvr_api.dll"))
            postAuditQuery_=reinterpret_cast<afw_post_audit::QueryFn>(GetProcAddress(m,afw_post_audit::Export));
        postAuditTimer_.Poll([](const afw_post_audit::Timer::Result& r){
            ++postAuditResults_;if(!r.valid)++postAuditFailures_;
            const auto& s=r.state;
            SKSE::log::info("AFW PostFrame V123 seq={} eye={} phase={} mode={} ordinal={} valid={} disjoint={} reason={} events={} totalMs={:.6f} exclusiveMs={:.6f} unattributedMs={:.6f}",
                s.sequence,s.eye,s.phase,s.mode,s.ordinal,r.valid,r.disjoint,r.reason,r.events,r.total,r.exclusive,r.unattributed);
            for(uint32_t i=0;i<r.events;++i){const auto& e=r.keys[i];
                SKSE::log::info("AFW PostCost V123 seq={} event={} stage={} id={} parent={} inclusiveMs={:.6f} exclusiveMs={:.6f}",
                    s.sequence,i,uint32_t(e.stage),e.id,e.parent,r.inclusiveMs[i],r.exclusiveMs[i]);}
        });
        afw_post_audit::State status;
        if(postAuditQuery_&&postAuditQuery_(renderContext_.Get(),&status,false)&&status.complete){
            if(!postAuditEmitted_&&!postAuditTimer_.Open()&&!postAuditTimer_.Pending()){
                postAuditEmitted_=true;EmitCatalog();
                SKSE::log::info("AFW PostAudit V123 complete=1 frames={} results={} failures={} worldIncluded=0 policyChanges=0 ordinaryFramesInstrumented=0",
                    postAuditFrames_,postAuditResults_,postAuditFailures_);
            }return;
        }
        // Discover current public forwarding entries outside the comparison's
        // player-entry interval. No profiler owns the rendering transformation.
        const auto* c=renderContext_.Get();
        const bool ok=postAuditTimer_.Init(renderContext_.Get())&&
            afw_probe::ComputeReadObserver::AttachProfiler(renderContext_.Get(),PostComputeBefore,PostComputeAfter)&&
            afw_probe::FinalColorHooks::AttachProfiler(true,renderContext_.Get(),PostMethod)&&
            afw_probe::TransferObserver::Attach(renderContext_.Get())&&
            afw_probe::ColorClearObserver<>::AttachProfiler(renderContext_.Get())&&
            afw_probe::DepthClearObserver<>::AttachProfiler(renderContext_.Get());
        if(!postAuditHooksReady_&&ok)SKSE::log::info("AFW PostAudit V123 ready=1 boundary=world_return_to_first_submit scheduledPairs=72 shaderChanges=0 stateChanges=0 noReadback=1");
        if(!ok&&postAuditHooksReady_)++postAuditFailures_;postAuditHooksReady_=ok;
    }
    static void BeginPostAudit(){
        if(!postAuditRequested_||!postAuditHooksReady_||!inPlayer_||unexpected_||GetCurrentThreadId()!=owner_||
            !postAuditQuery_||postAuditActive_||afw_render_detail::mark||afw_draw_detail::active||afw_copy_ledger::active)return;
        afw_post_audit::State state;
        if(!postAuditQuery_(renderContext_.Get(),&state,false)||state.complete)return;
        if(!postAuditTimer_.Begin(renderContext_.Get(),state))return;
        afw_post_audit::State check;
        if(!postAuditQuery_(renderContext_.Get(),&check,true)||std::memcmp(&state,&check,sizeof(state))){
            ++postAuditFailures_;postAuditTimer_.End();return;}
        postAuditActive_=true;++postAuditFrames_;
        afw_render_detail::mark=PostMark;afw_draw_detail::active=PostActive;afw_copy_ledger::active=PostActive;
        afw_post_draw::method=RuntimeFinalMethod;afw_post_draw::catalog.BeginFrame();
        afw_post_draw::catalog.BindFrame(state.sequence,state.eye);
    }
    static bool ReadPolicy(afw_isolation::Frame& f){
        if(!runtime_)return IsolationClient::Read(f);
        ID3D11DeviceContext* c=nullptr;uint32_t seq=0,eye=2;
        if(!query_||!query_(true,c,eye,seq)||!runtimeIdentity_.Matches(seq,eye))return false;
        f.sequence=seq;f.eye=eye;f.enabled=1;f.candidate=1;return true;
    }
    static inline bool earlyRequested_=false;
    static inline bool depthRequested_=false;
    static inline std::atomic<uint32_t> depthShaders_=0;
    static inline thread_local bool inDepth_=false,sceneDepth_=false,depthCandidate_=false;
    static inline thread_local uint32_t depthPhase_=0,depthAttempt_=0,depthFamily_=0;
    struct DepthCounts {
        uint64_t scopes=0,rejected=0,qualified=0,mono=0,utility=0,trees=0,retained=0,indexed=0,instanced=0,failures=0;
        uint64_t utilityIndexWork=0,treeIndexWork=0;
        SceneEye::Counts scene{};
    };
    static inline thread_local DepthCounts depthCounts_;
    static inline thread_local uint32_t finishedDepthClosed_=0;
    static inline bool worldAuditRequested_=false;
    static inline std::atomic<uint32_t> worldShaders_{0};
    static inline thread_local bool worldAuditActive_=false;
    static inline thread_local WorldWorkAudit worldAudit_;
    static inline bool vegetationRequested_=false;
    static inline std::atomic<uint32_t> vegetationShaders_{0};
    static inline thread_local bool vegetationPolicy_=false;
    static inline thread_local uint32_t vegetationFamily_=0,leaseSlot_=7;
    struct VegetationCounts {uint64_t draws=0,mono=0,indexWork=0,indexed=0,instanced=0,failures=0;};
    static inline thread_local std::array<VegetationCounts,2> vegetationCounts_;

    static inline thread_local bool earlyActive_=false,earlySample_=false,depthAuditActive_=false;
    static inline bool earlyHooksReady_=false;
    static inline TraceHooks earlyHooks_=nullptr,sceneDrawHooks_=nullptr;
    static inline thread_local afw_isolation::EarlyEye earlyEye_;
    static inline thread_local EarlyDepthAudit earlyDepth_;
    static inline thread_local uint32_t earlyWorlds_=0,earlyDepthCalls_=0,utilityTechnique_=0,utilityFlags_=0;
    static inline std::array<std::array<std::array<uint32_t,size_t(afw_isolation::TraceStart::Count)>,2>,4> frameStartCounts_{};
    using CreateVS=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,ID3D11ClassLinkage*,ID3D11VertexShader**);
    using CreatePS=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,ID3D11ClassLinkage*,ID3D11PixelShader**);
    using CreateCS=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,ID3D11ClassLinkage*,ID3D11ComputeShader**);
    static inline CreateCS createCS_=nullptr;
    static inline ComputeTargets computeTargets_=nullptr;
    static inline afw_deferred::Router computeRouter_;
    static inline afw_burley::Router burleyRouter_;
    static inline afw_blur::FrameRouter blurFrame_;
    static inline bool blurRequested_=false,blurPolicy_=false;
    struct BlurReceipt {uint32_t sequence=0,eye=0,phase=0,attempt=0;bool sample=false,trace=false,candidate=false,enabled=false,bound=false;};
    static inline BlurReceipt blurReceipt_;
    static inline std::atomic<uint32_t> taggedBlur_=0;
    static inline afw_shadow::Router shadowRouter_;
    using ShadowEye=void(*)(const afw_shadow::EyeCall*,const char*,ID3D11ComputeShader*,uint32_t,const float*,float,float);
    static inline ShadowEye shadowEye_=nullptr;
    static inline uintptr_t shadowBase_=0;
    static inline bool shadowRequested_=false,shadowReady_=false;
    static inline std::atomic<uint32_t> taggedShadow_=0;
    static inline bool burleyRequested_=false;
    static inline bool catalogRequested_=false; // Immutable after EarlyInstall, read by shader worker threads.
    static inline std::atomic<uint32_t> taggedBurley_=0;
    static inline bool computeRequested_=false,computeReady_=false;
    static inline Draw draw_=nullptr;static inline DrawDynamic dynamic_=nullptr;static inline World world_=nullptr;
    static inline CreateVS createVS_=nullptr;static inline CreatePS createPS_=nullptr;
    using CreateBuffer=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const D3D11_BUFFER_DESC*,const D3D11_SUBRESOURCE_DATA*,ID3D11Buffer**);
    using CreateGS=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,ID3D11ClassLinkage*,ID3D11GeometryShader**);
    using CreateGSSO=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,const D3D11_SO_DECLARATION_ENTRY*,UINT,const UINT*,UINT,UINT,ID3D11ClassLinkage*,ID3D11GeometryShader**);
    using CreateHS=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,ID3D11ClassLinkage*,ID3D11HullShader**);
    using CreateDS=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,ID3D11ClassLinkage*,ID3D11DomainShader**);
    static inline CreateBuffer createBuffer_=nullptr;
    static inline CreateGS createGS_=nullptr;static inline CreateGSSO createGSSO_=nullptr;
    static inline CreateHS createHS_=nullptr;static inline CreateDS createDS_=nullptr;
    static inline decltype(&D3D11CreateDevice) createDevice_=nullptr;
    static inline decltype(&D3D11CreateDeviceAndSwapChain) createSwap_=nullptr;
    static inline std::mutex deviceMutex_;
    static inline Query query_=nullptr;
    // true observes live native gameplay; false recognizes menu/loading only.
    static inline Query finishedScene_=nullptr;
    static inline ReportGpu reportGpu_=nullptr;
    static inline DiscoveryEpoch discoveryEpoch_=nullptr;
    static inline TraceHooks traceHooks_=nullptr;
    static inline TraceHooks traceHealth_=nullptr;
    static inline TraceSampler traceSampler_,worldAuditSampler_;
    static inline bool attribution_=false,traceHooksReady_=false;
    static inline ProfileWindow attributionWindow_;
    static inline BatchSchedule batchWindow_;
    static inline bool batchRequested_=false;
    using Accumulate=void(*)(void*,uint32_t);
    using Flush=void(*)(bool);
    static inline Accumulate preScene_=nullptr,postScene_=nullptr;
    static inline Flush flush_=nullptr;
    using NativePre=void(*)();
    using NativePost=uint32_t(*)(void*,int32_t,uint32_t);
    static inline NativePre nativePre_=nullptr;
    static inline NativePost nativePost_=nullptr;
    static inline std::array<uint64_t,2> nativeRegions_{},nativeReleases_{},nativeRestored_{};
    static inline size_t sceneEntriesLogged_=0;
    static inline thread_local bool scenePaused_=false;
    static inline bool sceneRequested_=false,sceneReady_=false;
    static inline bool scenePolicy_=false;
    static inline ProfileWindow sceneCompare_;
    static inline ProfileWindow sceneCoverage_;
    static inline bool sceneCoverageRequested_=false;
    static inline uint32_t sceneCoverageLogged_=UINT32_MAX;
    static inline uint32_t sceneCompareLogged_=UINT32_MAX;
    static inline thread_local bool sceneFlushing_=false;
    static inline SceneEye scene_;
    static inline uint32_t sceneEye_=0,sceneSeq_=0;
    static inline uint64_t scenePre_=0,scenePost_=0,sceneRejected_=0;
    static inline uint64_t outsideEligible_=0,outsideMono_=0,outsideConfirmed_=0;
    static inline std::array<uint64_t,4> entrySupported_{},entryLost_{},lateSupported_{};
    static inline bool sceneAudit_=false;
    static inline thread_local bool helperQualifiedReceipt_=false;
    static inline uint32_t geometryRequested_=0,geometryMask_=0,batchLogged_=UINT32_MAX;
    struct FamilyCounts {uint64_t eligible=0,mono=0,confirmed=0;};
    static inline std::array<FamilyCounts,3> familyCounts_;
    static inline uint32_t issuingFamily_=0;
    static inline uint32_t attributionLogged_=UINT32_MAX;
    static inline thread_local uint32_t utilityDepth_=0;
    static inline bool configured_=false,profile_=false,installed_=false,candidate_=true;
    static inline uintptr_t base_=0;static inline afw_runtime::RenderThreadOwner owner_;
    static inline thread_local bool inWorld_=false,inHelper_=false;
    static inline thread_local bool receiptSeen_=false;
    static inline Ptr<ID3D11Device> device_;
    static inline Ptr<ID3D11DeviceContext> renderContext_;
    static inline std::array<Ptr<ID3D11Buffer>,2> constants_;
    static inline WorldTimer timer_;
    static inline uint64_t eligible_=0,mono_=0,totalEligible_=0,totalMono_=0;
    static inline uint64_t confirmedMono_=0,unexpected_=0;
    static inline uint64_t totalConfirmedMono_=0;
    static inline uint32_t frames_=0,worldCalls_=0;
    static inline uint32_t loggedPhase_=UINT32_MAX;
    static inline ProfileWindow window_;
    static inline uint64_t worldHelpers_=0;
    static inline std::atomic<uint32_t> taggedVS_=0,taggedPS_=0;
    static inline std::atomic<uint32_t> taggedCS_=0;
    static std::string ScopeLabel(){
        std::string label=sceneRequested_?"Native_scene_state":"Lighting_indexed";
        if(computeRequested_)label+="_plus_DeferredComposite";
        if(burleyRequested_)label+="_plus_Burley";
        if(shadowRequested_)label+="_plus_ShadowRaymarch";
        if(geometryRequested_)label+="_plus_Effect_Water_Sky";
        return label;
    }
    static uint32_t Epoch(){return (discoveryEpoch_?discoveryEpoch_():0)+taggedCS_.load()+taggedBurley_.load()+taggedShadow_.load()+taggedBlur_.load()+depthShaders_.load()+vegetationShaders_.load()+worldShaders_.load()+uint32_t(SceneBindings::Entries());}
    static void Shadow(const afw_shadow::EyeCall* call,const char* name,ID3D11ComputeShader* shader,
        uint32_t sourceEye,const float* projection,float inverseX,float inverseY){
        const auto site=reinterpret_cast<uintptr_t>(_ReturnAddress())-shadowBase_;
        // Only the two audited Prepass calls: its white clear has already run.
        // Other callers (including standalone DrawShadows) remain native.
        if(!runtime_&&shadowReady_&&computeReady_&&inWorld_&&GetCurrentThreadId()==owner_&&
            (site==0x34e8d0||site==0x34e9d7)){
            ID3D11DeviceContext* context=nullptr;uint32_t eye=0,seq=0;afw_isolation::Frame frame;
            ID3D11Resource* main=nullptr;ID3D11Resource* motion=nullptr;
            if(query_(true,context,eye,seq)&&ReadPolicy(frame)&&frame.sequence==seq&&frame.eye==eye&&
                bool(frame.candidate)==candidate_&&computeTargets_(main,motion)&&
                shadowRouter_.Skip(call,shader,sourceEye,inverseX,inverseY,context,main,eye,candidate_,shadowBase_+0x5ccce8))return;
        }
        shadowEye_(call,name,shader,sourceEye,projection,inverseX,inverseY);
    }
    static bool ComputeBefore(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&,UINT& x,UINT& y,UINT& z){
        if(!computeReady_||GetCurrentThreadId()!=owner_||!computeTargets_)return false;
        if(!inWorld_&&(!blurRequested_||afw_blur::BoundAxis(c)>1))return false;
        ID3D11DeviceContext* current=nullptr;uint32_t eye=0,seq=0;
        afw_isolation::Frame frame;
        const bool valid=query_(true,current,eye,seq)&&current==c&&ReadPolicy(frame)&&
            frame.sequence==seq&&frame.eye==eye&&!unexpected_;
        ID3D11Resource* main=nullptr;ID3D11Resource* motion=nullptr;
        const bool targets=valid&&computeTargets_(main,motion);
        // Isolation omitted ALL partner-eye color. Actual AFW retains native
        // player materials there, so these lighting passes must shade them.
        // Keep full lighting until its current-frame ownership mask can qualify
        // partner pixels. The full-output blur below needs no such exception.
        if((!runtime_||finishedPipeline_)&&inWorld_&&valid&&targets&&bool(frame.candidate)==candidate_){
            if(computeRouter_.Begin(c,x,y,z,eye,candidate_,main,motion))return true;
            if(burleyRequested_&&burleyRouter_.Begin(c,x,y,z,eye,candidate_,main))return true;
        }
        return blurRequested_&&blurFrame_.Begin(c,x,y,z,main,valid&&targets,seq,eye,bool(frame.candidate),inWorld_);
    }
    static void ComputeAfter(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){computeRouter_.End();burleyRouter_.End();blurFrame_.End();}
    static void EndBlurPlayer(){
        const bool restored=!blurFrame_.router.Open();
        blurFrame_.EndPlayer();
        // Buffered until the native player view returns, never inside Dispatch
        // or its fine GPU timing interval. Metadata was frozen at world entry.
        const auto& r=blurReceipt_;
        if(r.sample)for(uint32_t axis=0;axis<2;++axis){
            const auto& b=blurFrame_.router.counts[axis];const auto& o=blurFrame_.observations[axis];
            SKSE::log::info("AFW Blur sample seq={} eye={} phase={} attempt={} trace={} candidate={} enabled={} axis={} tagged={} seen={} qualified={} replaced={} rejected={} width={} height={} pixels={} nativeGroups={} issuedGroups={} restored={} bound={} observed={} world={} afterWorld={} beforeWorld={} identityRejected={} outsidePlayer={} closed={}",
                r.sequence,r.eye,r.phase,r.attempt,r.trace,r.candidate,r.enabled,axis,taggedBlur_.load(),b.seen,b.qualified,b.replaced,b.rejected,b.width,b.height,b.pixels,b.nativeGroups,b.issuedGroups,restored,r.bound,o.observed,o.world,o.afterWorld,o.beforeWorld,o.identityRejected,blurFrame_.outsidePlayer[axis],!blurFrame_.Bound());
            SKSE::log::info("AFW Blur resources seq={} eye={} phase={} attempt={} trace={} axis={} reason={} cbBytes={} groupsX={} groupsY={} groupsZ={} width={} height={} mainWidth={} mainHeight={}",
                r.sequence,r.eye,r.phase,r.attempt,r.trace,axis,uint32_t(b.reason),b.cbBytes,b.x,b.y,b.z,b.width,b.height,b.mainWidth,b.mainHeight);
        }
        blurReceipt_={};
    }
    static bool Hook(void* target,void* thunk,void** original) {
        if(MH_CreateHook(target,thunk,original)!=MH_OK)return false;
        if(MH_EnableHook(target)==MH_OK)return true;
        MH_RemoveHook(target);*original=nullptr;return false;
    }
    static HRESULT STDMETHODCALLTYPE MakeVS(ID3D11Device* d,const void* p,SIZE_T n,ID3D11ClassLinkage* l,ID3D11VertexShader** out) {
        auto hr=createVS_(d,p,n,l,out);
        if(afw_direct::Requested()){if(SUCCEEDED(hr)&&out&&*out)afw_ui_capture::Shader(*out,p,n);return hr;}
        if(afw_native_execution::capture.Requested()){
            if(SUCCEEDED(hr)&&out&&*out)afw_native_execution::capture.Shader(*out,p,n,0);return hr;
        }
        if(SUCCEEDED(hr)&&out&&*out)afw_ui_capture::Shader(*out,p,n);
        if(SUCCEEDED(hr)&&out&&*out){afw_late_color::TagVertex(*out,p,n);TagShader(*out,p,n);if(earlyRequested_||worldAuditRequested_||catalogRequested_){TagDepthShader(*out,p,n);if(worldAuditRequested_)++worldShaders_;}if((depthRequested_||finishedDepthTagging_)&&TagDepthEye(*out,p,n))++depthShaders_;if(vegetationRequested_&&TagVegetationEye(*out,p,n))++vegetationShaders_;if(Supports(*out))++taggedVS_;}return hr;
    }
    static HRESULT STDMETHODCALLTYPE MakeBuffer(ID3D11Device* d,const D3D11_BUFFER_DESC* desc,const D3D11_SUBRESOURCE_DATA* initial,ID3D11Buffer** out){
        const auto hr=createBuffer_(d,desc,initial,out);if(SUCCEEDED(hr)&&out&&*out){
            afw_resource_creation::Buffer(*out,desc,initial!=nullptr);
            afw_native_execution::capture.InitialBuffer(*out,initial);
        }return hr;
    }
    static HRESULT STDMETHODCALLTYPE MakeGS(ID3D11Device* d,const void* p,SIZE_T n,ID3D11ClassLinkage* l,ID3D11GeometryShader** out){
        const auto hr=createGS_(d,p,n,l,out);if(SUCCEEDED(hr)&&out&&*out)afw_native_execution::capture.Shader(*out,p,n,3);return hr;
    }
    static HRESULT STDMETHODCALLTYPE MakeGSSO(ID3D11Device* d,const void* p,SIZE_T n,const D3D11_SO_DECLARATION_ENTRY* entries,UINT count,const UINT* strides,UINT strideCount,UINT rasterStream,ID3D11ClassLinkage* l,ID3D11GeometryShader** out){
        const auto hr=createGSSO_(d,p,n,entries,count,strides,strideCount,rasterStream,l,out);if(SUCCEEDED(hr)&&out&&*out)afw_native_execution::capture.Shader(*out,p,n,3);return hr;
    }
    static HRESULT STDMETHODCALLTYPE MakeHS(ID3D11Device* d,const void* p,SIZE_T n,ID3D11ClassLinkage* l,ID3D11HullShader** out){
        const auto hr=createHS_(d,p,n,l,out);if(SUCCEEDED(hr)&&out&&*out)afw_native_execution::capture.Shader(*out,p,n,4);return hr;
    }
    static HRESULT STDMETHODCALLTYPE MakeDS(ID3D11Device* d,const void* p,SIZE_T n,ID3D11ClassLinkage* l,ID3D11DomainShader** out){
        const auto hr=createDS_(d,p,n,l,out);if(SUCCEEDED(hr)&&out&&*out)afw_native_execution::capture.Shader(*out,p,n,5);return hr;
    }
    static HRESULT STDMETHODCALLTYPE MakePS(ID3D11Device* d,const void* p,SIZE_T n,ID3D11ClassLinkage* l,ID3D11PixelShader** out) {
        auto hr=createPS_(d,p,n,l,out);
        if(afw_direct::Requested()){if(SUCCEEDED(hr)&&out&&*out)afw_direct_post::NotePixel(*out,p,n);return hr;}
        if(afw_native_execution::capture.Requested()){
            if(SUCCEEDED(hr)&&out&&*out)afw_native_execution::capture.Shader(*out,p,n,1);return hr;
        }
        if(SUCCEEDED(hr)&&out&&*out)afw_ui_capture::Shader(*out,p,n);
        if(SUCCEEDED(hr)&&out&&*out){afw_late_color::Tag(*out,p,n);TagShader(*out,p,n);if(catalogRequested_)afw_post_draw::TagUsage(*out,p,n);if(earlyRequested_||worldAuditRequested_||catalogRequested_){TagDepthShader(*out,p,n);if(worldAuditRequested_)++worldShaders_;}if((depthRequested_||finishedDepthTagging_)&&TagDepthEye(*out,p,n))++depthShaders_;if(vegetationRequested_&&TagVegetationEye(*out,p,n))++vegetationShaders_;if(Supports(*out))++taggedPS_;}return hr;
    }
    static HRESULT STDMETHODCALLTYPE MakeCS(ID3D11Device* d,const void* p,SIZE_T n,ID3D11ClassLinkage* l,ID3D11ComputeShader** out) {
        auto hr=createCS_(d,p,n,l,out);
        if(afw_direct::Requested()){
            if(SUCCEEDED(hr)&&out&&*out){
                afw_ui_capture::Shader(*out,p,n);
                if(!l)afw_blur::Tag(d,*out,p,n,createCS_,[](ID3D11ComputeShader*,const void*,size_t,uint32_t){});
            }return hr;
        }
        if(afw_native_execution::capture.Requested()){
            if(SUCCEEDED(hr)&&out&&*out)afw_native_execution::capture.Shader(*out,p,n,2);return hr;
        }
        if(SUCCEEDED(hr)&&out&&*out&&!l&&blurRequested_&&afw_blur::Tag(d,*out,p,n,createCS_,
            [](ID3D11ComputeShader* s,const void* code,size_t size,uint32_t axis){
                if(catalogRequested_)afw_compute_catalog::catalog.Capture(s,code,size,axis?"tiled_vl_blur_v":"tiled_vl_blur_h");
            }))++taggedBlur_;
        if(SUCCEEDED(hr)&&out&&*out&&afw_deferred::TagShader(*out,p,n))++taggedCS_;
        if(SUCCEEDED(hr)&&out&&*out&&(burleyRequested_||(runtime_&&runtimeProfile_))&&afw_burley::TagShader(*out,p,n))++taggedBurley_;
        if(SUCCEEDED(hr)&&out&&*out&&(shadowRequested_||(runtime_&&runtimeProfile_))&&afw_shadow::TagShader(*out,p,n))++taggedShadow_;
        if(SUCCEEDED(hr)&&out&&*out&&catalogRequested_)try{
            afw_compute_catalog::catalog.Capture(*out,p,n,afw_burley::Supports(*out)?"burley_sss":
                afw_deferred::Supports(*out)?"deferred_composite":afw_shadow::ShaderEye(*out)<2?"shadow_raymarch":"unclassified");
        }catch(...){/* A failed diagnostic capture remains explicitly unknown. */}
        return hr;
    }
    static HRESULT WINAPI Device(IDXGIAdapter* a,D3D_DRIVER_TYPE t,HMODULE m,UINT flags,const D3D_FEATURE_LEVEL* levels,UINT count,UINT sdk,ID3D11Device** d,D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** c) {
        auto hr=createDevice_(a,t,m,flags,levels,count,sdk,d,level,c);
        if(SUCCEEDED(hr)&&d&&*d&&(afw_direct::Requested()||afw_native_mirror::replay.Requested()||afw_compact_trial::trial.Requested())){
            Ptr<ID3D11DeviceContext> context;(*d)->GetImmediateContext(&context);afw_native_mirror::QueryGuard::AttachEarly(context.Get());}
        if(SUCCEEDED(hr)&&d&&*d)AttachDevice(*d);return hr;
    }
    static HRESULT WINAPI Swap(IDXGIAdapter* a,D3D_DRIVER_TYPE t,HMODULE m,UINT flags,const D3D_FEATURE_LEVEL* levels,UINT count,UINT sdk,const DXGI_SWAP_CHAIN_DESC* desc,IDXGISwapChain** swap,ID3D11Device** d,D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** c) {
        auto hr=createSwap_(a,t,m,flags,levels,count,sdk,desc,swap,d,level,c);
        if(SUCCEEDED(hr)&&d&&*d&&(afw_direct::Requested()||afw_native_mirror::replay.Requested()||afw_compact_trial::trial.Requested())){
            Ptr<ID3D11DeviceContext> context;(*d)->GetImmediateContext(&context);afw_native_mirror::QueryGuard::AttachEarly(context.Get());}
        if(SUCCEEDED(hr)&&d&&*d)AttachDevice(*d);return hr;
    }
    static bool Ready(void* renderer,ID3D11DeviceContext*& context,uint32_t& eye) {
        if(!installed_||unexpected_||!inWorld_||inHelper_||GetCurrentThreadId()!=owner_||!query_||
            reinterpret_cast<uintptr_t>(renderer)!=base_+0x3181700 || !*reinterpret_cast<bool*>(base_+0x3181708))return false;
        uint32_t seq=0;
        if(!query_(false,context,eye,seq)||eye>1)return false;
        if(renderContext_ && renderContext_.Get()!=context)return false;
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11GeometryShader> gs;
        context->VSGetShader(&vs,nullptr,nullptr);context->PSGetShader(&ps,nullptr,nullptr);context->GSGetShader(&gs,nullptr,nullptr);
        uint32_t family=0,pixelFamily=0;
        if(gs||!ReadShaderFamily(vs.Get(),family)||!ReadShaderFamily(ps.Get(),pixelFamily)||family!=pixelFamily)return false;
        if(family){
            // Count potential coverage even in control arms. Never promote
            // ordinary or cross-family shader pairs into the mono draw path.
            auto& counts=familyCounts_[family==1?0:family==2?1:2];++counts.eligible;
            if(!(geometryMask_&family))return false;
        }
        if(!device_) {
            renderContext_=context;
            context->GetDevice(&device_);
            for(uint32_t i=0;i<2;++i) {
                Constants value;value.eye=i;
                D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(value);desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA data{&value,0,0};
                if(FAILED(device_->CreateBuffer(&desc,&data,&constants_[i])))return false;
            }
        }
        if(!constants_[0]||!constants_[1])return false;
        ++eligible_;++totalEligible_;
        issuingFamily_=candidate_?family:0;
        return candidate_;
    }
    static bool EnsureSceneConstants(ID3D11DeviceContext* context) {
        if(renderContext_&&renderContext_.Get()!=context)return false;
        if(!device_){renderContext_=context;context->GetDevice(&device_);}
        for(uint32_t i=0;i<2;++i)if(!constants_[i]){
            Constants value;value.eye=i;
            D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(value);desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA data{&value,0,0};
            if(FAILED(device_->CreateBuffer(&desc,&data,&constants_[i])))return false;
        }
        return true;
    }
    static bool ScenePair(ID3D11DeviceContext* c,Ptr<ID3D11VertexShader>& vs,Ptr<ID3D11PixelShader>& ps) {
        Ptr<ID3D11GeometryShader> gs;
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);
        uint32_t vf=0,pf=0;
        return !gs&&ReadShaderFamily(vs.Get(),vf)&&ReadShaderFamily(ps.Get(),pf)&&vf==pf&&(!vf||(geometryMask_&vf));
    }
    static bool LeasePair(ID3D11DeviceContext* c,Ptr<ID3D11VertexShader>& vs,Ptr<ID3D11PixelShader>& ps){
        leaseSlot_=7;vegetationFamily_=0;
        if(sceneDepth_)return (finishedPipeline_?afw_probe::finishedEyeGeometry.RegisteredDepthTarget(c):DepthEyeTarget(c))&&DepthEyePair(c,vs,ps,depthFamily_);
        if(ScenePair(c,vs,ps))return true;
        Ptr<ID3D11GeometryShader> gs;c->GSGetShader(&gs,nullptr,nullptr);
        if(vegetationRequested_&&!gs&&VegetationEyePair(c,vs.Get(),ps.Get(),vegetationFamily_)){
            leaseSlot_=9;return true;
        }
        return false;
    }
    static void SuspendScene(ID3D11DeviceContext* c,bool compute) {
        if(GetCurrentThreadId()!=owner_||!scene_.Mono()||c!=renderContext_.Get())return;
        // An unexpected dispatch from inside the CS graphics-state callback
        // must not execute with leased stereo constants. Release before it;
        // the original update is reentrant only after ownership is revoked.
        if(sceneFlushing_&&!compute)return;
        const bool previous=sceneFlushing_;
        sceneFlushing_=true;
        if(compute)scene_.BeforeCompute();else scene_.Release();
        flush_(compute);sceneFlushing_=previous;
    }
    static void SceneCompute(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&){PostOperation(c);SuspendScene(c,true);}
    static void SceneBinding(ID3D11DeviceContext* c){SuspendScene(c,false);}
    static void DiscoverWorldDraws(){
        if(worldAuditActive_&&(!sceneDrawHooks_||!sceneDrawHooks_(renderContext_.Get())))++worldAudit_.overflow;
    }
    static void SceneFlush(bool compute) {
        // Also discover native retained draw entries after their IA/state flush,
        // outside a selected-eye lease. Diagnostic failure invalidates the census.
        struct AuditEntries {bool enabled;~AuditEntries(){if(enabled)DiscoverWorldDraws();}} audit{worldAuditActive_&&!compute&&GetCurrentThreadId()==owner_};
        if(GetCurrentThreadId()!=owner_||!scene_.Active()||sceneFlushing_||scenePaused_){flush_(compute);return;}
        sceneFlushing_=true;
        struct Exit {~Exit(){sceneFlushing_=false;}} exit;
        if(compute)scene_.BeforeCompute();
        flush_(compute); // Preserve native AND installed Community Shaders state updates.
        if(compute)return;
        ID3D11DeviceContext* context=nullptr;uint32_t eye=0,seq=0;
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
        if(!SceneBindings::Ensure(renderContext_.Get()))ObserverFailed("scene_binding_entries");
        const bool main=!unexpected_&&query_(false,context,eye,seq)&&context==renderContext_.Get();
        const bool identity=sceneDepth_?(finishedPipeline_?
            inDepth_&&finishedFrame_.Matches(seq,eye)&&finishedFrame_.receipt.depthCalls==1&&finishedFrame_.receipt.worldCalls==0:
            earlyActive_&&earlyEye_.valid&&inDepth_&&earlyWorlds_==0&&earlyDepthCalls_==1&&(seq==earlyEye_.entrySequence||seq==earlyEye_.sequence)):
            eye==sceneEye_&&seq==sceneSeq_;
        const bool eligible=main&&identity&&LeasePair(context,vs,ps);
        const bool refresh=scene_.AfterFlush(eligible,leaseSlot_,!vegetationFamily_||vegetationPolicy_);
        if(refresh){
            flush_(false);
            // A state update that changes the selected shaders again cannot
            // inherit a lease authorized by the preceding pair.
            if(scene_.Mono()){
                Ptr<ID3D11VertexShader> afterVS;Ptr<ID3D11PixelShader> afterPS;
                if(!LeasePair(context,afterVS,afterPS)||afterVS!=vs||afterPS!=ps){
                    scene_.Release();flush_(false);
                    ObserverFailed("scene_shader_pair_changed_during_refresh");
                }
            }
        }
        if(!scene_.FinalizeFlush(refresh||sceneAudit_)){
            scene_.Release();flush_(false);ObserverFailed("scene_finalize_state");
        }
        if(vegetationFamily_&&scene_.Qualified()&&(!sceneDrawHooks_||!sceneDrawHooks_(context))){
            scene_.Release();flush_(false);ObserverFailed("vegetation_draw_entries");
        }
        // Constant-buffer binding can also select a different runtime table.
        // Check after the lease/native refresh have finished binding state.
        if(!SceneBindings::Ensure(renderContext_.Get())){
            scene_.Release();flush_(false);ObserverFailed("scene_binding_entries_after_refresh");
        }
    }
    static void AccumulateScene(void* accumulator,uint32_t flags,Accumulate original,bool post) {
        if(GetCurrentThreadId()!=owner_){original(accumulator,flags);return;}
        if(scene_.Active()){
            SuspendScene(renderContext_.Get(),false);
            const bool paused=scenePaused_;scenePaused_=true;
            struct Exit {bool previous;~Exit(){scenePaused_=previous;}} exit{paused};
            original(accumulator,flags);return;
        }
        const bool depth=depthRequested_&&inDepth_&&(finishedPipeline_?finishedFrame_.Active():earlyActive_)&&!post&&flags==0x21&&
            accumulator==*reinterpret_cast<void**>(base_+0x34859d8);
        const bool world=scenePolicy_&&inWorld_&&accumulator==*reinterpret_cast<void**>(base_+0x34859e0);
        if(!sceneReady_||(!depth&&!world)) {original(accumulator,flags);return;}
        ID3D11DeviceContext* context=nullptr;uint32_t eye=0,seq=0;
        if(!query_(true,context,eye,seq)){if(depth)++depthCounts_.rejected;else ++sceneRejected_;original(accumulator,flags);return;}
        if(depth&&finishedPipeline_&&(!sceneDrawHooks_||!sceneDrawHooks_(context))){ObserverFailed("finished_depth_draw_entries");original(accumulator,flags);return;}
        if(depth){if(!finishedPipeline_){eye=earlyEye_.eye;seq=earlyEye_.sequence;}scene_.counts={};}
        if(eye>1||!EnsureSceneConstants(context)||
            !scene_.Begin(context,reinterpret_cast<bool*>(base_+0x3181708),
                reinterpret_cast<uint8_t*>(base_+0x3181630),reinterpret_cast<uint32_t*>(base_+0x3180db0),
                constants_[eye].Get(),depth?(finishedPipeline_?!unexpected_:depthCandidate_):candidate_)){
            if(depth)++depthCounts_.rejected;else ++sceneRejected_;original(accumulator,flags);return;
        }
        sceneDepth_=depth;sceneEye_=eye;sceneSeq_=seq;
        if(depth)++depthCounts_.scopes;else if(post)++scenePost_;else ++scenePre_;
        struct Exit {~Exit(){
            if(scene_.End()){sceneFlushing_=true;flush_(false);sceneFlushing_=false;}
            if(sceneDepth_){depthCounts_.scene=scene_.counts;
                if(finishedPipeline_)finishedFrame_.receipt.depthConfirmed+=scene_.counts.confirmed;}
            sceneDepth_=false;
        }} exit;
        original(accumulator,flags);
    }
    static void PreScene(void* a,uint32_t flags){AccumulateScene(a,flags,preScene_,false);}
    static void PostScene(void* a,uint32_t flags){AccumulateScene(a,flags,postScene_,true);}
    template<class Invoke> static auto NativeRegion(size_t kind,Invoke invoke)->decltype(invoke()){
        if(GetCurrentThreadId()!=owner_||!scene_.Active())return invoke();
        NativeSceneRegion region(scene_,scenePaused_,flush_);
        const bool incoming=*reinterpret_cast<bool*>(base_+0x3181708);
        ++nativeRegions_[kind];if(region.released)++nativeReleases_[kind];
        struct Verify {
            size_t kind;bool incoming;
            ~Verify(){
                if(*reinterpret_cast<bool*>(base_+0x3181708)==incoming)++nativeRestored_[kind];
                else ObserverFailed("native_scene_region_stereo_not_restored");
            }
        } verify{kind,incoming};
        return invoke();
    }
    static void NativeMonoPre(){NativeRegion(0,[]{nativePre_();});}
    static uint32_t NativeMonoPost(void* object,int32_t target,uint32_t mode){return NativeRegion(1,[=]{return nativePost_(object,target,mode);});}
    static void RestoreGpu(bool compute) {
        // SetDirtyStates skips its stereo comparison when stateUpdateFlags is
        // zero. If the helper uploaded mono state, force the native vertex/GS
        // dirty path before flushing the restored true flag. Read the audited
        // cached BYTE; never overwrite it or the per-eye camera/default index.
        RestoreNativeStereoGpu(*reinterpret_cast<uint8_t*>(base_+0x3181630),
            *reinterpret_cast<uint32_t*>(base_+0x3180db0),reinterpret_cast<void(*)(bool)>(base_+0xdc2e70),compute);
    }
    template<class Invoke> static void Issue(void* renderer,Invoke invoke) {
        if(sceneDepth_){invoke();return;} // Depth includes native object-instanced helpers; receipts come from all public draws.
        if(inWorld_&&!inHelper_)++worldHelpers_;
        if(SceneOwnsHelper(scenePolicy_,scene_.Active())){
            // These wrappers now only delimit receipts for the existing
            // indexed-draw profiler. Mono policy lives at the scene/state
            // boundary and also reaches unhooked native draw helpers.
            bool supported=false;uint32_t entryFamily=0;
            if(sceneAudit_&&!inHelper_){
                ID3D11DeviceContext* context=nullptr;uint32_t eye=0,seq=0;
                Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
                supported=query_(false,context,eye,seq)&&context==renderContext_.Get()&&
                    ScenePair(context,vs,ps)&&(*reinterpret_cast<bool*>(base_+0x3181708)||scene_.Mono());
                if(supported)ReadShaderFamily(vs.Get(),entryFamily);
            }
            const uint32_t familySlot=entryFamily==0?0:entryFamily==1?1:entryFamily==2?2:3;
            const bool previous=inHelper_;inHelper_=true;receiptSeen_=false;helperQualifiedReceipt_=false;
            invoke();
            if(sceneAudit_&&!previous){
                if(supported){++entrySupported_[familySlot];if(!helperQualifiedReceipt_)++entryLost_[familySlot];}
                else if(helperQualifiedReceipt_)++lateSupported_[0];
            }
            inHelper_=previous;return;
        }
        ID3D11DeviceContext* context=nullptr;uint32_t eye=0;
        const auto beforeEligible=eligible_;
        const bool mono=Ready(renderer,context,eye);
        const bool outside=scenePolicy_&&!scene_.Active()&&eligible_!=beforeEligible;
        if(outside){++outsideEligible_;if(mono)++outsideMono_;}
        // Utility has its own original Setup/Restore scope. Other indexed
        // helpers are split by the same qualification used for suppression.
        const uint32_t stage=utilityDepth_?afw_isolation::UtilityGeometry:
            eligible_!=beforeEligible?afw_isolation::QualifiedLighting:afw_isolation::RetainedIndexed;
        TraceScope trace(stage,inWorld_);
        if(!mono){invoke();return;}
        inHelper_=true;receiptSeen_=false;
        const auto beforeConfirmed=confirmedMono_;
        {
            EyeScope scope(context,reinterpret_cast<bool*>(base_+0x3181708),constants_[eye].Get(),
                RestoreGpu);
            ++mono_;++totalMono_;invoke();
            if(issuingFamily_)++familyCounts_[issuingFamily_==1?0:issuingFamily_==2?1:2].mono;
        }
        if(outside)outsideConfirmed_+=confirmedMono_-beforeConfirmed;
        inHelper_=false;issuingFamily_=0;
    }
    static void DrawStatic(void* r,void* b,uint32_t start,uint32_t triangles){Issue(r,[&]{draw_(r,b,start,triangles);});}
    static void DrawDynamicIndices(void* r,void* b,uint32_t start,uint32_t triangles,void* index){Issue(r,[&]{dynamic_(r,b,start,triangles,index);});}
    static void RestartProfile(const char* reason) {
        timer_.Discard();loggedPhase_=UINT32_MAX;
        SKSE::log::info("AFW EngineEye profile restart attempt={} reason={}; prior attempt discarded",window_.attempt,reason);
    }
    static void RestartAttribution(const char* reason){
        attributionLogged_=UINT32_MAX;
        traceSampler_={};worldAuditSampler_={};
        frameStartCounts_={};
        SKSE::log::info("AFW Attribution restart attempt={} reason={}",attributionWindow_.attempt,reason);
    }
    static void RestartBatch(const char* reason){
        timer_.Discard();batchLogged_=UINT32_MAX;
        SKSE::log::info("AFW Batch restart attempt={} reason={}; prior attempt discarded",batchWindow_.attempt,reason);
    }
    static void FrameMarker(uint32_t stage,bool enter){frameTimer_.TraceScope(stage,enter);}
    struct FrameWorldGuard {
        bool active=frameScope_.active;
        FrameWorldGuard(){if(active)frameScope_.WorldBegin(FrameMarker);}
        ~FrameWorldGuard(){if(active)frameScope_.WorldEnd(FrameMarker);}
    };
    struct NativeFrameStage {
        uint32_t stage;bool active;
        RuntimeStage runtime;
        static afw_runtime::Stage RuntimeKind(uint32_t s){
            switch(s){
            case afw_isolation::DepthPrepass:return afw_runtime::GameDepth;
            case afw_isolation::ShadowMasks:return afw_runtime::GameShadowMasks;
            case afw_isolation::LightProjection:return afw_runtime::GameLightProjection;
            case afw_isolation::FirstPerson:return afw_runtime::GameFirstPerson;
            case afw_isolation::WaterEffects:return afw_runtime::GameWater;
            default:return afw_runtime::Count;
            }
        }
        explicit NativeFrameStage(uint32_t s):stage(s),active(frameScope_.active&&GetCurrentThreadId()==owner_),runtime(RuntimeKind(s)){if(active)FrameMarker(stage,true);}
        ~NativeFrameStage(){if(active)FrameMarker(stage,false);}
    };
    static bool WithdrawFinishedScene(){
        if(!finishedPipeline_||!finishedScene_)return false;
        ID3D11DeviceContext* context=nullptr;uint32_t eye=2,sequence=0;
        if(!finishedScene_(false,context,eye,sequence)||context!=renderContext_.Get())return false;
        if(!finishedFrame_.Active()&&!afw_probe::finishedEyeGeometry.Armed(context))return true;
        if(afw_probe::finishedEyeGeometry.Failed()||!FinishedRestored(context)||!finishedFrame_.Withdraw()){ObserverFailed("finished_scene_withdraw_state");return false;}
        afw_finished_geometry::RequestV1 cancel;cancel.context=context;cancel.operation=afw_finished_geometry::Operation::Cancel;
        afw_finished_geometry::ResultV1 result;
        if(FAILED(afw_probe::finishedEyeGeometry.Control(cancel,result))){ObserverFailed("finished_scene_withdraw_geometry");return false;}
        static uint32_t logs=0;if(++logs<=8)SKSE::log::info("AFW FinishedScene V118 withdrawn seq={} nativeTransition=1 frameDiscarded=1 producerRestored=1",sequence);
        return true;
    }
    static void RenderDepth(bool a,bool b){
        if(GetCurrentThreadId()!=owner_){depthView_(a,b);return;}
        if(finishedPipeline_&&finishedFrame_.Active()){
            ID3D11DeviceContext* context=nullptr;uint32_t eye=2,seq=0;
            if(!WithdrawFinishedScene()&&(!query_||!query_(true,context,eye,seq)||context!=renderContext_.Get()||!finishedFrame_.Depth(seq,eye)))
                ObserverFailed("finished_depth_frame_identity");
        }
        if(earlyActive_){
            ++earlyDepthCalls_;
            afw_isolation::Frame current;
            const bool valid=IsolationClient::EarlyEye(afw_isolation::EarlyEyeOp::Read,earlyEye_)&&earlyEye_.valid&&
                earlyDepthCalls_==1&&earlyWorlds_==0&&IsolationClient::Read(current)&&
                (current.sequence==earlyEye_.entrySequence||current.sequence==earlyEye_.sequence);
            if(!valid)ObserverFailed("early_eye_depth_identity");
            if(earlySample_)SKSE::log::info("AFW EarlyEye depth token={} entrySeq={} seq={} eye={} currentEye={} advances={} valid={} phase={} attempt={}",
                earlyEye_.token,earlyEye_.entrySequence,current.sequence,earlyEye_.eye,current.eye,earlyEye_.advances,valid,frameScope_.phase,frameScope_.attempt);
        }
        const bool previous=depthAuditActive_;depthAuditActive_=earlyActive_&&earlySample_&&!depthRequested_;
        const bool wasDepth=inDepth_;inDepth_=depthRequested_&&!unexpected_&&(finishedPipeline_?finishedFrame_.Active():earlyActive_);
        struct LeaveDepth {bool previous,wasDepth;~LeaveDepth(){depthAuditActive_=previous;inDepth_=wasDepth;}} leave{previous,wasDepth};
        NativeFrameStage scope(afw_isolation::DepthPrepass);depthView_(a,b);
        if(finishedPipeline_&&inDepth_&&finishedFrame_.Active()&&!unexpected_&&!scene_.Active())++finishedDepthClosed_;
    }
    static void RenderShadowMasks(bool a){NativeFrameStage scope(afw_isolation::ShadowMasks);shadowMasks_(a);}
    static void RenderLightProjection(){NativeFrameStage scope(afw_isolation::LightProjection);lightProjection_();}
    static void RenderFirstPerson(bool a,bool b){NativeFrameStage scope(afw_isolation::FirstPerson);firstPerson_(a,b);}
    static void RenderWater(void* a){NativeFrameStage scope(afw_isolation::WaterEffects);waterView_(a);}
    static void PollNativeFrame(){
        const auto sample=frameTimer_.BeginFrame(GetTickCount64(),false);
        const auto& t=sample.trace;
        if(!t.present)return;
        SKSE::log::info("AFW Attribution frame seq={} eye={} phase={} attempt={} valid={} markers={} renderMs={:.6f} beginTickMs={} coarse=1 bounds=player_view token={}",
            t.sequence,t.eye,t.phase,t.attempt,uint32_t(t.valid),t.markers,t.renderMs,sample.beginTick,t.token);
        if(t.valid)for(uint32_t stage=0;stage<afw_isolation::StageCount;++stage)
            SKSE::log::info("AFW Attribution stage seq={} attempt={} stage={} gpuMs={:.6f} calls={}",t.sequence,t.attempt,afw_isolation::StageNames[stage],t.ms[stage],t.entries[stage]);
    }
    static void TryBeginFrameTrace(){
        frameTimingKeep_=false;
        ID3D11DeviceContext* context=nullptr;uint32_t eye=0,seq=0;
        const bool control=installed_&&frameHooksReady_&&!unexpected_&&GetCurrentThreadId()==owner_&&query_&&query_(true,context,eye,seq);
        const bool ready=control&&totalEligible_&&window_.Complete()&&
            (!sceneRequested_||sceneCompare_.Complete())&&(!sceneCoverageRequested_||sceneCoverage_.Complete())&&
            (!batchRequested_||batchWindow_.Complete());
        if(!control&&attributionWindow_.Interrupt())RestartAttribution("player_control_interrupted");
        if(ready){
            if(earlyRequested_&&(!earlyHooks_||!earlyHooks_(context))){ObserverFailed("early_depth_hooks");return;}
            if(earlyRequested_&&!earlyHooksReady_){earlyHooksReady_=true;SKSE::log::info("AFW EarlyDepth hooks ready=true suppression={}",depthRequested_?1:0);}
            if(attributionWindow_.ObserveShaders(taggedVS_.load(),taggedPS_.load(),Epoch()))RestartAttribution("frame_shaders_or_entries_changed");
            const auto phase=attributionWindow_.Phase();
            if(attributionLogged_!=phase){
                if(attributionLogged_<4){
                    const auto previous=attributionLogged_;
                    const auto& counts=traceSampler_.accepted[previous];
                    SKSE::log::info("AFW FrameScope starts phase={} attempt={} left={} right={}",previous,attributionWindow_.attempt,counts[0],counts[1]);
                    if(counts[0]<3||counts[1]<3)SKSE::log::error("AFW FrameScope failure reason=insufficient_started_samples phase={} attempt={} left={} right={}",previous,attributionWindow_.attempt,counts[0],counts[1]);
                }
                attributionLogged_=phase;
                SKSE::log::info("AFW Attribution phase={} candidate={} attempt={} seq={} beginTickMs={} separate_from_benchmark=1 frame_scope=1 taggedVS={} taggedPS={} epoch={} token={}",phase,(depthRequested_||vegetationRequested_)?phase<4:phase==1||phase==2,attributionWindow_.attempt,seq,GetTickCount64(),taggedVS_.load(),taggedPS_.load(),Epoch(),frameToken_);
            }
            if(phase>=4)return;
            frameTimingKeep_=true;
            if(reportGpu_)reportGpu_(false);
            if(!frameTimingOwned_){
                frameTimingOwned_=IsolationClient::NativeTimingOwner(true);
                if(!frameTimingOwned_){
                    if(frameOwnerBusyLogged_!=phase){frameOwnerBusyLogged_=phase;SKSE::log::info("AFW FrameScope start phase={} attempt={} boundary=player_view status=timing_owner_unavailable",phase,attributionWindow_.attempt);}
                    return;
                }
                SKSE::log::info("AFW FrameScope owner acquired=1 automatic_timer=0");
            }
            // The selected eye is bound at world entry, not predicted at player
            // entry. Retry whichever eye is still needed without cadence aliasing.
            if(!traceSampler_.Wants(phase,0,attributionWindow_.frames)&&!traceSampler_.Wants(phase,1,attributionWindow_.frames))return;
            Ptr<ID3D11Device> device;context->GetDevice(&device);
            if(!frameTimer_.Init(device.Get())){SKSE::log::error("AFW FrameScope failure reason=native_timer_init");return;}
            // PollNativeFrame owns result publication. Never resolve a result
            // in this second call and accidentally drop its completed trace.
            if(frameTimer_.Pending())return;
            frameTimer_.BeginFrame(GetTickCount64(),true);
            const auto status=frameTimer_.BeginTraceStatus(frameToken_,0,phase,attributionWindow_.attempt,true,true);
            const auto start="player_view";
            const auto code=uint32_t(status);
            if(code>=uint32_t(afw_isolation::TraceStart::Count)){
                SKSE::log::error("AFW FrameScope failure reason=unknown_start_status code={}",code);return;
            }
            if(++frameStartCounts_[phase][0][code]==1)
                SKSE::log::info("AFW FrameScope start seq={} eye={} phase={} attempt={} boundary={} status={}",seq,eye,phase,attributionWindow_.attempt,start,afw_isolation::TraceStartNames[code]);
            if(status==afw_isolation::TraceStart::Started){
                frameTraceStart_=start;
                frameTraceSeq_=seq;frameTraceEpoch_=Epoch();frameTraceVS_=taggedVS_.load();frameTracePS_=taggedPS_.load();
                IsolationClient::LocalTrace(true);
                frameScope_.Begin(0,0,phase,attributionWindow_.attempt,FrameMarker,depthRequested_||vegetationRequested_);
            }
        }
    }
    static void RenderPlayerView(void* a,uint32_t b,bool c){
        // The early reservation chooses the upcoming compositor eye. V54
        // limits depth reduction to the final matched diagnostic window.
        if(GetCurrentThreadId()!=owner_){
            if(runtime_&&runtimeWrongThreadLogs_.fetch_add(1)<2)
                SKSE::log::info("AFW RuntimeEye player_wait thread={} owner={} installThread={} reason=await_validated_world_owner",
                    GetCurrentThreadId(),uint32_t(owner_),runtimeInstallThread_);
            playerView_(a,b,c);return;
        }
        if(inPlayer_){frameScope_.Fail(FrameMarker);if(blurRequested_)blurFrame_.EndPlayer();if(earlyActive_||blurRequested_)ObserverFailed("recursive_player");playerView_(a,b,c);return;}
        PreparePostAudit();
        PrepareLazyPost();
        inPlayer_=true;
        if(finishedPipeline_)WithdrawFinishedScene();
        if(finishedPipeline_){
            static afw_finished_timing::ControlFn timing=nullptr;
            if(!timing)if(auto m=GetModuleHandleW(L"openvr_api.dll"))timing=reinterpret_cast<afw_finished_timing::ControlFn>(GetProcAddress(m,afw_finished_timing::Export));
            if(timing)timing(afw_finished_timing::Op::Begin,renderContext_.Get(),0,0);
        }
        if(finishedPipeline_){
            static uint32_t waits=0;static bool began=false;
            ID3D11DeviceContext* context=nullptr;uint32_t eye=2,seq=0;
            const char* reason="armed_frame_unavailable";
            if(query_&&query_(true,context,eye,seq)&&context==renderContext_.Get()&&!unexpected_){
                if(!bindingsReady_)if(auto m=GetModuleHandleW(L"openvr_api.dll"))
                    bindingsReady_=reinterpret_cast<afw_runtime::BindingsReadyFn>(GetProcAddress(m,afw_runtime::BindingsReadyExport));
                // Bind after the backend's gameplay RT hooks, including for the
                // prepass which precedes our normal world-boundary initialization.
                if(bindingsReady_&&bindingsReady_(context)){
                    if(!SceneBindings::Ensure(context))ObserverFailed("finished_depth_binding_entries");
                    else{runtimeBindingsReady_=true;
                        if(!finishedFrame_.Begin(seq,eye))ObserverFailed("finished_player_frame_nested");
                        else {depthCounts_={};finishedDepthClosed_=0;
                            if(!began){began=true;SKSE::log::info("AFW FinishedPipeline V113 frame_begin seq={} eye={} bindingEntries={} backendReadiness=1",seq,eye,SceneBindings::Entries());}}}
                }
                else reason=bindingsReady_?"backend_target_hooks_pending":"backend_readiness_export_missing";
            }
            if(!finishedFrame_.Active()&&++waits<=2)SKSE::log::info("AFW FinishedPipeline V113 frame_wait seq={} eye={} reason={}",seq,eye,reason);
        }
        struct FinishedLeave {~FinishedLeave(){if(finishedPipeline_&&finishedFrame_.Active()){
            if(unexpected_)finishedFrame_.Fail();
            const bool restored=FinishedRestored(renderContext_.Get());
            if(finishedFrame_.Sealed()&&!restored)ObserverFailed("finished_player_exit_state");
            finishedFrame_.End(restored);
        }}} finishedLeave;
        struct Leave {~Leave(){PostOperation(renderContext_.Get());afw_render_detail::beforeOperation=nullptr;EndPostAudit();if(runtimeStageSample_)afw_post_draw::catalog.EndFrame();afw_post_draw::method=nullptr;inPlayer_=false;runtimeStageSample_=false;afw_render_detail::mark=nullptr;afw_copy_ledger::active=nullptr;afw_draw_detail::active=nullptr;}} leave;
        // V58 uses only the lifetime boundary when coarse frame profiling is
        // disabled: no ownership changes, extra timers or trace resets.
        if(blurRequested_){blurFrame_.BeginPlayer();blurReceipt_={};}
        if(runtime_){
            runtimeIdentity_.Clear();
            ID3D11DeviceContext* context=renderContext_.Get();
            // Learn mutable public entry variants outside the sampled interval.
            const bool transfers=runtimeProfile_&&afw_probe::TransferObserver::Attach(context)&&
                afw_probe::ColorClearObserver<>::AttachProfiler(context)&&afw_probe::DepthClearObserver<>::AttachProfiler(context);
            const bool profiling=RuntimeProfile(afw_runtime::Op::BeginPlayer,context);
            RuntimeCatalog();
            runtimeStageSample_=profiling&&RuntimeProfile(afw_runtime::Op::RenderStagesActive);
            if(runtimeStageSample_&&(!runtimeProfilerReady_||!transfers||!afw_probe::FinalColorHooks::ProfilerActiveFor(context,RuntimeFinal)||
                !afw_probe::ComputeReadObserver::ProfilerActiveFor(context,RuntimeComputeBefore,RuntimeComputeAfter))){
                RuntimeProfile(afw_runtime::Op::Cancel);runtimeStageSample_=false;
            }
            afw_render_detail::mark=runtimeStageSample_?RuntimeDetail:nullptr;
            afw_copy_ledger::active=runtimeStageSample_?RuntimeLedgerActive:nullptr;
            afw_draw_detail::active=runtimeStageSample_?RuntimeLedgerActive:nullptr;
            afw_post_draw::method=runtimeStageSample_?RuntimeFinalMethod:nullptr;
            if(runtimeStageSample_)afw_post_draw::catalog.BeginFrame();
            if(++runtimePlayerEntries_<=2)SKSE::log::info("AFW RuntimeEye player_enter thread={} owner={} installThread={} export={} sampled={}",
                GetCurrentThreadId(),uint32_t(owner_),runtimeInstallThread_,bool(runtimeControl_),profiling);
        }
        if(!frameProfile_){
            playerView_(a,b,c);
            RuntimeProfile(afw_runtime::Op::EndPlayer);
            if(blurRequested_)EndBlurPlayer();
            if(runtime_)runtimeIdentity_.Clear();
            return;
        }
        if(++frameToken_==0)++frameToken_;IsolationClient::LocalTrace(false);
        PollNativeFrame();TryBeginFrameTrace();
        if(earlyRequested_&&frameTimingKeep_&&!unexpected_){
            earlyEye_={};earlyEye_.token=frameToken_;
            earlySample_=frameScope_.active;earlyWorlds_=earlyDepthCalls_=0;
            earlyDepth_={};
            depthCounts_={};depthPhase_=attributionWindow_.Phase();depthAttempt_=attributionWindow_.attempt;
            depthCandidate_=depthRequested_&&(depthPhase_==1||depthPhase_==2);
            earlyActive_=IsolationClient::EarlyEye(afw_isolation::EarlyEyeOp::Reserve,earlyEye_);
            if(!earlyActive_)ObserverFailed("early_eye_reserve");
            if(earlySample_)SKSE::log::info("AFW EarlyEye reserve token={} entrySeq={} seq={} eye={} advances={} valid={} phase={} attempt={}",
                earlyEye_.token,earlyEye_.entrySequence,earlyEye_.sequence,earlyEye_.eye,earlyEye_.advances,earlyActive_&&earlyEye_.valid,frameScope_.phase,frameScope_.attempt);
        }
        playerView_(a,b,c);
        if(earlyActive_){
            const bool released=IsolationClient::EarlyEye(afw_isolation::EarlyEyeOp::Release,earlyEye_);
            const bool valid=released&&earlyEye_.valid&&earlyEye_.advances==1&&earlyWorlds_==1&&earlyDepthCalls_==1&&!unexpected_;
            if(!valid)ObserverFailed("early_eye_release");
            if(earlySample_)SKSE::log::info("AFW EarlyEye release token={} entrySeq={} seq={} eye={} advances={} valid={} released={} worlds={} depths={} phase={} attempt={}",
                earlyEye_.token,earlyEye_.entrySequence,earlyEye_.sequence,earlyEye_.eye,earlyEye_.advances,valid,released,earlyWorlds_,earlyDepthCalls_,depthPhase_,depthAttempt_);
            if(earlySample_&&depthRequested_){
                const auto& d=depthCounts_;const auto& s=d.scene;
                SKSE::log::info("AFW DepthEye sample token={} seq={} eye={} phase={} attempt={} candidate={} scopes={} rejected={} qualified={} mono={} utility={} trees={} retained={} indexed={} instanced={} failures={} flushes={} transitions={} stateFailures={} restored={} shaders={} utilityIndexWork={} treeIndexWork={}",
                    earlyEye_.token,earlyEye_.sequence,earlyEye_.eye,depthPhase_,depthAttempt_,depthCandidate_,d.scopes,d.rejected,d.qualified,d.mono,d.utility,d.trees,d.retained,d.indexed,d.instanced,d.failures,s.flushes,s.transitions,s.stateFailures,!scene_.Active()&&!sceneDepth_,depthShaders_.load(),d.utilityIndexWork,d.treeIndexWork);
            }
            if(earlySample_&&!depthRequested_){
                SKSE::log::info("AFW EarlyDepth sample token={} draws={} rows={} overflow={} suppression=0",earlyEye_.token,earlyDepth_.draws,earlyDepth_.count,earlyDepth_.overflow);
                for(uint32_t i=0;i<earlyDepth_.count;++i){const auto& r=earlyDepth_.rows[i];const auto& k=r.key;
                    SKSE::log::info("AFW EarlyDepth row token={} row={} technique={} flags={} utility={} main={} colors={} resource={} width={} height={} array={} samples={} format={} view={} depth={} write={} comparison={} stencil={} gs={} vsBound={} psBound={} vs={} ps={} vsBytes={} psBytes={} kind={} indexed={} instanced={} other={}",
                        earlyEye_.token,i,k.technique,k.flags,k.utility,k.main,k.colors,k.resource,k.width,k.height,k.array,k.samples,k.format,k.view,k.depth,k.write,k.comparison,k.stencil,k.geometryShader,k.vsBound,k.psBound,k.vs,k.ps,k.vsBytes,k.psBytes,k.kind,r.indexed,r.instanced,r.other);
                }
            }
            earlyActive_=earlySample_=false;
        }
        if(frameScope_.active){
            if(frameTraceEpoch_!=Epoch()||frameTraceVS_!=taggedVS_.load()||frameTracePS_!=taggedPS_.load())frameScope_.Fail(FrameMarker);
            frameScope_.End(FrameMarker);
            SKSE::log::info("AFW FrameScope sample seq={} eye={} phase={} attempt={} valid={} worlds={} confirmed={} start={} token={} entrySeq={}",
                frameScope_.sequence,frameScope_.eye,frameScope_.phase,frameScope_.attempt,frameScope_.valid,frameScope_.worlds,frameScope_.confirmed,frameTraceStart_,frameToken_,frameTraceSeq_);
        }
        frameTimer_.MarkRenderComplete();frameTimer_.EndFrame();
        IsolationClient::LocalTrace(false);
        if(frameTimingOwned_&&!frameTimingKeep_){
            const bool released=IsolationClient::NativeTimingOwner(false);frameTimingOwned_=false;
            SKSE::log::info("AFW FrameScope owner released={} native_timer_open={}",released,frameTimer_.Open());
            if(!released)SKSE::log::error("AFW FrameScope failure reason=owner_release");
        }
    }
    static void RenderWorld(bool a) {
        struct PostLeave {bool outer;~PostLeave(){if(outer)BeginPostAudit();}} postLeave{!inWorld_};
        if(inWorld_){frameScope_.Fail(FrameMarker);world_(a);return;}
        RuntimeStage runtimeWorld(afw_runtime::GameWorld);
        FrameWorldGuard frameGuard;
        if(!frameProfile_)IsolationClient::BeginTrace(false,0,0,0,0);
        ID3D11DeviceContext* context=nullptr;uint32_t eye=0,seq=0;
        if(finishedPipeline_&&finishedScene_){
            ID3D11DeviceContext* observed=nullptr;uint32_t observedEye=2,observedSequence=0;
            if(finishedScene_(true,observed,observedEye,observedSequence)&&observed==renderContext_.Get()){
                const bool first=uint32_t(owner_)==0;
                if(owner_.ObserveWorld(GetCurrentThreadId(),observedSequence,observedEye)&&first)
                    SKSE::log::info("AFW FinishedScene V118 native_owner thread={} seq={} reductionGranted=0",GetCurrentThreadId(),observedSequence);
            }else if(GetCurrentThreadId()==owner_)WithdrawFinishedScene();
        }
        if(!query_||!query_(true,context,eye,seq)){
            if(runtime_&&runtimeQueryLogs_.fetch_add(1)<2)
                SKSE::log::info("AFW RuntimeEye world_wait thread={} owner={} reason=bridge_not_ready",GetCurrentThreadId(),uint32_t(owner_));
            if(profile_&&window_.Interrupt())RestartProfile("AFW_control_interrupted");
            if(attribution_&&attributionWindow_.Interrupt())RestartAttribution("control_interrupted");
            if(batchRequested_&&batchWindow_.Interrupt())RestartBatch("control_interrupted");
            if(sceneRequested_&&sceneCompare_.Interrupt()){
                timer_.Discard();sceneCompareLogged_=UINT32_MAX;
                SKSE::log::info("AFW SceneCompare restart attempt={} reason=control_interrupted",sceneCompare_.attempt);
            }
            if(sceneCoverageRequested_&&sceneCoverage_.Interrupt()){
                sceneCoverageLogged_=UINT32_MAX;
                SKSE::log::info("AFW SceneCoverage restart attempt={} reason=control_interrupted",sceneCoverage_.attempt);
            }
            if(profile_&&reportGpu_)reportGpu_(false);
            world_(a);return;
        }
        const bool hadOwner=uint32_t(owner_)!=0;
        if(!context||!owner_.ObserveWorld(GetCurrentThreadId(),seq,eye)){world_(a);return;}
        if(runtime_&&!hadOwner)SKSE::log::info("AFW RuntimeEye render_owner thread={} installThread={} seq={} eye={} boundary=validated_world",GetCurrentThreadId(),runtimeInstallThread_,seq,eye);
        if(finishedPipeline_){
            if(!finishedFrame_.Active()){world_(a);return;}
            if(!finishedFrame_.World(seq,eye)){ObserverFailed("finished_world_frame_identity");world_(a);return;}
        }
        if(runtime_){
            if(!inPlayer_||!runtimeIdentity_.Bind(seq,eye)){
                if(++runtimeBindFailures_<=4)SKSE::log::info("AFW RuntimeEye world_unbound seq={} eye={} inPlayer={} alreadyBound={}",seq,eye,inPlayer_,runtimeIdentity_.bound);
                RuntimeProfile(afw_runtime::Op::Cancel);world_(a);return;
            }
            // The backend's native-depth RT hooks install on gameplay entry,
            // after DataLoaded. Observe their final chain, never an earlier
            // patch that the backend will legitimately replace underneath us.
            if(!runtimeBindingsReady_){
                if(!bindingsReady_)if(auto m=GetModuleHandleW(L"openvr_api.dll"))
                    bindingsReady_=reinterpret_cast<afw_runtime::BindingsReadyFn>(GetProcAddress(m,afw_runtime::BindingsReadyExport));
                if(!bindingsReady_||!bindingsReady_(context)){
                    if(++runtimeBindingsWaits_<=2)SKSE::log::info("AFW RuntimeEye bindings_wait seq={} reason=backend_RT_hooks_not_ready",seq);
                    RuntimeProfile(afw_runtime::Op::Cancel);world_(a);return;
                }
                if(!SceneBindings::Ensure(context)){
                    ObserverFailed("scene_binding_start");RuntimeProfile(afw_runtime::Op::Cancel);world_(a);return;
                }
                runtimeBindingsReady_=true;
                SKSE::log::info("AFW RuntimeEye bindings_ready seq={} entries={} order=after_backend_RT_hooks",seq,SceneBindings::Entries());
            }
            RuntimeProfile(afw_runtime::Op::BindWorld,context,seq,eye);
            if(runtimeStageSample_)afw_post_draw::catalog.BindFrame(seq,eye);
            ++runtimeFrames_[eye];
        }
        // Bounded ABBA experiment; frame counts define measurement blocks only,
        // never renderer readiness. Without profile mode candidate is immediate.
        if(computeReady_&&!afw_probe::ComputeReadObserver::PolicyActiveFor(context,ComputeBefore,ComputeAfter)){
            computeReady_=false;ObserverFailed("compute_policy_lost");
            SKSE::log::error("AFW DeferredEye policy lost; comparison invalid; native rendering retained");
        }
        if(computeReady_&&profile_&&window_.Complete()&&(!sceneRequested_||sceneCompare_.Complete())&&(!sceneCoverageRequested_||sceneCoverage_.Complete())&&(!batchRequested_||batchWindow_.Complete())&&(!attribution_||attributionWindow_.Complete())){
            afw_probe::ComputeReadObserver::PausePolicy();computeReady_=false;
            SKSE::log::info("AFW DeferredEye comparison complete; dispatch policy released");
        }
        if(profile_&&totalEligible_&&window_.ObserveShaders(taggedVS_.load(),taggedPS_.load(),Epoch()))RestartProfile("shaders_or_draw_entrypoints_changed");
        const uint32_t phase=window_.Phase();
        const bool sceneComparePass=sceneRequested_&&profile_&&window_.Complete()&&!sceneCompare_.Complete();
        if(sceneComparePass&&sceneCompare_.ObserveShaders(taggedVS_.load(),taggedPS_.load(),Epoch())){
            timer_.Discard();sceneCompareLogged_=UINT32_MAX;
            SKSE::log::info("AFW SceneCompare restart attempt={} reason=shaders_or_entries_changed",sceneCompare_.attempt);
        }
        const auto scenePhase=sceneCompare_.Phase();
        const bool coveragePass=sceneCoverageRequested_&&profile_&&window_.Complete()&&sceneCompare_.Complete()&&!sceneCoverage_.Complete();
        if(coveragePass&&sceneCoverage_.ObserveShaders(taggedVS_.load(),taggedPS_.load(),Epoch())){
            sceneCoverageLogged_=UINT32_MAX;
            SKSE::log::info("AFW SceneCoverage restart attempt={} reason=shaders_or_entries_changed",sceneCoverage_.attempt);
        }
        const auto coveragePhase=sceneCoverage_.Phase();
        scenePolicy_=sceneRequested_&&(!sceneComparePass||scenePhase==1||scenePhase==2);
        geometryMask_=geometryRequested_;
        candidate_=!unexpected_&&(!profile_||(!IsolationClient::Mode()&&phase>=4)||phase==1||phase==2);
        if(profile_&&totalEligible_&&phase!=loggedPhase_){loggedPhase_=phase;SKSE::log::info("AFW EngineEye phase={} candidate={} beginTickMs={} frame={} taggedVS={} taggedPS={} attempt={}",phase,candidate_,GetTickCount64(),window_.frames,taggedVS_.load(),taggedPS_.load(),window_.attempt);}
        if(sceneComparePass)candidate_=!unexpected_; // V45 versus scene controller, both suppress the partner.
        if(coveragePass)candidate_=!unexpected_&&(coveragePhase==1||coveragePhase==2);
        if(sceneCoverageRequested_&&window_.Complete()&&sceneCompare_.Complete()&&sceneCoverageLogged_!=coveragePhase){
            sceneCoverageLogged_=coveragePhase;
            SKSE::log::info("AFW SceneCoverage phase={} candidate={} attempt={} beginTickMs={} frame={} taggedVS={} taggedPS={} separate_from_benchmark=1",coveragePhase,candidate_,sceneCoverage_.attempt,GetTickCount64(),sceneCoverage_.frames,taggedVS_.load(),taggedPS_.load());
        }
        if(sceneRequested_&&window_.Complete()&&sceneCompareLogged_!=scenePhase){
            sceneCompareLogged_=scenePhase;
            SKSE::log::info("AFW SceneCompare phase={} scene={} attempt={} beginTickMs={} frame={} taggedVS={} taggedPS={}",
                scenePhase,sceneComparePass&&scenePolicy_,sceneCompare_.attempt,GetTickCount64(),sceneCompare_.frames,taggedVS_.load(),taggedPS_.load());
        }
        const bool batchPass=batchRequested_&&window_.Complete()&&!batchWindow_.Complete();
        if(batchPass){
            if(batchWindow_.Observe(taggedVS_.load(),taggedPS_.load(),Epoch()))RestartBatch("shaders_or_draw_entrypoints_changed");
            candidate_=!unexpected_;geometryMask_=geometryRequested_&batchWindow_.Mask();
        }
        if(sceneRequested_&&!afw_probe::ComputeReadObserver::StateGuardActiveFor(context,SceneCompute))ObserverFailed("compute_state_guard_lost");
        if(sceneRequested_&&sceneEntriesLogged_!=SceneBindings::Entries()){
            sceneEntriesLogged_=SceneBindings::Entries();
            SKSE::log::info("AFW SceneBindings entries={} bounded_public_entry_discovery=1",sceneEntriesLogged_);
        }
        const uint32_t batchPhase=batchWindow_.Phase();
        if(batchRequested_&&window_.Complete()&&batchLogged_!=batchPhase){
            batchLogged_=batchPhase;
            SKSE::log::info("AFW Batch phase={} mask={} attempt={} seq={} beginTickMs={} taggedVS={} taggedPS={}",
                batchPhase,batchPass?geometryMask_:0,batchWindow_.attempt,seq,GetTickCount64(),taggedVS_.load(),taggedPS_.load());
        }
        const bool tracePass=attribution_&&IsolationClient::TraceAvailable()&&window_.Complete()&&!batchPass&&!sceneComparePass&&!coveragePass;
        if(tracePass&&!attributionWindow_.Complete()&&!frameProfile_){
            afw_compute_catalog::catalog.Prepare([](const afw_compute_catalog::Info& info){
                SKSE::log::info("AFW ComputeShader id={} bytes={} fingerprint={} label={} threads={},{},{} name={} bindings={}",
                    info.id,info.bytes,info.fingerprint,info.label,info.x,info.y,info.z,info.objectName,info.bindings);
            });
            if(!traceHooksReady_&&traceHooks_){
                traceHooksReady_=traceHooks_(context);
                SKSE::log::info("AFW Attribution hooks ready={}",traceHooksReady_);
                if(!traceHooksReady_){attribution_=false;}
            }
            if(attributionWindow_.ObserveShaders(taggedVS_.load(),taggedPS_.load(),Epoch()+afw_compute_catalog::catalog.Count()))RestartAttribution("shaders_or_draw_entrypoints_changed");
            if(traceHooksReady_&&(!traceHealth_||!traceHealth_(context))){
                SKSE::log::error("AFW Attribution observer lost; detailed comparison disabled");
                traceHooksReady_=false;attribution_=false;
            }
        }
        const uint32_t tracePhase=attributionWindow_.Phase();
        if(tracePass&&traceHooksReady_)candidate_=!unexpected_&&((depthRequested_||(vegetationRequested_&&!worldAuditRequested_))?tracePhase<4:tracePhase==1||tracePhase==2);
        if(frameScope_.active){
            if(!traceSampler_.Wants(tracePhase,eye,attributionWindow_.frames)){
                frameTimer_.DiscardTrace();frameScope_.active=false;IsolationClient::LocalTrace(false);
            }else if(frameScope_.BindWorld(seq,eye,tracePhase,attributionWindow_.attempt,candidate_,FrameMarker)&&
                frameTimer_.BindTrace(seq,eye,tracePhase,attributionWindow_.attempt)){
                traceSampler_.Accepted(tracePhase,eye,attributionWindow_.frames);
            }else{frameScope_.Fail(FrameMarker);SKSE::log::error("AFW FrameScope failure reason=world_identity_bind token={}",frameToken_);}
        }
        if(earlyActive_){
            ++earlyWorlds_;
            const bool valid=IsolationClient::EarlyEye(afw_isolation::EarlyEyeOp::Read,earlyEye_)&&earlyEye_.valid&&
                earlyEye_.advances==1&&earlyEye_.sequence==seq&&earlyEye_.eye==eye&&earlyWorlds_==1&&earlyDepthCalls_==1;
            if(earlySample_)SKSE::log::info("AFW EarlyEye world token={} entrySeq={} seq={} eye={} advances={} valid={} phase={} attempt={}",
                earlyEye_.token,earlyEye_.entrySequence,seq,eye,earlyEye_.advances,valid,tracePhase,attributionWindow_.attempt);
            if(!valid){ObserverFailed("early_eye_world_identity");candidate_=false;}
        }
        // If a later guard stops reductions after some depth was already
        // issued, this matching diagnostic frame must still hide its partner.
        // Future frames return to native stereo. A broken identity invalidates
        // the run; it is not permission to submit the reserved eye as another.
        const bool depthOutput=earlyActive_&&depthCounts_.mono&&earlyEye_.sequence==seq&&earlyEye_.eye==eye;
        if(IsolationClient::Mode()&&!IsolationClient::Select(seq,eye,candidate_||depthOutput)){world_(a);return;}
        if(profile_&&reportGpu_&&!tracePass)reportGpu_(totalEligible_&&(!window_.Complete()||batchPass||sceneComparePass));
        if(tracePass&&traceHooksReady_&&!frameProfile_){
            if(attributionLogged_!=tracePhase){
                attributionLogged_=tracePhase;
                SKSE::log::info("AFW Attribution phase={} candidate={} attempt={} seq={} beginTickMs={} separate_from_benchmark=1",tracePhase,candidate_,attributionWindow_.attempt,seq,GetTickCount64());
            }
            IsolationClient::BeginTrace(traceSampler_.Wants(tracePhase,eye,attributionWindow_.frames),seq,eye,tracePhase,attributionWindow_.attempt);
            if(IsolationClient::Tracing())traceSampler_.Accepted(tracePhase,eye,attributionWindow_.frames);
        }
        vegetationPolicy_=vegetationRequested_&&candidate_&&(!tracePass||tracePhase==1||tracePhase==2);
        // Keep the existing matched V45/scene comparison unchanged. The new
        // full-output filter is tested in primary and diagnostic ABBA windows.
        blurPolicy_=blurRequested_&&candidate_&&!sceneComparePass;
        vegetationCounts_={};vegetationFamily_=0;
        eligible_=mono_=confirmedMono_=0;inWorld_=true;
        familyCounts_={};issuingFamily_=0;
        scene_.counts={};scenePre_=scenePost_=sceneRejected_=0;
        nativeRegions_={};nativeReleases_={};nativeRestored_={};
        outsideEligible_=outsideMono_=outsideConfirmed_=0;
        entrySupported_={};entryLost_={};lateSupported_={};
        sceneAudit_=coveragePass&&sceneCoverage_.frames%7==0;
        computeRouter_.ResetCounts();
        burleyRouter_.ResetCounts();
        shadowRouter_.ResetCounts();
        const uint32_t samplePhase=coveragePass?40+coveragePhase:sceneComparePass?20+scenePhase:batchPass?10+batchPhase:tracePass?(frameProfile_?60:0)+tracePhase:phase;
        const uint32_t sceneSamplePhase=worldAuditRequested_&&tracePass?60+tracePhase:samplePhase;
        const uint32_t sampleAttempt=coveragePass?sceneCoverage_.attempt:sceneComparePass?sceneCompare_.attempt:batchPass?batchWindow_.attempt:tracePass?attributionWindow_.attempt:window_.attempt;
        if(blurRequested_){
            blurReceipt_={seq,eye,samplePhase,sampleAttempt,false,tracePass,candidate_,blurPolicy_,
                blurFrame_.BindWorld(context,seq,eye,candidate_,blurPolicy_)};
        }
        if(profile_)timer_.Begin(context,totalEligible_&&((phase<4&&window_.frames%7==0)||(batchPass&&batchWindow_.frames%7==0)||(sceneComparePass&&sceneCompare_.frames%7==0)),seq,eye,sceneComparePass?20+scenePhase:batchPass?10+batchPhase:phase,candidate_);
        // Keep expensive bound-state getters and census logging off timing
        // frames. Both cohorts use the same ABBA window, but never the same seq.
        const bool censusSample=worldAuditRequested_&&tracePass&&traceHooksReady_&&!unexpected_&&
            !IsolationClient::Tracing()&&worldAuditSampler_.Wants(tracePhase,eye,attributionWindow_.frames);
        worldAuditActive_=censusSample;
        if(censusSample)worldAuditSampler_.Accepted(tracePhase,eye,attributionWindow_.frames);
        if(worldAuditActive_){worldAudit_.Reset();DiscoverWorldDraws();}
        {TraceScope trace(afw_isolation::OtherWorld,!frameProfile_);world_(a);}
        if(finishedPipeline_&&finishedFrame_.Active()){
            auto& r=finishedFrame_.receipt;
            r.worldConfirmed+=scene_.counts.confirmed+outsideConfirmed_;
            r.deferredReduced+=computeRouter_.counts.reduced;
            r.nativeGroups+=computeRouter_.counts.nativeGroups;r.issuedGroups+=computeRouter_.counts.issuedGroups;
            if(scene_.counts.stateFailures)finishedFrame_.Fail();
        }
        if(worldAuditActive_){
            DiscoverWorldDraws();worldAuditActive_=false;
            afw_isolation::Frame witness;
            const bool identity=IsolationClient::Read(witness)&&witness.sequence==seq&&witness.eye==eye&&bool(witness.candidate)==candidate_;
            const auto& w=worldAudit_;
            SKSE::log::info("AFW WorldWork sample seq={} eye={} phase={} attempt={} candidate={} scene={} draws={} rows={} overflow={} unknownShaders={} shaders={} epoch={} restored={} trace=false identity={}",
                seq,eye,tracePhase,attributionWindow_.attempt,candidate_,scenePolicy_,w.draws,w.count,w.overflow,w.unknownShaders,worldShaders_.load(),Epoch(),!scene_.Active(),identity);
            for(uint32_t i=0;i<w.count;++i){const auto& r=w.rows[i];const auto& k=r.key;
                SKSE::log::info("AFW WorldWork row seq={} attempt={} row={} vs={} ps={} vsBytes={} psBytes={} vsBound={} psBound={} gs={} kind={} stereo={} scene={} qualified={} mono={} utility={} technique={} target={} depthTarget={} targets={} colors={} width={} height={} format={} samples={} mip={} view={} depth={} write={} comparison={} stencil={} blend={} writeMasks={} viewportCount={} viewportX={} viewportY={} viewportWidth={} viewportHeight={} viewports={} scissorCount={} scissorEnabled={} scissors={} topology={} draws={} indexWork={} vertexWork={} unknown={} small={} first={} last={}",
                    seq,attributionWindow_.attempt,i,k.vs,k.ps,k.vsBytes,k.psBytes,k.vsBound,k.psBound,k.gs,k.kind,k.stereo,k.scene,k.qualified,k.mono,k.utility,k.technique,k.target,k.depthTarget,k.targets,k.colors,k.width,k.height,k.format,k.samples,k.mip,k.view,k.depth,k.write,k.comparison,k.stencil,k.blend,k.writeMasks,k.viewportCount,k.viewportX,k.viewportY,k.viewportWidth,k.viewportHeight,k.viewports,k.scissorCount,k.scissorEnabled,k.scissors,k.topology,r.draws,r.indexWork,r.vertexWork,r.unknown,r.smallDraws,r.first,r.last);
            }
        }
        const bool receiptSample=!unexpected_&&(runtime_?(runtimeFrames_[eye]<=2||runtimeFrames_[eye]%128==0):((coveragePass?sceneCoverage_.frames:sceneComparePass?sceneCompare_.frames:batchPass?batchWindow_.frames:window_.frames)%7==0||IsolationClient::Tracing()||censusSample));
        if(runtime_&&receiptSample){
            SKSE::log::info("AFW RuntimeEye sample seq={} eye={} mono={} confirmed={} sceneMono={} sceneConfirmed={} stateFailures={} restored={} policy={} build=V72",
                seq,eye,mono_,confirmedMono_,scene_.counts.mono,scene_.counts.confirmed,scene_.counts.stateFailures,!scene_.Active(),computeReady_);
        }
        if(blurRequested_)blurReceipt_.sample=receiptSample;
        if(sceneRequested_&&receiptSample){
            const auto& s=scene_.counts;
            SKSE::log::info("AFW SceneEye sample seq={} eye={} phase={} attempt={} candidate={} scene={} pre={} post={} rejected={} flushes={} qualified={} mono={} retained={} transitions={} confirmed={} indexed={} instanced={} computeSuspends={}",
                seq,eye,sceneSamplePhase,sampleAttempt,candidate_,scenePolicy_,scenePre_,scenePost_,sceneRejected_,s.flushes,s.qualified,s.mono,s.retained,s.transitions,s.confirmed,s.indexed,s.instanced,s.computeSuspends);
            SKSE::log::info("AFW SceneCoverage sample seq={} eye={} phase={} attempt={} candidate={} scene={} outsideEligible={} outsideMono={} outsideConfirmed={} bindingRepairs={} stateFailures={} entryLighting={} entryEffect={} entryWater={} entrySky={} lostLighting={} lostEffect={} lostWater={} lostSky={} lateSupported={}",
                seq,eye,sceneSamplePhase,sampleAttempt,candidate_,scenePolicy_,outsideEligible_,outsideMono_,outsideConfirmed_,s.bindingRepairs,s.stateFailures,
                entrySupported_[0],entrySupported_[1],entrySupported_[2],entrySupported_[3],entryLost_[0],entryLost_[1],entryLost_[2],entryLost_[3],lateSupported_[0]);
            SKSE::log::info("AFW NativeScene sample seq={} eye={} phase={} attempt={} scene={} pre={} post={} releasedPre={} releasedPost={} restoredPre={} restoredPost={}",
                seq,eye,sceneSamplePhase,sampleAttempt,scenePolicy_,nativeRegions_[0],nativeRegions_[1],nativeReleases_[0],nativeReleases_[1],nativeRestored_[0],nativeRestored_[1]);
        }
        if(vegetationRequested_&&receiptSample){
            for(uint32_t i=0;i<2;++i){const auto& v=vegetationCounts_[i];
                SKSE::log::info("AFW VegetationEye sample token={} seq={} eye={} phase={} attempt={} candidate={} scene={} family={} draws={} mono={} indexWork={} indexed={} instanced={} failures={} restored={} shaders={}",
                    frameToken_,seq,eye,samplePhase,sampleAttempt,vegetationPolicy_,scenePolicy_,32u<<i,v.draws,v.mono,v.indexWork,v.indexed,v.instanced,v.failures,!scene_.Active(),vegetationShaders_.load());
            }
        }
        if(!sceneRequested_&&geometryRequested_&&receiptSample){
            for(uint32_t i=0;i<3;++i){const auto& f=familyCounts_[i];
                SKSE::log::info("AFW GeometryEye sample seq={} eye={} section={} phase={} attempt={} family={} mask={} candidate={} eligible={} mono={} confirmed={}",
                    seq,eye,batchPass?"batch":tracePass?"trace":"primary",batchPass?batchPhase:tracePass?tracePhase:phase,
                    batchPass?batchWindow_.attempt:tracePass?attributionWindow_.attempt:window_.attempt,1u<<i,geometryMask_,candidate_,f.eligible,f.mono,f.confirmed);
            }
        }
        if(computeRequested_&&receiptSample){
            const auto& c=computeRouter_.counts;
            SKSE::log::info("AFW DeferredEye sample seq={} eye={} phase={} attempt={} trace={} candidate={} ready={} taggedCS={} seen={} qualified={} reduced={} rejected={} nativeGroups={} issuedGroups={}",
                seq,eye,samplePhase,sampleAttempt,tracePass,candidate_,computeReady_,taggedCS_.load(),c.tagged,c.qualified,c.reduced,c.rejected,c.nativeGroups,c.issuedGroups);
            if(burleyRequested_){const auto& b=burleyRouter_.counts;
                SKSE::log::info("AFW BurleyEye sample seq={} eye={} phase={} attempt={} trace={} candidate={} ready={} taggedCS={} seen={} qualified={} reduced={} rejected={} nativeGroups={} issuedGroups={}",
                    seq,eye,samplePhase,sampleAttempt,tracePass,candidate_,computeReady_,taggedBurley_.load(),b.tagged,b.qualified,b.reduced,b.rejected,b.nativeGroups,b.issuedGroups);
            }
            if(shadowRequested_){const auto& s=shadowRouter_.counts;
                SKSE::log::info("AFW ShadowEye sample seq={} eye={} phase={} attempt={} trace={} candidate={} ready={} taggedCS={} seen={} qualified={} skipped={} rejected={} syncFallback={} left={} right={}",
                    seq,eye,samplePhase,sampleAttempt,tracePass,candidate_,shadowReady_&&computeReady_,taggedShadow_.load(),s.seen,s.qualified,s.skipped,s.rejected,s.syncFallback,s.left,s.right);
            }
        }
        if(IsolationClient::Tracing())SKSE::log::info("AFW Attribution draws seq={} eye={} phase={} attempt={} eligible={} mono={} confirmedMono={}",
            seq,eye,tracePhase,attributionWindow_.attempt,eligible_,mono_,confirmedMono_);
        if(tracePass&&traceHooksReady_)attributionWindow_.Advance();
        if(batchPass)batchWindow_.Advance();
        if(sceneComparePass)sceneCompare_.Advance();
        if(coveragePass){
            sceneCoverage_.Advance();
            if(sceneCoverage_.Complete()){
                sceneCoverageLogged_=4;
                SKSE::log::info("AFW SceneCoverage phase=4 candidate=false attempt={} beginTickMs={} frame={} taggedVS={} taggedPS={} separate_from_benchmark=1",sceneCoverage_.attempt,GetTickCount64(),sceneCoverage_.frames,taggedVS_.load(),taggedPS_.load());
            }
        }
        if(profile_&&reportGpu_&&tracePass)reportGpu_(!frameProfile_&&traceHooksReady_&&
            traceSampler_.Wants(attributionWindow_.Phase(),1-eye,attributionWindow_.frames));
        inWorld_=false;if(profile_)timer_.End(eligible_,mono_,confirmedMono_);
        if(profile_&&totalEligible_&&window_.frames%256==0)
            SKSE::log::info("AFW EngineEye coverage seq={} helpers={} eligible={} mono={} confirmed={} scope={} retained={} isolation={}",seq,worldHelpers_,eligible_,mono_,confirmedMono_,ScopeLabel(),sceneRequested_?"unsupported_shader_pairs_non_scene_other_compute_postprocessing":"Utility_depth_other_shader_families_instancing_other_compute_postprocessing",IsolationClient::Mode());
        worldHelpers_=0;
        if(totalEligible_){++frames_;if(window_.observed)window_.Advance();}
        ++worldCalls_;
        if(!unexpected_&&!totalEligible_ && worldCalls_%256==0)SKSE::log::warn("AFW EngineEye no eligible shaders yet: worlds={} taggedVS={} taggedPS={}; original rendering retained",worldCalls_,taggedVS_.load(),taggedPS_.load());
        if(frames_ && (frames_%256==0))SKSE::log::info("AFW EngineEye progress frames={} eligible={} mono={} confirmedMono={} taggedVS={} taggedPS={} profileComplete={}",
            frames_,totalEligible_,totalMono_,totalConfirmedMono_,taggedVS_.load(),taggedPS_.load(),window_.Complete());
    }
public:
    static void EndPostAudit(){
        if(!postAuditActive_||GetCurrentThreadId()!=owner_)return;
        postAuditActive_=false;postAuditTimer_.End();afw_post_draw::catalog.EndFrame();
        afw_render_detail::mark=nullptr;afw_draw_detail::active=nullptr;afw_copy_ledger::active=nullptr;afw_post_draw::method=nullptr;
    }
    static bool FinishedPipelineRequested(){return finishedPipeline_;}
    static bool TryFinishedFinalDraw(ID3D11DeviceContext* context,const afw_probe::ObservedDraw& draw){
        if(context!=renderContext_.Get()||GetCurrentThreadId()!=owner_)return false;
        const auto& receipt=finishedFrame_.receipt;
        const bool selected=finishedPost_&&inPlayer_&&!unexpected_&&
            finishedFrame_.Matches(receipt.sequence,receipt.eye)&&receipt.worldCalls==1;
        if(lazyReady_&&!pendingTone_.Busy()){
            if(pendingTone_.Pending()&&(!selected||!inFullScreen_))pendingTone_.Flush(context);
            if(selected&&!inFullScreen_&&!inWorld_&&!inDepth_&&pendingTone_.Queue(context,draw,receipt.eye))return true;
        }
        if(!selected||!inFullScreen_){PostOperation(context);return false;}
        const bool issued=finishedFinal_.Issue(context,draw,receipt.eye,lazyReady_?ConsumeTone:nullptr,nullptr);
        if(!issued)PostOperation(context);
        if(issued&&lazyReady_&&(finishedFinal_.eyeDraws[receipt.eye]<=2||finishedFinal_.draws%256==0))
            SKSE::log::info("AFW LazyPost V124 frame seq={} eye={} queued={} cropped={} full={} eye0={} eye1={} crop0={} crop1={} nativePixels={} issuedPixels={} pending={} restored=1",
                receipt.sequence,receipt.eye,pendingTone_.queued,pendingTone_.cropped,pendingTone_.full,pendingTone_.eyeDraws[0],pendingTone_.eyeDraws[1],pendingTone_.eyeCrops[0],pendingTone_.eyeCrops[1],
                pendingTone_.nativePixels,pendingTone_.issuedPixels,pendingTone_.Pending());
        if(issued&&(finishedFinal_.eyeDraws[receipt.eye]<=2||finishedFinal_.draws%256==0))
            SKSE::log::info("AFW FinishedPost V118 final draws={} seq={} eye={} nativePixels={} issuedPixels={} originalShader=1 toneMap={} currentSamplingMap=original restored=1",
                finishedFinal_.draws,receipt.sequence,receipt.eye,finishedFinal_.nativePixels,finishedFinal_.issuedPixels,lazyReady_?"dependency_footprint_or_full_fallback":"retained");
        return issued;
    }
    static bool FinishedRestored(ID3D11DeviceContext* context){
        return !scene_.Active()&&!inDepth_&&!inWorld_&&!inHelper_&&!sceneFlushing_&&!inFullScreen_&&!pendingTone_.Pending()&&
            !computeRouter_.Open()&&!burleyRouter_.Open()&&!blurFrame_.router.Open()&&
            afw_probe::finishedEyeGeometry.Restored(context);
    }
    static HRESULT FinishedReceipt(const afw_finished_geometry::RequestV1& request,afw_finished_pipeline::ReceiptV1& result){
        result={};
        if(!afw_finished_geometry::Valid(request)||request.operation!=afw_finished_geometry::Operation::Get)return E_INVALIDARG;
        if(!finishedPipeline_||!installed_||request.context!=renderContext_.Get()||GetCurrentThreadId()!=owner_)return S_FALSE;
        uint32_t eye=2,sequence=0;
        if(!afw_probe::finishedEyeGeometry.ReadFrame(request.context,request.sequence,eye,sequence)||eye!=request.sourceEye||sequence!=request.sequence)return S_FALSE;
        if(unexpected_)return E_FAIL;
        PostOperation(request.context);
        const bool restored=FinishedRestored(request.context);
        const bool accepted=finishedFrame_.SealForSubmit(sequence,eye,restored);
        static uint32_t acceptedBoundaryLogs=0,pendingBoundaryLogs=0;
        auto& boundaryLogs=accepted?acceptedBoundaryLogs:pendingBoundaryLogs;
        if(boundaryLogs++<2)SKSE::log::info("AFW FinishedPipeline V113 submit_boundary seq={} eye={} inPlayer={} active={} depth={} world={} scene={} helper={} flushing={} compute={} geometryRestored={} restored={} accepted={}",
            sequence,eye,inPlayer_,finishedFrame_.Active(),inDepth_,inWorld_,scene_.Active(),inHelper_,sceneFlushing_,
            computeRouter_.Open(),afw_probe::finishedEyeGeometry.Restored(request.context),restored,accepted);
        result=finishedFrame_.receipt;
        if(result.failures)return E_FAIL;
        if(!finishedFrame_.Completed(sequence,eye))return S_FALSE;
        if(!accepted)return E_FAIL;
        return S_OK;
    }
    static HRESULT FinishedDepthReceipt(const afw_finished_geometry::RequestV1& request,afw_finished_pipeline::ReceiptV2& result){
        result={};const auto hr=FinishedReceipt(request,result.frame);if(hr!=S_OK)return hr;
        result.depthClosed=finishedDepthClosed_;
        result.depthObserverReady=frameHooksReady_&&sceneReady_&&sceneDrawHooks_;
        result.depthScopes=depthCounts_.scopes;result.depthQualified=depthCounts_.qualified;
        result.depthMono=depthCounts_.mono;result.depthRetained=depthCounts_.retained;
        result.depthRejected=depthCounts_.rejected;result.depthFailures=depthCounts_.failures;
        return S_OK;
    }
    static bool EarlyEyeRequested(){return earlyRequested_&&IsolationClient::Mode();}
    static bool EarlyDepthActive(){return (depthAuditActive_||inDepth_)&&GetCurrentThreadId()==owner_;}
    static bool AttributionRequested(){return attribution_&&!frameProfile_&&IsolationClient::TraceAvailable();}
    static void UtilityScope(bool enter,uint32_t technique=0,uint32_t flags=0){
        if(enter){utilityTechnique_=technique;utilityFlags_=flags;}
        if(enter)++utilityDepth_;else if(utilityDepth_)--utilityDepth_;
        IsolationClient::Scope(afw_isolation::UtilityGeometry,enter);
    }
    static void ObserverFailed(const char* reason){
        if(unexpected_)return;
        ++unexpected_;
        const auto binding=SceneBindings::LastFailure();const auto compute=afw_probe::ComputeReadObserver::Counters();
        SKSE::log::error("AFW EngineEye unexpected failure reason={} inWorld={} active={} mono={} candidate={} frame={} sceneSeq={} bindingReason={} bindingSlot={} bindingStatus={} bindingEntries={} computeFailed={} computeEntries={}; disabling experiment; native rendering retained",
            reason,inWorld_,scene_.Active(),scene_.Mono(),candidate_,window_.frames,sceneSeq_,binding.reason,binding.slot,int(binding.status),SceneBindings::Entries(),compute.failed,compute.entries);
        const auto draw=afw_probe::DrawObserver::LastFailure();
        SKSE::log::error("AFW EngineEye failure detail drawReason={} drawSlot={} drawStatus={} drawTables={} drawErrors={}",draw.reason,draw.slot,int(draw.status),afw_probe::DrawObserver::TableCount(),afw_probe::DrawObserver::FailureCount());
        const auto failure=afw_probe::ComputeReadObserver::LastFailure();
        SKSE::log::error("AFW EngineEye compute failure detail reason={} slot={} target={:#x} status={}",
            failure.reason,failure.slot,failure.target,int(failure.status));
    }
    static void ObserveEarlyDraw(ID3D11DeviceContext* actual,uint32_t kind,uint32_t count=0,uint32_t instances=1){
        if(worldAuditActive_&&inWorld_&&GetCurrentThreadId()==owner_&&afw_probe::drawObserverDepth==0){
            if(actual!=renderContext_.Get())++worldAudit_.overflow;
            else worldAudit_.Record(actual,kind,count,instances,*reinterpret_cast<bool*>(base_+0x3181708),
                scene_.Active(),scene_.Qualified()||LegacyHelperMono(scenePolicy_,scene_.Active(),inHelper_),
                scene_.Mono()||LegacyHelperMono(scenePolicy_,scene_.Active(),inHelper_),utilityDepth_!=0,utilityTechnique_);
        }
        if(vegetationRequested_&&inWorld_&&GetCurrentThreadId()==owner_&&afw_probe::drawObserverDepth==0&&
            scene_.Qualified()&&!sceneDepth_&&vegetationFamily_){
            auto& v=vegetationCounts_[vegetationFamily_==32?0:1];++v.draws;v.indexWork+=uint64_t(count)*instances;
            if(kind==0)++v.indexed;else if(kind==2)++v.instanced;
            if(scene_.Mono())++v.mono;
            if(actual!=renderContext_.Get()||(kind!=0&&kind!=2)||!count||!instances||scene_.Mono()!=vegetationPolicy_||
                (scene_.Mono()&&(*reinterpret_cast<bool*>(base_+0x3181708)||*reinterpret_cast<uint8_t*>(base_+0x3181630)||
                    ((sceneAudit_||IsolationClient::Tracing())&&!scene_.BindingsCurrent())))){
                ++v.failures;ObserverFailed("vegetation_draw_state");
            }
        }
        if(inDepth_&&GetCurrentThreadId()==owner_&&afw_probe::drawObserverDepth==0){
            if(sceneDepth_&&scene_.Qualified()){
                ++depthCounts_.qualified;
                if(depthFamily_==8){++depthCounts_.utility;depthCounts_.utilityIndexWork+=uint64_t(count)*instances;}
                else if(depthFamily_==16){++depthCounts_.trees;depthCounts_.treeIndexWork+=uint64_t(count)*instances;}
                if(scene_.Mono()){
                    ++depthCounts_.mono;
                    if(kind==0)++depthCounts_.indexed;else if(kind==2)++depthCounts_.instanced;
                    // Confirm the actual native draw state, including object
                    // instancing. No helper-based assumption of DrawIndexed.
                    if(actual!=renderContext_.Get()||(kind!=0&&kind!=2)||
                        *reinterpret_cast<bool*>(base_+0x3181708)||*reinterpret_cast<uint8_t*>(base_+0x3181630)||
                        ((earlySample_||finishedPipeline_)&&!scene_.BindingsCurrent())){
                        ++depthCounts_.failures;ObserverFailed("depth_draw_state");
                    }
                    if(finishedPipeline_)scene_.Record(kind==0,true);
                }
            }else ++depthCounts_.retained;
        }
        if(depthAuditActive_&&GetCurrentThreadId()==owner_&&afw_probe::drawObserverDepth==0){
            ID3D11DeviceContext* context=nullptr;uint32_t eye=0,seq=0;
            const bool main=query_(false,context,eye,seq);
            if(context==actual)earlyDepth_.Record(context,utilityTechnique_,utilityFlags_,utilityDepth_!=0,main,kind);
            else ++earlyDepth_.overflow;
        }
    }
    static void ObserveDraw(bool indexedMono) {
        if(GetCurrentThreadId()!=owner_)return;
        if(inDepth_)return;
        if(SceneOwnsHelper(scenePolicy_,scene_.Active())){
            scene_.Record(indexedMono,sceneAudit_);
            if(scene_.counts.stateFailures)ObserverFailed("scene_draw_state");
            if(!inHelper_||receiptSeen_)return;
            receiptSeen_=true;
            helperQualifiedReceipt_=scene_.Qualified();
            if(scene_.Qualified()){++eligible_;++totalEligible_;}
            if(scene_.Mono()){
                if(!indexedMono){ObserverFailed("scene_indexed_helper_instanced");return;}
                ++mono_;++totalMono_;++confirmedMono_;++totalConfirmedMono_;
            }
            return;
        }
        if(!inHelper_)return;
        if(indexedMono){if(!receiptSeen_){++confirmedMono_;++totalConfirmedMono_;receiptSeen_=true;
            if(issuingFamily_)++familyCounts_[issuingFamily_==1?0:issuingFamily_==2?1:2].confirmed;}}
        else {++unexpected_;SKSE::log::warn("AFW EngineEye unexpected instanced draw inside mono helper; disabling experiment");}
    }
    static void AttachDevice(ID3D11Device* device) {
        if(!configured_||!device)return;
        std::lock_guard lock(deviceMutex_);
        auto table=*reinterpret_cast<void***>(device);
        if(afw_ui_capture::Enabled()||afw_native_execution::capture.Requested()){
            const bool ready=afw_ui_capture::LayoutHooks::Attach(device);
            SKSE::log::info("AFW UI layout metadata: attached={} device={:#x} entry={:#x} layouts={} shaderBytes={} layoutBytes={} failures={} vertexBytes={} shaderRejected={}",ready,
                reinterpret_cast<uintptr_t>(device),reinterpret_cast<uintptr_t>(table[11]),afw_ui_capture::LayoutHooks::created.load(),
                afw_ui_capture::stored.load(),afw_ui_capture::layoutStored.load(),afw_ui_capture::LayoutHooks::failures.load(),
                afw_ui_capture::vertexStored.load(),afw_ui_capture::shaderRejected.load());
        }
        if(!createVS_)Hook(table[12],reinterpret_cast<void*>(MakeVS),reinterpret_cast<void**>(&createVS_));
        if(!createPS_)Hook(table[15],reinterpret_cast<void*>(MakePS),reinterpret_cast<void**>(&createPS_));
        if((afw_direct::Requested()||computeRequested_||catalogRequested_||afw_native_execution::capture.Requested())&&!createCS_)Hook(table[18],reinterpret_cast<void*>(MakeCS),reinterpret_cast<void**>(&createCS_));
        if(afw_native_execution::capture.Requested()){
            if(!createBuffer_)Hook(table[3],reinterpret_cast<void*>(MakeBuffer),reinterpret_cast<void**>(&createBuffer_));
            afw_resource_creation::Hooks::Attach(device);
            if(!createGS_)Hook(table[13],reinterpret_cast<void*>(MakeGS),reinterpret_cast<void**>(&createGS_));
            if(!createGSSO_)Hook(table[14],reinterpret_cast<void*>(MakeGSSO),reinterpret_cast<void**>(&createGSSO_));
            if(!createHS_)Hook(table[16],reinterpret_cast<void*>(MakeHS),reinterpret_cast<void**>(&createHS_));
            if(!createDS_)Hook(table[17],reinterpret_cast<void*>(MakeDS),reinterpret_cast<void**>(&createDS_));
        }
    }
    static void EarlyInstall() {
        wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);
        afw_native_execution::capture.Initialize(std::filesystem::path(exe).parent_path());
        std::error_code markerError;finishedDepthTagging_=std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeMonoDepth.request",markerError);
        markerError.clear();finishedPipeline_=finishedDepthTagging_&&std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeEngine.request",markerError)&&!markerError;
        markerError.clear();finishedPost_=finishedPipeline_&&std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyePost.request",markerError)&&!markerError;
        markerError.clear();postAuditRequested_=finishedPost_&&std::filesystem::exists(std::filesystem::path(exe).parent_path()/afw_post_audit::Request,markerError)&&!markerError;
        markerError.clear();lazyPost_=finishedPost_&&std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeLazyPost.request",markerError)&&!markerError&&
            std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeRenderOnly.request",markerError)&&!markerError;
        std::wstring path(exe);path.resize(path.find_last_of(L"\\/")+1);path+=L"Data\\SKSE\\Plugins\\AFWEngineEye.ini";
        configured_=GetPrivateProfileIntW(L"Experiment",L"enabled",0,path.c_str())==1;
        runtime_=GetPrivateProfileIntW(L"Experiment",L"runtime",0,path.c_str())==1;
        runtimeProfile_=runtime_&&GetPrivateProfileIntW(L"Experiment",L"runtimeProfile",0,path.c_str())==1;
        profile_=!runtime_&&GetPrivateProfileIntW(L"Experiment",L"profile",0,path.c_str())==1;
        attribution_=profile_&&GetPrivateProfileIntW(L"Experiment",L"attribution",0,path.c_str())==1;
        frameProfile_=profile_&&GetPrivateProfileIntW(L"Experiment",L"frameProfile",0,path.c_str())==1;
        earlyRequested_=frameProfile_&&GetPrivateProfileIntW(L"Experiment",L"earlyEye",0,path.c_str())==1;
        depthRequested_=earlyRequested_&&GetPrivateProfileIntW(L"Experiment",L"depthEye",0,path.c_str())==1;
        worldAuditRequested_=profile_&&attribution_&&!frameProfile_&&GetPrivateProfileIntW(L"Experiment",L"worldAudit",0,path.c_str())==1;
        vegetationRequested_=(runtime_||frameProfile_||worldAuditRequested_)&&GetPrivateProfileIntW(L"Experiment",L"vegetationEye",0,path.c_str())==1;
        // Independent diagnostic treatments cannot share the fourth window.
        if(vegetationRequested_){depthRequested_=false;earlyRequested_=false;}

        attribution_=attribution_||frameProfile_;
        catalogRequested_=(attribution_&&!frameProfile_)||(runtime_&&runtimeProfile_);
        computeRequested_=GetPrivateProfileIntW(L"Experiment",L"deferredCompute",0,path.c_str())==1;
        burleyRequested_=computeRequested_&&GetPrivateProfileIntW(L"Experiment",L"burleyCompute",0,path.c_str())==1;
        blurRequested_=computeRequested_&&(runtime_||worldAuditRequested_)&&GetPrivateProfileIntW(L"Experiment",L"volumetricBlur",0,path.c_str())==1;
        shadowRequested_=computeRequested_&&GetPrivateProfileIntW(L"Experiment",L"shadowEye",0,path.c_str())==1;
        geometryRequested_=GetPrivateProfileIntW(L"Experiment",L"geometryFamilies",0,path.c_str())&7u;
        sceneRequested_=GetPrivateProfileIntW(L"Experiment",L"sceneScope",0,path.c_str())==1;
        sceneCoverageRequested_=!runtime_&&sceneRequested_&&GetPrivateProfileIntW(L"Experiment",L"coverageAudit",0,path.c_str())==1;
        batchRequested_=!sceneRequested_&&profile_&&geometryRequested_==7&&GetPrivateProfileIntW(L"Experiment",L"batch",0,path.c_str())==1;
        if(finishedPipeline_){
            // Separate source-only policy. The legacy runtime continues retaining
            // partner player lighting. No ABBA window or arbitrary readiness wait.
            runtime_=true;runtimeProfile_=profile_=attribution_=frameProfile_=earlyRequested_=worldAuditRequested_=catalogRequested_=false;
            catalogRequested_=postAuditRequested_;
            depthRequested_=computeRequested_=sceneRequested_=vegetationRequested_=true;
            sceneCoverageRequested_=batchRequested_=burleyRequested_=shadowRequested_=false;geometryRequested_=7;
        }
        if(afw_native_execution::capture.Requested()||afw_direct::Requested()){
            // Native execution census owns no legacy rendering experiment. Its
            // public device hooks observe creations and forward unchanged.
            configured_=true;
            runtime_=runtimeProfile_=profile_=attribution_=frameProfile_=earlyRequested_=worldAuditRequested_=catalogRequested_=false;
            finishedDepthTagging_=finishedPipeline_=finishedPost_=postAuditRequested_=lazyPost_=false;
            depthRequested_=computeRequested_=sceneRequested_=vegetationRequested_=false;
            sceneCoverageRequested_=batchRequested_=burleyRequested_=shadowRequested_=blurRequested_=false;geometryRequested_=0;
        }
        if(!configured_)return;
        const auto init=MH_Initialize();if(init!=MH_OK&&init!=MH_ERROR_ALREADY_INITIALIZED){configured_=false;return;}
        auto d3d=GetModuleHandleW(L"d3d11.dll");
        if(d3d){Hook(reinterpret_cast<void*>(GetProcAddress(d3d,"D3D11CreateDevice")),reinterpret_cast<void*>(Device),reinterpret_cast<void**>(&createDevice_));
            Hook(reinterpret_cast<void*>(GetProcAddress(d3d,"D3D11CreateDeviceAndSwapChain")),reinterpret_cast<void*>(Swap),reinterpret_cast<void**>(&createSwap_));}
        SKSE::log::info("AFW EngineEye early shader observation installed device={} swap={} profile={}",bool(createDevice_),bool(createSwap_),profile_);
    }
    static bool Install(Query query,ID3D11DeviceContext* context,ReportGpu reportGpu=nullptr,DiscoveryEpoch discovery=nullptr,TraceHooks traceHooks=nullptr,TraceHooks traceHealth=nullptr,TraceHooks earlyHooks=nullptr,ComputeTargets computeTargets=nullptr,TraceHooks sceneDrawHooks=nullptr,Query finishedScene=nullptr) {
        if(!configured_)return false;
        if(runtime_&&IsolationClient::Mode()){SKSE::log::error("AFW RuntimeEye requires isolation OFF");return false;}
        if(runtime_){runtimeInstallThread_=GetCurrentThreadId();renderContext_=context;}
        if(context){Ptr<ID3D11Device> device;context->GetDevice(&device);AttachDevice(device.Get());}
        if(afw_native_execution::capture.Requested()||afw_direct::Requested())return false; // no legacy engine/private-CS controller hooks
        base_=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));query_=query;reportGpu_=reportGpu;discoveryEpoch_=discovery;traceHooks_=traceHooks;traceHealth_=traceHealth;
        computeTargets_=computeTargets;earlyHooks_=earlyHooks;sceneDrawHooks_=sceneDrawHooks;finishedScene_=finishedScene;
        if(computeRequested_&&(runtime_||IsolationClient::Mode())){
            computeReady_=createCS_&&computeTargets_&&afw_probe::ComputeReadObserver::AttachPolicy(context,ComputeBefore,ComputeAfter);
            if(!runtime_)SKSE::log::info("AFW DeferredEye V1 requested=1 ready={} scope=DeferredCompositeCS full_resolution_guard=GPU preparation=0 warp=0",computeReady_);
            if(burleyRequested_&&!runtime_)SKSE::log::info("AFW BurleyEye V1 requested=1 ready={} scope=Burley_only partner=passthrough copyback=original full_resolution_guard=GPU",computeReady_);
            if(!computeReady_){SKSE::log::error("AFW DeferredEye installation failed; comparison invalid");return false;}
            if(shadowRequested_&&!runtime_){
                shadowBase_=reinterpret_cast<uintptr_t>(GetModuleHandleW(L"CommunityShaders.dll"));
                shadowReady_=afw_shadow::AuditedImage(reinterpret_cast<const uint8_t*>(shadowBase_))&&
                    Hook(reinterpret_cast<void*>(shadowBase_+0x34fa80),reinterpret_cast<void*>(Shadow),reinterpret_cast<void**>(&shadowEye_));
                SKSE::log::info("AFW ShadowEye V1 requested=1 ready={} scope=engine_per_eye_raymarch live_stereo_sync_guard=1 exact_bytecode=1 preparation=0 warp=0",shadowReady_);
            }
        }
        // Exact audited entry bytes, including all argument-bearing helpers.
        const uint8_t drawBytes[]={0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x48,0x83,0xec,0x30};
        const uint8_t worldBytes[]={0x48,0x8b,0xc4,0x57,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x50};
        // SetDirtyStates has an existing CS entry detour. Verify the observed
        // native continuation, and CALL its current entry to preserve that chain.
        const uint8_t flushTail[]={0x48,0x8d,0x68,0xa1,0x48,0x81,0xec,0xb8,0,0,0};
        if(std::memcmp(reinterpret_cast<void*>(base_+0xdbdd00),drawBytes,sizeof(drawBytes))||
            std::memcmp(reinterpret_cast<void*>(base_+0xdbde30),drawBytes,sizeof(drawBytes))||
            std::memcmp(reinterpret_cast<void*>(base_+0xdc2e76),flushTail,sizeof(flushTail))||
            std::memcmp(reinterpret_cast<void*>(base_+0x1323b10),worldBytes,sizeof(worldBytes))){SKSE::log::warn("AFW EngineEye audited entry mismatch; disabled");return false;}
        if(sceneRequested_){
            // Both accumulator phases are needed: 12ff050 dispatches slot 2A
            // (opaque groups), 12ff0e0 dispatches slot 2B (later groups).
            const uint8_t preBytes[]={0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9};
            const uint8_t postBytes[]={0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x83,0xb9,0x78,0x01,0,0,0};
            // Direct callees in the two accumulator phases. Both save the
            // stereo flag, set native mono, then restore their saved value.
            // Preserve all arguments and the second routine's uint32 return.
            const uint8_t nativePreBytes[]={0x48,0x8b,0xc4,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0xc0,0x01,0,0};
            const uint8_t nativePostBytes[]={0x48,0x8b,0xc4,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x60};
            const auto table=reinterpret_cast<uintptr_t*>(base_+0x18fd880);
            auto* contextTable=context?*reinterpret_cast<void***>(context):nullptr;
            sceneReady_=contextTable&&computeReady_&&(runtime_||IsolationClient::Mode())&&table[0x2a]==base_+0x13092f0&&table[0x2b]==base_+0x1309360&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x13092f0),preBytes,sizeof(preBytes))&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x1309360),postBytes,sizeof(postBytes))&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x1324000),nativePreBytes,sizeof(nativePreBytes))&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x1332360),nativePostBytes,sizeof(nativePostBytes))&&
                Hook(reinterpret_cast<void*>(base_+0xdc2e70),reinterpret_cast<void*>(SceneFlush),reinterpret_cast<void**>(&flush_))&&
                Hook(reinterpret_cast<void*>(base_+0x13092f0),reinterpret_cast<void*>(PreScene),reinterpret_cast<void**>(&preScene_))&&
                Hook(reinterpret_cast<void*>(base_+0x1309360),reinterpret_cast<void*>(PostScene),reinterpret_cast<void**>(&postScene_))&&
                Hook(reinterpret_cast<void*>(base_+0x1324000),reinterpret_cast<void*>(NativeMonoPre),reinterpret_cast<void**>(&nativePre_))&&
                Hook(reinterpret_cast<void*>(base_+0x1332360),reinterpret_cast<void*>(NativeMonoPost),reinterpret_cast<void**>(&nativePost_))&&
                SceneBindings::Attach(context,SceneBinding,runtime_)&&
                afw_probe::ComputeReadObserver::AttachStateGuard(context,SceneCompute);
            SKSE::log::info("AFW SceneEye V2 requested=1 ready={} scope=world_accumulator_pre_and_post control=native_state_flush camera_slots=preserved shader_guard=bound_pair outside=V45_helpers binding_check=post_flush_and_draw binding_entries=dynamic native_regions=guarded build=V52",sceneReady_);
            if(!sceneReady_)return false;
        }
        if(!Hook(reinterpret_cast<void*>(base_+0xdbdd00),reinterpret_cast<void*>(DrawStatic),reinterpret_cast<void**>(&draw_))||
            !Hook(reinterpret_cast<void*>(base_+0xdbde30),reinterpret_cast<void*>(DrawDynamicIndices),reinterpret_cast<void**>(&dynamic_))||
            !Hook(reinterpret_cast<void*>(base_+0x1323b10),reinterpret_cast<void*>(RenderWorld),reinterpret_cast<void**>(&world_))) {
            SKSE::log::warn("AFW EngineEye hook installation failed; control remains disabled");return false;
        }
        if((blurRequested_||runtime_)&&!frameProfile_&&!(runtime_&&runtimeProfile_)&&!finishedPipeline_){
            const uint8_t playerBytes[]={0x48,0x8b,0xc4,0x89,0x50,0x10,0x55,0x56,0x57,0x41,0x54};
            if(std::memcmp(reinterpret_cast<void*>(base_+0x5b9330),playerBytes,sizeof(playerBytes))||
                !Hook(reinterpret_cast<void*>(base_+0x5b9330),reinterpret_cast<void*>(RenderPlayerView),reinterpret_cast<void**>(&playerView_))){
                ObserverFailed("blur_player_scope_install");return false;
            }
        }
        if(frameProfile_||(runtime_&&runtimeProfile_)||finishedPipeline_){
            // Shadow masks already has a CS entry jump. MinHook retains that
            // chain; audit its native continuation after the overwritten bytes.
            const uint8_t playerBytes[]={0x48,0x8b,0xc4,0x89,0x50,0x10,0x55,0x56,0x57,0x41,0x54};
            const uint8_t depthBytes[]={0x41,0x56,0x48,0x83,0xec,0x50,0x48,0xc7,0x44,0x24,0x30,0xfe,0xff,0xff,0xff};
            const uint8_t shadowTail[]={0x0f,0xb6,0xf9,0xe8,0x02,0xb1,0xfa,0xff,0x84,0xc0};
            const uint8_t lightBytes[]={0x48,0x8b,0xc4,0x56,0x57,0x41,0x56,0x48,0x83,0xec,0x50};
            const uint8_t firstBytes[]={0x4c,0x8b,0xdc,0x53,0x55,0x56,0x57,0x41,0x56,0x41,0x57};
            const uint8_t waterBytes[]={0x40,0x55,0x56,0x57,0x48,0x83,0xec,0x50};
            frameHooksReady_=(runtime_||IsolationClient::FrameTraceAvailable())&&(!earlyRequested_||IsolationClient::EarlyEyeAvailable())&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x5b9330),playerBytes,sizeof(playerBytes))&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x1323250),depthBytes,sizeof(depthBytes))&&
                *reinterpret_cast<uint8_t*>(base_+0x1323680)==0xe9&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x1323686),shadowTail,sizeof(shadowTail))&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x1323740),lightBytes,sizeof(lightBytes))&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x13218c0),firstBytes,sizeof(firstBytes))&&
                !std::memcmp(reinterpret_cast<void*>(base_+0x5b9c00),waterBytes,sizeof(waterBytes))&&
                Hook(reinterpret_cast<void*>(base_+0x1323250),reinterpret_cast<void*>(RenderDepth),reinterpret_cast<void**>(&depthView_))&&
                Hook(reinterpret_cast<void*>(base_+0x1323680),reinterpret_cast<void*>(RenderShadowMasks),reinterpret_cast<void**>(&shadowMasks_))&&
                Hook(reinterpret_cast<void*>(base_+0x1323740),reinterpret_cast<void*>(RenderLightProjection),reinterpret_cast<void**>(&lightProjection_))&&
                Hook(reinterpret_cast<void*>(base_+0x13218c0),reinterpret_cast<void*>(RenderFirstPerson),reinterpret_cast<void**>(&firstPerson_))&&
                Hook(reinterpret_cast<void*>(base_+0x5b9c00),reinterpret_cast<void*>(RenderWater),reinterpret_cast<void**>(&waterView_))&&
                Hook(reinterpret_cast<void*>(base_+0x5b9330),reinterpret_cast<void*>(RenderPlayerView),reinterpret_cast<void**>(&playerView_));
            if(frameProfile_)traceHooksReady_=frameHooksReady_;
            if(frameProfile_)SKSE::log::info("AFW FrameScope V1 requested=1 ready={} entry=player_view scope=depth_shadow_masks_light_projection_world_first_person_water timestamps=native_player_timer state_changes=0 start_status=V3 exclusive_owner=1 build=V53",frameHooksReady_);
            if(earlyRequested_)SKSE::log::info("AFW EarlyEye V1 ready={} selection=before_depth consume=compositor_begin scope=diagnostic depth_suppression={} audit={} build=V54",frameHooksReady_,depthRequested_?1:0,depthRequested_?"qualified_draw_receipts":"bound_draw_state");
            if(depthRequested_&&!finishedPipeline_)SKSE::log::info("AFW DepthEye V1 ready={} scope=main_depth_accumulator families=Utility_DistantTree world=scene_all_phases depth=ABBA timing=coarse_without_depth_audit preparation=0 warp=0 build=V54",frameHooksReady_&&sceneReady_);
            if(vegetationRequested_&&!finishedPipeline_)SKSE::log::info("AFW VegetationEye V1 ready={} scope=world_scene_color families=Grass_DistantTree slot=9 depth=stereo world=scene_all_phases vegetation=ABBA build=V55",frameHooksReady_&&sceneReady_);
            if(!frameHooksReady_){ObserverFailed("frame_scope_install");return false;}
        }
        if(runtime_&&runtimeProfile_){
            const bool ready=frameHooksReady_&&afw_probe::ComputeReadObserver::AttachProfiler(context,RuntimeComputeBefore,RuntimeComputeAfter)&&
                afw_probe::FinalColorHooks::AttachProfiler(true,context,RuntimeFinal)&&afw_probe::TransferObserver::Attach(context)&&
                afw_probe::ColorClearObserver<>::AttachProfiler(context)&&afw_probe::DepthClearObserver<>::AttachProfiler(context);
            runtimeProfilerReady_=ready;
            SKSE::log::info("AFW RenderPass V79 ready={} diagnosticOnly=1 coreMarkersUnchanged=1 policyChanges=0 computeIdentity=requested_shader coarse=depth_shadow_light_world_first_water compute=all final=22 transfers=6 nativeCapture=4",ready);
            // A diagnostic installation failure rejects work samples only.
            // It cannot withdraw the accepted rendering/warp policy.
        }
        if(runtime_&&!finishedPipeline_)SKSE::log::info("AFW RuntimeEye V1 ready={} profile={} isolation=0 preparation=1 warp=1 control=current_bridge_frame scene={} vegetation={} blur={} depth=stereo lighting=stereo_for_native_player build=V72",
            sceneReady_&&computeReady_&&bool(playerView_),runtimeProfile_,sceneReady_,vegetationRequested_,blurRequested_);
        if(finishedPost_){
            const uint8_t bytes[]{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x55,0x48,0x8d,0x6c,0x24,0xa9};
            const bool ready=!std::memcmp(reinterpret_cast<void*>(base_+0x132c530),bytes,sizeof(bytes))&&
                Hook(reinterpret_cast<void*>(base_+0x132c530),reinterpret_cast<void*>(RenderFullScreen),reinterpret_cast<void**>(&fullScreen_));
            if(!ready){ObserverFailed("finished_final_scope_install");return false;}
            if(lazyPost_){
                const uint8_t prefix[]{0x40,0x53,0x48,0x83,0xec,0x20,0x80,0xb9,0xa1,0x01,0,0,0};
                if(std::memcmp(reinterpret_cast<void*>(base_+0x1374650),prefix,sizeof(prefix))||
                    !Hook(reinterpret_cast<void*>(base_+0x1374650),reinterpret_cast<void*>(UploadFullScreenParams),reinterpret_cast<void**>(&fullScreenParams_))){
                    lazyPost_=false;SKSE::log::warn("AFW LazyPost V124 ready=0 reason=parameter_helper_prefix_or_hook nativeTone=1");}
            }
            SKSE::log::info("AFW FinishedPost V118 ready=1 final=selected_with_seam_texel toneMap=retained exposure=retained bloom=retained shaderReplacement=0 samplingMapChanges=0");
        }
        installed_=true;SKSE::log::info("AFW EngineEye installed: sceneController={} camera state untouched; profile={}",sceneRequested_,profile_);
        if(finishedPipeline_)SKSE::log::info("AFW FinishedPipeline V113 ready={} control=armed_finished_eye world=scene_and_helpers depth=registered_main deferred=selected physicalEye=immutable UI=stereo post=retained output=offscreen",
            frameHooksReady_&&sceneReady_&&computeReady_);
        if(IsolationClient::Mode())SKSE::log::info("AFW EngineEye measurement mode=render_isolation baseline=native_stereo preparation=0 warp=0 scope={}",ScopeLabel());
        if(geometryRequested_)SKSE::log::info("AFW GeometryEye V1 requested={} ready=1 families=Effect_Water_Sky matching_shader_pairs=1 indexed_helpers_only={}",geometryRequested_,!sceneRequested_);
        if(!runtime_&&sceneRequested_)SKSE::log::info("AFW SceneCompare V1 order=V45_scene_scene_V45 blockFrames=256 after_primary=1 preparation=0 warp=0");
        if(sceneCoverageRequested_)SKSE::log::info("AFW SceneCoverage V1 order=native_scene_scene_native blockFrames=256 after_comparison=1 separate_from_benchmark=1");
        if(batchRequested_)SKSE::log::info("AFW Batch V1 masks=0,1,2,4,7,7,4,2,1,0 blockFrames=256 preparation=0 warp=0 baseline=V44");
        if(worldAuditRequested_)SKSE::log::info("AFW WorldWork V2 ready={} capacity=2048 scope=world_draws counts=issued unknown_indirect=explicit depth=stereo vegetation=V55 fourth=native_scene_scene_native timing=separate_frames build=V57",sceneReady_&&bool(sceneDrawHooks_));
        if(blurRequested_)SKSE::log::info("AFW Blur V3 ready={} kernels=exact_bytecode tiled=16x16 output=both_eyes matched=disabled compile=build_time axis=vertical scope=player_view identity=current_frame receipts=player_return constants=payload_minimum build=V59",computeReady_&&bool(playerView_));
        if(AttributionRequested())SKSE::log::info("AFW Attribution V2: independent subscribers; balanced eye quota=6; timer armed only for requested frames; residual before/after world separated");
        if(attribution_&&!frameProfile_&&IsolationClient::Mode()){
            const bool ready=createCS_&&IsolationClient::TraceAvailable();
            SKSE::log::info("AFW ComputeAttribution V1 requested=1 ready={} capacity=512 unknown=0 reflection=diagnostic_only timestamps=reused",ready);
            if(!ready)attribution_=false;
        }
        return true;
    }
};
}
