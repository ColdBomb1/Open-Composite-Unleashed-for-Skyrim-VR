#pragma once
#include "AFWRenderDetail.h"
#include <string_view>
#include <atomic>
#include "AFWMaterialOracle.h"
#include "AFWDepthTrial.h"
#include "AFWNativeSceneDepthClient.h"
#include "AFWNativeRuntimeLifecycle.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeMaterial.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeShadow.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeCoverage.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeHands.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeRuntimeContract.h"

namespace afw_probe {
// One request/process, automatically back to baseline. Material capture uses
// the 50s schedule; visible hands uses 146s, including 120s native composition.
// Persistent native hands reuses this rendering core, but has a separate,
// allocation-free lifetime: no experiment timer, capture, or GPU benchmark.
// Neither mode enables the pre-temporal/upscaler native-layer contract.
class NativeMaterialTrial {
    friend struct NativeMaterialTrialTestAccess;
    bool checked_=false,requested_=false,reported_=false,haveSequence_=false;
    bool diagnosticOwns_=false,runtimeBindingsChecked_=false;
    NativeRuntimeLifecycle runtime_;
    std::atomic<uint32_t> runtimeOwner_{0};
    std::atomic<bool> readinessMode_{false};
    uint64_t readinessEpoch_=0;
    ID3D11DeviceContext* frameContext_=nullptr; // identity only; engine owns it
    uint32_t frameEvidence_=0,completedEvidence_=0;
    bool visible_=false,finalColorCapture_=false;
    afw_native_hands::Visibility handVisibility_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> coverageDepth_;
    uint32_t sequence_=0;uint64_t frameDepthStart_=0,identity_=0;
    uint64_t framePlayerStart_=0,benchmarkPlayerStart_=0,benchmarkPlayerDraws_=0;
    unsigned frameClearMask_=0;
    afw_native_material::DrawFn draw_=nullptr;
    afw_native_coverage::DrawFn coverageDraw_=nullptr;
    afw_native_coverage::Pass coverage_;
    Microsoft::WRL::ComPtr<ID3D11Resource> coverageMain_;
    uint64_t coverageFailures_=0;
    uint64_t benchmarkCoverageDrawStart_=0,benchmarkCoverageResolveStart_=0,benchmarkCoverageDraws_=0,benchmarkCoverageResolves_=0;
    afw_scene_depth::PerfFn perf_=nullptr;
    afw_scene_depth::PerfControlFn perfControl_=nullptr;
    std::filesystem::path directory_;
    std::array<uint64_t,256> clearMasks_{};
    std::array<uint64_t,unsigned(afw_native_material::Reject::Count)> classifyRejects_{};
    std::array<std::string,8> clearReceipts_{};unsigned clearReceiptCount_=0;
    uint64_t ocRejected_=0;
    afw_native_shadow::Reader shadowReader_;
    afw_native_shadow::DrawFn shadowDraw_=nullptr;
    uint64_t frameShadowStart_=0,benchmarkShadowStart_=0,benchmarkShadowDraws_=0;
    std::array<uint64_t,unsigned(afw_native_shadow::Reject::Count)> shadowRejects_{};
    std::array<std::string,8> shadowReceipts_{};unsigned shadowReceiptCount_=0;
    void BeginFrame(uint32_t sequence) {
        haveSequence_=true;sequence_=sequence;frameDepthStart_=nativeSceneDepth.issued;
        framePlayerStart_=issued;clearValues={};frameClearMask_=0;frameShadowStart_=shadowIssued;
        coverageMain_.Reset();coverageDepth_.Reset();handVisibility_.Invalidate();
        frameContext_=nullptr;frameEvidence_=0;
    }
    void ReleaseNativeResources() {
        coverageMain_.Reset();coverageDepth_.Reset();shadowReader_.Reset();
        coverage_.Release();handVisibility_.Release();
        frameContext_=nullptr;frameEvidence_=0;
    }
    bool ResolveRuntimeBindings() {
        if(runtimeBindingsChecked_)return draw_&&coverageDraw_&&shadowDraw_;
        runtimeBindingsChecked_=true;
        const auto module=GetModuleHandleW(L"openvr_api.dll");
        if(!draw_&&module)draw_=reinterpret_cast<afw_native_material::DrawFn>(GetProcAddress(module,afw_native_material::DrawExport));
        if(!coverageDraw_&&module)coverageDraw_=reinterpret_cast<afw_native_coverage::DrawFn>(GetProcAddress(module,afw_native_coverage::DrawExport));
        if(!shadowDraw_&&module)shadowDraw_=reinterpret_cast<afw_native_shadow::DrawFn>(GetProcAddress(module,afw_native_shadow::DrawExport));
        // perf_/perfControl_ deliberately are not required or queried here.
        return draw_&&coverageDraw_&&shadowDraw_;
    }
public:
    // Shading-only trial: MRT1 is RG motion, overwritten by the original
    // player PS with blending disabled (Classify requires both RG writes).
    // Its untouched background is NOT certified as current world motion.
    // All seven shading buffers still require original game-clear evidence,
    // including preserved alpha channels; never manufacture a zero-MV clear.
    static constexpr unsigned RequiredClearMask=0xFD;
    DepthTrial timing;
    uint64_t issued=0,rejected=0,missingDepth=0,unsupportedDraw=0,playerCandidates=0,missingMaterialClear=0;
    uint64_t shadowIssued=0,shadowCandidates=0,shadowMissingDepth=0,shadowMissingClear=0,shadowUnsupported=0,shadowOCRejected=0;
    uint64_t shadowReaderObserved=0,shadowReaderAccepted=0;
    afw_native_material::ClearTracker materialClears;
    std::array<std::array<float,4>,8> clearValues{};
    size_t clearHookEntries=0;
    bool DiagnosticRequested() const {return diagnosticOwns_||requested_;}
    bool RuntimeConfigured() const {return runtime_.Configured();}
    auto RuntimePhase() const {return runtime_.Phase();}
    const char* RuntimeStateName() const {return runtime_.StateName();}
    const char* RuntimeFaultReason() const {return runtime_.FaultReason();}
    bool ReadinessMode() const {return readinessMode_.load(std::memory_order_acquire);}
    bool RuntimeThreadMatches() const {return runtimeOwner_.load(std::memory_order_acquire)==GetCurrentThreadId();}
    bool RuntimePriming() const {return ReadinessMode()&&runtime_.Phase()==NativeRuntimeLifecycle::State::Priming;}
    uint32_t RuntimeEvidence() const {return frameEvidence_;}
    uint32_t RuntimeCompletedEvidence() const {return completedEvidence_;}
    void ObserveRuntimeRenderer(ID3D11DeviceContext* ctx,uint32_t seq,uint64_t identity,bool originalsReady){
        if(!ReadinessMode()||!RuntimeThreadMatches()||DiagnosticRequested()||!runtime_.Live()||
            !originalsReady||seq!=sequence_||identity!=identity_||!identity||!ctx)return;
        if(frameContext_==ctx&&(frameEvidence_&NativeRuntimeLifecycle::Renderer))return;
        if(ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return;
        if(frameContext_&&frameContext_!=ctx){frameEvidence_=0;runtime_.Suspend();return;}
        frameContext_=ctx;frameEvidence_|=NativeRuntimeLifecycle::Renderer;
    }
    void ObserveRuntimePipeline(ID3D11DeviceContext* ctx,uint32_t seq,bool ready){
        if(!ReadinessMode()||!RuntimeThreadMatches()||seq!=sequence_||ctx!=frameContext_)return;
        if(ready)frameEvidence_|=NativeRuntimeLifecycle::Pipeline;
        else frameEvidence_&=~uint32_t(NativeRuntimeLifecycle::Pipeline);
    }
    void ObserveRuntimeFinal(ID3D11DeviceContext* ctx,uint32_t seq){
        if(ReadinessMode()&&RuntimeThreadMatches()&&seq==sequence_&&ctx==frameContext_&&
            (frameEvidence_&NativeRuntimeLifecycle::Pipeline))frameEvidence_|=NativeRuntimeLifecycle::FinalCopy;
    }
    bool Requested() const {return requested_||RuntimeConfigured();}
    bool Live() const {
        return DiagnosticRequested()?(requested_&&timing.phase!=DepthTrial::Finished&&timing.phase!=DepthTrial::Aborted):runtime_.Live();
    }
    bool Retain() const {return Live()&&(DiagnosticRequested()?timing.Retain():runtime_.Active());}
    bool RetainSceneDepth(ID3D11DeviceContext* ctx,uint32_t seq) const {
        // Depth must run before readiness can certify it. This only admits
        // depth-only Utility work; material/color retention still uses Retain().
        if(Retain())return true;
        return ReadinessMode()&&RuntimeThreadMatches()&&!DiagnosticRequested()&&RuntimePriming()&&
            ctx&&ctx==frameContext_&&seq==sequence_&&
            (frameEvidence_&(NativeRuntimeLifecycle::Renderer|NativeRuntimeLifecycle::Pipeline))==
                (NativeRuntimeLifecycle::Renderer|NativeRuntimeLifecycle::Pipeline);
    }
    bool Visible() const {return Retain()&&(!DiagnosticRequested()||visible_);}
    ID3D11Texture2D* LateColorCoverage(uint32_t sequence) const {
        return Visible()&&sequence==sequence_?coverage_.Mask(sequence):nullptr;
    }
    bool FinalColorCapture() const {return requested_&&finalColorCapture_&&Live();}
    bool TechniqueHooksReady(bool gameplay) const {
        // V2 binds only after a compositor-thread renderer witness; V1 retains
        // timed qualification. Loading may issue Setup on a different thread.
        // Both the probe and Fog lease must obey this gate, even for an armed
        // final-color capture whose selected frames have not started yet.
        if(!DiagnosticRequested())return gameplay&&Live()&&runtime_.HooksReady();
        return gameplay && Live() && (visible_ || finalColorCapture_) &&
            (timing.phase==DepthTrial::Baseline || timing.phase==DepthTrial::StereoDepth ||
             timing.phase==DepthTrial::Diagnostics);
    }
    HRESULT ResolveHands(ID3D11DeviceContext* c,const afw_native_hands::RequestV1& r,afw_native_hands::ResultV1& o){
        o=afw_native_hands::ResultV1{};
        if(!Visible())return S_FALSE;
        const auto result=handVisibility_.Resolve(c,r,o);
        if(FAILED(result)&&!DiagnosticRequested())Abort("runtime_hand_visibility_resolve_failed");
        return result;
    }
    HRESULT ExtractHandsDepth(ID3D11DeviceContext* c,const afw_native_hands::ExtractRequestV1& r,afw_native_hands::ExtractResultV1& o){
        o=afw_native_hands::ExtractResultV1{};
        if(!Visible())return S_FALSE;
        // Optional optimization: failures retain the original extraction/resolve.
        return handVisibility_.Extract(c,r,o);
    }
    void Domain(uint64_t identity){
        if(identity_!=identity&&!DiagnosticRequested()&&RuntimeConfigured()){
            runtime_.Suspend();ReleaseNativeResources();
        }
        identity_=identity;
    }
    void Abort(const char* why){
        if(!DiagnosticRequested()&&RuntimeConfigured())runtime_.Fault(why);
        else timing.Abort(why);
    }
    HRESULT RuntimeControl(const afw_native_runtime::ControlV1& ctl,uint64_t nowMs=GetTickCount64(),
        uint64_t domainEpoch=0,uint32_t menuRecovery=0) noexcept {
        if(!afw_native_runtime::Valid(ctl)){
            runtime_.Fault("runtime_invalid_control");
            if(!DiagnosticRequested())ReleaseNativeResources();
            return E_INVALIDARG;
        }
        try {
            readinessMode_.store(domainEpoch!=0&&checked_&&!DiagnosticRequested(),std::memory_order_release);
            const auto previousOwner=runtimeOwner_.load(std::memory_order_acquire);
            if(ReadinessMode()&&previousOwner&&previousOwner!=GetCurrentThreadId()){
                runtime_.Suspend();ReleaseNativeResources();
            }
            runtimeOwner_.store(ctl.enabled&&ctl.eligible?GetCurrentThreadId():0,std::memory_order_release);
            uint32_t evidence=0;
            if(domainEpoch&&domainEpoch==readinessEpoch_&&haveSequence_&&ctl.sequence==sequence_+uint32_t(1)){
                evidence=frameEvidence_;
                if(frameContext_&&nativeSceneDepth.enabled&&!nativeSceneDepth.observerFailed&&
                    nativeSceneDepth.clearSequence==sequence_&&nativeSceneDepth.clearIdentity==identity_&&
                    nativeSceneDepth.clearContext==frameContext_&&nativeSceneDepth.issued>frameDepthStart_)
                    evidence|=NativeRuntimeLifecycle::Depth;
            }
            readinessEpoch_=domainEpoch;
            completedEvidence_=evidence;
            const auto generation=runtime_.Generation();
            const bool wasActive=runtime_.Active();
            // Legacy Control performs one-time marker discovery first. Never
            // opt in before it has ruled out diagnostic ownership. A finished
            // or failed diagnostic keeps precedence for the whole process.
            runtime_.Tick(ctl.sequence,ctl.enabled!=0,
                checked_&&!DiagnosticRequested()&&ctl.eligible!=0,identity_,nowMs,domainEpoch,
                checked_&&!DiagnosticRequested()?menuRecovery:0u,evidence);
            if(DiagnosticRequested())return S_FALSE; // leave timed resources alone
            if(generation!=runtime_.Generation()||(wasActive&&!runtime_.Active()))ReleaseNativeResources();
            if(runtime_.HooksReady()&&!ResolveRuntimeBindings())runtime_.Fault("runtime_required_export_missing");
            if(runtime_.Live()&&nativeSceneDepth.observerFailed)runtime_.Fault("runtime_depth_observer_failed");
            if(runtime_.Faulted()){ReleaseNativeResources();return S_FALSE;}
            if(!runtime_.Live())return S_FALSE;
            if(!haveSequence_||sequence_!=ctl.sequence||generation!=runtime_.Generation())BeginFrame(ctl.sequence);
            return runtime_.Active()?afw_native_runtime::NativeHandsActive:S_FALSE;
        }catch(...){runtime_.Fault("runtime_control_exception");ReleaseNativeResources();return E_FAIL;}
    }
    HRESULT RuntimeControl(const afw_native_runtime::ControlV2& ctl,uint64_t nowMs=GetTickCount64()) noexcept {
        if(!afw_native_runtime::Valid(ctl)) {
            runtime_.Fault("runtime_invalid_v2_control");
            if(!DiagnosticRequested())ReleaseNativeResources();
            return E_INVALIDARG;
        }
        return RuntimeControl(ctl.Legacy(),nowMs,ctl.domainEpoch,ctl.menuRecovery);
    }
    HRESULT Control(const afw_material::ControlV1& ctl,MaterialOracle& oracle) noexcept {
        if(!afw_material::Valid(ctl))return E_INVALIDARG;
        try {
            if(!checked_) {
                checked_=true;const auto root=std::filesystem::current_path();
                // A single startup scan, not part of RuntimeControl. Capture
                // requests own this process even if consumed/finished later.
                // Orphan native image markers also fail closed into baseline.
                for(const auto& p:std::filesystem::directory_iterator(root)) {
                    const auto name=p.path().filename().string();
                    if(p.path().extension()==".request"&&(name.starts_with("AFW")||
                       name=="NativeHandTrail.request"||name=="NativeFinalColor.request"))diagnosticOwns_=true;
                }
                visible_=std::filesystem::exists(root/"AFWNativeHands.request");
                const auto request=root/(visible_?"AFWNativeHands.request":"AFWNativeMaterial.request");
                if(std::filesystem::exists(request)) {
                    for(const auto& p:std::filesystem::directory_iterator(root))
                        if(p.path().extension()==".request" && p.path()!=request && p.path().filename().string().starts_with("AFW"))
                            throw std::runtime_error("conflicting_capture_request");
                    directory_=root/"AFWCaptures"/("NativeMaterial-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
                    std::filesystem::create_directories(directory_);std::filesystem::rename(request,directory_/"request-consumed.txt");
                    requested_=true;
                    if(visible_) {
                        timing.VisibleHands(true);
                        const auto finalRequest=root/"NativeFinalColor.request";
                        if(std::filesystem::exists(finalRequest)) {
                            std::filesystem::rename(finalRequest,directory_/"final-color-request-consumed.txt");
                            finalColorCapture_=true;
                            oracle.ArmFinalColorCandidate(directory_);
                        }
                    } else oracle.ArmCoverageCandidate(directory_);
                    const auto module=GetModuleHandleW(L"openvr_api.dll");
                    draw_=module?reinterpret_cast<afw_native_material::DrawFn>(GetProcAddress(module,afw_native_material::DrawExport)):nullptr;
                    coverageDraw_=module?reinterpret_cast<afw_native_coverage::DrawFn>(GetProcAddress(module,afw_native_coverage::DrawExport)):nullptr;
                    shadowDraw_=module?reinterpret_cast<afw_native_shadow::DrawFn>(GetProcAddress(module,afw_native_shadow::DrawExport)):nullptr;
                    perf_=module?reinterpret_cast<afw_scene_depth::PerfFn>(GetProcAddress(module,afw_scene_depth::PerfExport)):nullptr;
                    perfControl_=module?reinterpret_cast<afw_scene_depth::PerfControlFn>(GetProcAddress(module,afw_scene_depth::PerfControlExport)):nullptr;
                    if(!draw_ || !coverageDraw_ || !shadowDraw_ || !perf_ || !perfControl_)throw std::runtime_error("required_export_missing");
                }
            }
            if(!requested_){
                const auto result=oracle.Control(ctl);
                if(!oracle.Directory().empty())diagnosticOwns_=true;
                return result;
            }
            if(haveSequence_ && sequence_==ctl.sequence)return S_FALSE;
            BeginFrame(ctl.sequence);
            const auto old=timing.phase;
            if(nativeSceneDepth.observerFailed || !oracle.failure.empty())Abort("observer_or_capture_failed");
            timing.Tick(ctl.sequence,ctl.eligible!=0,identity_,nativeSceneDepth.issued,nativeSceneDepth.rejected,nativeSceneDepth.missingClear);
            if(old!=DepthTrial::StereoDepth && timing.phase==DepthTrial::StereoDepth){benchmarkPlayerStart_=issued;benchmarkShadowStart_=shadowIssued;}
            if(old==DepthTrial::StereoDepth && timing.phase!=old){benchmarkPlayerDraws_=issued-benchmarkPlayerStart_;benchmarkShadowDraws_=shadowIssued-benchmarkShadowStart_;}
            if(old!=DepthTrial::StereoDepth&&timing.phase==DepthTrial::StereoDepth){benchmarkCoverageDrawStart_=coverage_.totalDraws;benchmarkCoverageResolveStart_=coverage_.totalResolves;}
            if(old==DepthTrial::StereoDepth&&timing.phase!=old){benchmarkCoverageDraws_=coverage_.totalDraws-benchmarkCoverageDrawStart_;benchmarkCoverageResolves_=coverage_.totalResolves-benchmarkCoverageResolveStart_;}
            // Do not spend two large capture bundles on a candidate that never
            // executed. The small report below is the useful evidence instead.
            if(old==DepthTrial::StereoDepth && timing.phase==DepthTrial::Recovery && !benchmarkPlayerDraws_)
                Abort("no_native_material_draws_in_benchmark");
            if(old==DepthTrial::StereoDepth && timing.phase==DepthTrial::Recovery && !benchmarkShadowDraws_)
                Abort("no_native_shadow_draws_in_benchmark");
            if(old==DepthTrial::StereoDepth&&timing.phase==DepthTrial::Recovery&&coverageDraw_&&
               (!benchmarkCoverageResolves_||benchmarkCoverageDraws_!=benchmarkPlayerDraws_))Abort("incomplete_coverage_in_benchmark");
            if(old!=timing.phase)timing.SetPhaseTick(GetTickCount64());
            if(perfControl_)perfControl_(Live() && timing.phase>=DepthTrial::Warmup && timing.phase<=DepthTrial::Recovery);
            afw_scene_depth::PerformanceV1 p;
            if(perf_ && perf_(&p))timing.GpuSample(p.serial,p.beginTickMs,GetTickCount64(),p.gpuElapsedMs);
            if(!Live() && !reported_) {
                reported_=true;std::ofstream out(directory_/"performance.txt");
                out<<"experiment="<<(visible_?"native_hands_v9_visible":"native_player_materials_v8_original_write_coverage")<<"\nworld_color_skipping=1\nnative_layer_ready=0\n"
                   <<"test_phase_includes=stereo_scene_depth+original_shadow_mask+original_player_draws+original_downstream_shading+private_coverage_draws_and_resolve\nextra_material_clears=0\n"
                   <<"gpu_comparison=whole_candidate_vs_afw_baseline_not_isolated_shadow_cost\n"
                   <<"final_color_capture="<<finalColorCapture_<<"\ngpu_comparison_contains_capture_readback="<<finalColorCapture_<<'\n'
                   <<"required_material_clear_mask="<<RequiredClearMask<<"\nbackground_motion_validated=0\n"
                   <<"player_candidates="<<playerCandidates<<"\nplayer_issued="<<issued<<"\nplayer_rejected="<<rejected
                   <<"\nbenchmark_player_draws="<<benchmarkPlayerDraws_<<"\nplayer_path_executed_in_benchmark="<<(benchmarkPlayerDraws_>0)
                   <<"\nplayer_missing_depth="<<missingDepth<<"\nplayer_unsupported_draw="<<unsupportedDraw
                   <<"\nplayer_missing_material_clear="<<missingMaterialClear
                   <<"\nmaterial_clear_hook_entries="<<clearHookEntries<<"\nmaterial_clear_observed="<<materialClears.observed
                   <<"\nmaterial_clear_accepted="<<materialClears.accepted<<"\nmaterial_clear_predicated="<<materialClears.predicated
                   <<"\nmaterial_clear_unsupported="<<materialClears.unsupported<<"\nmaterial_clear_overflows="<<materialClears.overflows
                   <<"\nplayer_oc_rejected="<<ocRejected_<<'\n';
                out<<"coverage_draws="<<coverage_.totalDraws<<"\ncoverage_resolves="<<coverage_.totalResolves
                   <<"\nbenchmark_coverage_draws="<<benchmarkCoverageDraws_<<"\nbenchmark_coverage_resolves="<<benchmarkCoverageResolves_
                   <<"\ncoverage_private_clears="<<coverage_.totalClears<<"\ncoverage_failures="<<coverageFailures_
                   <<"\ncoverage_private_bytes="<<coverage_.Bytes()<<"\ncoverage_final_visibility_certified=0\n";
                out<<"visible_hand_trial="<<visible_<<"\nhand_visibility_snapshots="<<handVisibility_.snapshots
                   <<"\nhand_visibility_resolves="<<handVisibility_.resolves<<"\nhand_visibility_private_bytes="<<handVisibility_.Bytes()<<'\n';
                out<<"shadow_candidates="<<shadowCandidates<<"\nshadow_issued="<<shadowIssued<<"\nbenchmark_shadow_draws="<<benchmarkShadowDraws_
                   <<"\nshadow_reader_observed="<<shadowReaderObserved<<"\nshadow_reader_accepted="<<shadowReaderAccepted
                   <<"\nshadow_last_reader_identity="<<shadowReader_.Identity()
                   <<"\nshadow_missing_depth="<<shadowMissingDepth<<"\nshadow_missing_clear="<<shadowMissingClear
                   <<"\nshadow_unsupported="<<shadowUnsupported<<"\nshadow_oc_rejected="<<shadowOCRejected<<'\n';
                for(unsigned i=0;i<shadowRejects_.size();++i)if(shadowRejects_[i])out<<"shadow_classify_"<<i<<'='<<shadowRejects_[i]<<'\n';
                for(unsigned i=0;i<shadowReceiptCount_;++i)out<<"shadow_receipt="<<i<<'\n'<<shadowReceipts_[i];
                for(unsigned i=0;i<classifyRejects_.size();++i)if(classifyRejects_[i])out<<"classify_reject_"<<i<<'='<<classifyRejects_[i]<<'\n';
                for(unsigned i=0;i<256;++i)if(clearMasks_[i])out<<"clear_valid_mask_"<<i<<'='<<clearMasks_[i]<<'\n';
                for(unsigned i=0;i<clearReceiptCount_;++i)out<<"clear_receipt="<<i<<'\n'<<clearReceipts_[i];
                out<<timing.Report();
                if(timing.phase==DepthTrial::Aborted)oracle.Stop("native_material_trial_aborted");
            }
            // Final-color observation runs on the SAME visible native-hands
            // candidate. It never requests an extra native world-color frame.
            auto captureControl=ctl;
            if(finalColorCapture_)captureControl.eligible=ctl.eligible && Retain();
            const auto selected=(!visible_ || finalColorCapture_)?oracle.Control(captureControl):S_FALSE;
            if(!Retain()){shadowReader_.Reset();coverage_.Release();handVisibility_.Release();}
            if(selected==S_OK) {
                if(!Retain() || (finalColorCapture_ ? timing.phase!=DepthTrial::StereoDepth : !timing.Observe())) {
                    Abort("capture_outside_candidate_phase");oracle.Stop("capture_outside_candidate_phase");return S_FALSE;
                }
                return visible_?afw_material::NativeHandsVisible:afw_material::NativeMaterialCapture;
            }
            return Retain()?(visible_?afw_material::NativeHandsVisible:afw_material::NativeMaterialActive):S_FALSE;
        } catch(const std::exception& e){diagnosticOwns_=true;Abort(e.what());oracle.Stop(e.what());return E_FAIL;}
          catch(...){diagnosticOwns_=true;Abort("trial_exception");oracle.Stop("trial_exception");return E_FAIL;}
    }
    bool TryShadow(ID3D11DeviceContext* c,uint32_t sequence,uint64_t identity,bool utility,const ObservedDraw& d){
        if(!Retain()||!utility||!shadowDraw_||nativeSceneDepthIssuing||sequence!=sequence_||!shadowReader_.Bound(c,sequence,identity))return false;
        ++shadowCandidates;
        // Only direct original callbacks; never inspect/replay indirect GPU args.
        if(!d.original||!d.count||d.kind==ObservedDraw::Kind::IndexedIndirect||d.kind==ObservedDraw::Kind::Indirect){++shadowUnsupported;return false;}
        const auto& z=nativeSceneDepth;
        if(z.observerFailed||identity!=z.clearIdentity||sequence!=z.clearSequence||c!=z.clearContext||z.issued<=frameDepthStart_){++shadowMissingDepth;return false;}
        afw_native_shadow::RequestV1 r;r.sequence=sequence;r.mainDepthIdentity=identity;r.shadowIdentity=shadowReader_.Identity();
        struct Call{ID3D11DeviceContext* c;const ObservedDraw* d;} call{c,&d};r.user=&call;
        r.draw=[](void* u){const auto& a=*static_cast<Call*>(u);
            struct Guard{Guard(){++nativeSceneDepthIssuing;}~Guard(){--nativeSceneDepthIssuing;}}guard;
            DrawObserverGuard observer;a.d->Replay(a.c);};
        const auto reason=shadowReader_.Classify(c,r);
        if(requested_&&shadowReceiptCount_<shadowReceipts_.size() && !shadowRejects_[unsigned(reason)]){
            Microsoft::WRL::ComPtr<ID3D11DepthStencilState> state;UINT ref{};c->OMGetDepthStencilState(&state,&ref);
            D3D11_DEPTH_STENCIL_DESC ds{};if(state)state->GetDesc(&ds);
            std::ostringstream s;s<<"seq="<<sequence<<" reason="<<unsigned(reason)<<" kind="<<unsigned(d.kind)<<" count="<<d.count<<" instances="<<d.instances
                <<" depth_state_default="<<(!state)<<" depth_enable="<<ds.DepthEnable<<" depth_write="<<ds.DepthWriteMask<<" depth_func="<<ds.DepthFunc
                <<" stencil_enable="<<ds.StencilEnable<<" stencil_write_mask="<<unsigned(ds.StencilWriteMask)<<'\n';shadowReceipts_[shadowReceiptCount_++]=s.str();
        }
        ++shadowRejects_[unsigned(reason)];
        if(reason!=afw_native_shadow::Reject::None)return false;
        afw_native_material::Targets target;target.resources[0]=shadowReader_.Resource();
        if(!(materialClears.ValidMask(c,sequence,target)&1)){++shadowMissingClear;return false;}
        if(shadowDraw_(c,&r)!=S_OK){++shadowOCRejected;return false;}
        ++shadowIssued;return true;
    }
    bool Try(ID3D11DeviceContext* c,uint32_t sequence,uint64_t identity,bool player,const ObservedDraw& d) {
        if(!Retain() || !player || !draw_ || nativeSceneDepthIssuing || sequence!=sequence_)return false;
        ++playerCandidates;
        // This first candidate covers the original two-instance opaque player
        // material draws proven by the previous replay. Never infer stereo
        // geometry from index counts, indirect arguments or a recycled ID.
        if(!d.original || d.kind!=ObservedDraw::Kind::IndexedInstanced || d.instances!=2 || d.firstInstance) {++unsupportedDraw;return false;}
        const auto& depth=nativeSceneDepth;
        if(depth.observerFailed || !identity || identity!=depth.clearIdentity || sequence!=depth.clearSequence ||
           c!=depth.clearContext || depth.issued<=frameDepthStart_) {++missingDepth;return false;}
        afw_native_material::Targets targets;
        const auto classification=afw_native_material::Classify(c,identity,targets);
        if(classification!=afw_native_material::Reject::None){++classifyRejects_[unsigned(classification)];++rejected;return false;}
        const unsigned clearMask=materialClears.ValidMask(c,sequence,targets);
        if(!clearMasks_[clearMask]++ && requested_ && clearMask!=255 && clearReceiptCount_<clearReceipts_.size())
            clearReceipts_[clearReceiptCount_++]=materialClears.Report(c,sequence,targets);
        if((clearMask&RequiredClearMask)!=RequiredClearMask){++missingMaterialClear;return false;}
        ++shadowReaderObserved;
        if(shadowReader_.Observe(c,sequence,identity,targets.width,targets.height))++shadowReaderAccepted;
        struct Call {ID3D11DeviceContext* c;const ObservedDraw* d;bool capture=false,coverage=false;} call{c,&d,requested_};
        afw_native_material::RequestV1 r;r.sequence=sequence;r.mainDepthIdentity=identity;r.user=&call;
        r.draw=[](void* user){const auto& a=*static_cast<Call*>(user);
            struct Guard {Guard(){++nativeSceneDepthIssuing;}~Guard(){--nativeSceneDepthIssuing;}} guard;
            DrawObserverGuard observer;
            if(a.capture&&!a.coverage)materialOracle.BeforePlayerMaterial(a.c,a.d->count,a.d->instances,a.d->start,a.d->base,a.d->firstInstance);
            a.d->Replay(a.c);};
        {afw_render_detail::Scope profile(c,afw_runtime::GameNativeCapture,1);
            if(draw_(c,&r)!=S_OK){++ocRejected_;++rejected;return false;}}
        frameClearMask_=issued==framePlayerStart_?clearMask:(frameClearMask_&clearMask);
        for(unsigned i=0;i<8;++i)clearValues[i]=materialClears.Value(targets.resources[i].Get());
        ++issued;
        if(coverageDraw_){
            afw_render_detail::Scope profile(c,afw_runtime::GameNativeCapture,2);
            call.coverage=true;afw_native_coverage::RequestV1 cr;
            bool prepared=false;
            // Do not report private sentinel clears as original game clears.
            {struct Guard{Guard(){++nativeSceneDepthIssuing;}~Guard(){--nativeSceneDepthIssuing;}}guard;
                prepared=coverage_.Prepare(c,r,targets.width,targets.height,cr);}
            const bool success=prepared&&coverageDraw_(c,&cr)==S_OK;
            coverage_.Issued(success);
            if(!success){++coverageFailures_;Abort("original_write_coverage_rejected");
                if(requested_)materialOracle.Stop("original_write_coverage_rejected");}
            else {
                coverageMain_=targets.resources[0];
                if(Visible()&&!coverageDepth_){
                    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> view;c->OMGetRenderTargets(0,nullptr,&view);
                    Microsoft::WRL::ComPtr<ID3D11Resource> z;if(view)view->GetResource(&z);
                    if(z)z.As(&coverageDepth_);
                }
            }
        }
        // The original material callback already ran: never fall back and draw
        // again if its separate private coverage diagnostic was rejected.
        return true;
    }
    void BeforeDispatch(ID3D11DeviceContext* c,UINT x,UINT y,UINT z){
        if(!Retain()||!coverageDraw_||!coverageMain_||coverage_.Mask(sequence_))return;
        Microsoft::WRL::ComPtr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);
        const GUID id{0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
        char name[512]{};UINT size=sizeof(name);
        if(!cs||FAILED(cs->GetPrivateData(id,&size,name)))return;
        const std::string_view label(name,(std::min)(size,UINT(sizeof(name))));
        if(label.find("SubsurfaceScattering\\SeparableSSSCS.hlsl")==std::string_view::npos&&
           label.find("SubsurfaceScattering/SeparableSSSCS.hlsl")==std::string_view::npos)return;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;c->CSGetShaderResources(0,1,&srv);
        Microsoft::WRL::ComPtr<ID3D11Resource> input;if(srv)srv->GetResource(&input);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;D3D11_TEXTURE2D_DESC d{};
        if(SUCCEEDED(coverageMain_.As(&tex)))tex->GetDesc(&d);
        if(input!=coverageMain_||x!=(d.Width+7)/8||y!=(d.Height+7)/8||z!=1||
           coverage_.Draws(sequence_)!=issued-framePlayerStart_||![&]{afw_render_detail::Scope profile(c,afw_runtime::GameNativeCapture,3);return coverage_.Resolve(c,sequence_);}()){
            ++coverageFailures_;Abort("coverage_boundary_or_resolve_rejected");
            if(requested_)materialOracle.Stop("coverage_boundary_or_resolve_rejected");return;
        }
        if(requested_)materialOracle.CaptureCoverage(c,sequence_,coverage_.Mask(sequence_),coverage_.Draws(sequence_));
        if(Visible()&&![&]{afw_render_detail::Scope profile(c,afw_runtime::GameNativeCapture,4);return handVisibility_.Snapshot(c,sequence_,identity_,coverage_.Mask(sequence_),coverageDepth_.Get());}()){
            ++coverageFailures_;Abort("hand_visibility_snapshot_rejected");
        }
    }
    std::string CaptureStatus(unsigned eye)const {
        std::ostringstream s;s<<"eye"<<eye<<"_candidate_player_draws="<<issued-framePlayerStart_
            <<"\neye"<<eye<<"_candidate_shadow_draws="<<shadowIssued-frameShadowStart_
            <<"\neye"<<eye<<"_candidate_shadow_reader_identity="<<shadowReader_.Identity()
            <<"\neye"<<eye<<"_candidate_depth_draws="<<nativeSceneDepth.issued-frameDepthStart_
            <<"\neye"<<eye<<"_candidate_coverage_draws="<<coverage_.Draws(sequence_)
            <<"\neye"<<eye<<"_candidate_clear_values_verified="<<(issued>framePlayerStart_ && frameClearMask_==255)
            <<"\neye"<<eye<<"_candidate_required_clear_mask="<<RequiredClearMask
            <<"\neye"<<eye<<"_candidate_observed_clear_mask="<<frameClearMask_
            <<"\neye"<<eye<<"_candidate_required_clear_values_verified="<<(issued>framePlayerStart_ && (frameClearMask_&RequiredClearMask)==RequiredClearMask)
            <<"\neye"<<eye<<"_candidate_background_motion_validated=0\n";
        for(unsigned i=0;i<8;++i){if(!(frameClearMask_&(1u<<i)))continue;s<<"eye"<<eye<<"_game_clear"<<i<<'=';
            for(unsigned j=0;j<4;++j)s<<(j?",":"")<<clearValues[i][j];s<<'\n';}
        return s.str();
    }
};
inline NativeMaterialTrial nativeMaterialTrial;
}
