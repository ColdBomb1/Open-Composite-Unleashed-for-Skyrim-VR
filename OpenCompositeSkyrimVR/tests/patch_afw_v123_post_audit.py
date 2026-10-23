"""One-shot byte-preserving instrumentation of the render-only post boundary."""
from pathlib import Path

ROOT=Path(__file__).resolve().parents[2]

def edit(name,changes):
    p=ROOT/name;b=p.read_bytes()
    for before,after in changes:
        before=before.encode();after=after.replace('\n','\r\n').encode()
        assert b.count(before)==1,(name,before[:100],b.count(before))
        b=b.replace(before,after)
    p.write_bytes(b)

backend='OpenCompositeSkyrimVR/OpenOVR/Compositor/dx11compositor.cpp'
edit(backend,[
 ('#include "AFWRenderOnly.h"','#include "AFWRenderOnly.h"\n#include "AFWPostAuditContract.h"'),
 ('static bool FinishedEyeLiveActive(){',r'''static bool PostAuditRequested(){
    static const bool requested=[]{wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/afw_post_audit::Request,error)&&!error;}();
    return RenderOnlyRequested()&&requested;
}
static std::array<uint32_t,128> s_postAuditExcluded{};static uint32_t s_postAuditExcludedCount=0;
static bool PostAuditExcluded(uint32_t sequence){
    for(uint32_t i=0;i<s_postAuditExcludedCount;++i)if(s_postAuditExcluded[i]==sequence)return true;
    return false;
}
extern "C" __declspec(dllexport) bool __cdecl OCUAFWPostAuditQueryV1(
    ID3D11DeviceContext* context,afw_post_audit::State* state,bool exclude){
    using namespace afw_post_audit;
    if(!PostAuditRequested()||!context||!state||state->size!=sizeof(State)||state->version!=1)return false;
    *state={};state->complete=s_renderOnlySchedule.Complete();
    state->phase=s_renderOnlySchedule.Phase();state->mode=uint32_t(s_renderOnlySchedule.Current());
    state->ordinal=s_renderOnlySchedule.Frames()%512+1;
    if(state->complete)return true;
    if(!RenderOnlyEligible()||!s_renderOnlyTimingBegan||!s_pBridge||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    state->sequence=s_pBridge->afwControlSequence;state->eye=state->sequence&1u;
    if(!state->sequence||!Wants(state->ordinal))return false;
    if(exclude&&!PostAuditExcluded(state->sequence)){
        if(s_postAuditExcludedCount==s_postAuditExcluded.size())return false;
        s_postAuditExcluded[s_postAuditExcludedCount++]=state->sequence;
        OOVR_LOGF("AFW PostExclude V123 seq=%u phase=%u mode=%u ordinal=%u eye=%u",state->sequence,state->phase,state->mode,state->ordinal,state->eye);
    }
    return true;
}
static void EndPostAudit(){
    if(!PostAuditRequested())return;
    static afw_post_audit::EndFn end=nullptr;
    if(!end)if(auto m=GetModuleHandleW(L"OpenCompositeInput.dll"))end=reinterpret_cast<afw_post_audit::EndFn>(GetProcAddress(m,afw_post_audit::EndExport));
    if(end)end();
}
static bool FinishedEyeLiveActive(){'''),
 ('totalMs=%.6f reference=ordinary_native settle=%u",\r\n                    r.sequence,afw_render_only::Name',
  'totalMs=%.6f reference=ordinary_native settle=%u postAudit=%u",\n                    r.sequence,afw_render_only::Name'),
 ('r.engine,r.boundaryCopies,r.reconstruction,r.uploads,r.total,unsigned(r.ordinal<=120));return;',
  'r.engine,r.boundaryCopies,r.reconstruction,r.uploads,r.total,unsigned(r.ordinal<=120),unsigned(PostAuditExcluded(r.sequence)));return;'),
 ('if(eye==0){s_renderOnlyPairSelected=false;',
  'if(eye==0){EndPostAudit();s_renderOnlyPairSelected=false;')
])

engine='OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWEngineEye.h'
edit(engine,[
 ('#include "AFWFinishedEyePost.h"','#include "AFWFinishedEyePost.h"\n#include "AFWPostAuditTimer.h"'),
 ('static void RuntimeCatalog(){\r\n        if(!RuntimeProfile(afw_runtime::Op::ReportReady))return;',
  'static void RuntimeCatalog(){if(RuntimeProfile(afw_runtime::Op::ReportReady))EmitCatalog();}\n    static void EmitCatalog(){'),
 ('    static bool ReadPolicy(afw_isolation::Frame& f){',r'''    static inline bool postAuditRequested_=false,postAuditHooksReady_=false,postAuditEmitted_=false;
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
    static bool ReadPolicy(afw_isolation::Frame& f){'''),
 ('        inPlayer_=true;\r\n        if(finishedPipeline_)WithdrawFinishedScene();',
  '        PreparePostAudit();\n        inPlayer_=true;\n        if(finishedPipeline_)WithdrawFinishedScene();'),
 ('struct Leave {~Leave(){if(runtimeStageSample_)afw_post_draw::catalog.EndFrame();',
  'struct Leave {~Leave(){EndPostAudit();if(runtimeStageSample_)afw_post_draw::catalog.EndFrame();'),
 ('    static void RenderWorld(bool a) {\r\n        if(inWorld_)',
  '    static void RenderWorld(bool a) {\n        struct PostLeave {bool outer;~PostLeave(){if(outer)BeginPostAudit();}} postLeave{!inWorld_};\n        if(inWorld_)'),
 ('    static bool FinishedPipelineRequested(){return finishedPipeline_;}',r'''    static void EndPostAudit(){
        if(!postAuditActive_||GetCurrentThreadId()!=owner_)return;
        postAuditActive_=false;postAuditTimer_.End();afw_post_draw::catalog.EndFrame();
        afw_render_detail::mark=nullptr;afw_draw_detail::active=nullptr;afw_copy_ledger::active=nullptr;afw_post_draw::method=nullptr;
    }
    static bool FinishedPipelineRequested(){return finishedPipeline_;}'''),
 ('        std::wstring path(exe);',
  '        markerError.clear();postAuditRequested_=finishedPost_&&std::filesystem::exists(std::filesystem::path(exe).parent_path()/afw_post_audit::Request,markerError)&&!markerError;\n        std::wstring path(exe);'),
 ('            depthRequested_=computeRequested_=sceneRequested_=vegetationRequested_=true;',
  '            catalogRequested_=postAuditRequested_;\n            depthRequested_=computeRequested_=sceneRequested_=vegetationRequested_=true;')
])

main='OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/Main.cpp'
edit(main,[('extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWPlayerMaskPolicyV1(',
 '''extern "C" __declspec(dllexport) void __cdecl OCUAFWPostAuditEndV1(){afw_engine::Controller::EndPostAudit();}

extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWPlayerMaskPolicyV1(''')])

print('V123 post audit attached; rendering policies unchanged; original bytes outside edits preserved.')
