"""Exact byte edits: preserve mixed line endings in the existing sources."""
from pathlib import Path
import re
ROOT = Path(__file__).resolve().parents[2]
if b'#include "AFWRenderOnly.h"' in (ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/dx11compositor.cpp').read_bytes():
    raise SystemExit('V122 already applied. Preserve current sources; do not replay this initial patch.')

def edit(path, replacements):
    p=ROOT/path; data=p.read_bytes()
    for old,new in replacements:
        pattern=b'\r?\n'.join(re.escape(line.encode()) for line in old.split('\n'))
        new=new.replace('\n','\r\n').encode()
        if data.count(new)==1: continue
        matches=list(re.finditer(pattern,data))
        if not matches and data.count(new)==1: continue
        assert len(matches)==1,(path,old[:100],len(matches))
        m=matches[0];data=data[:m.start()]+new+data[m.end():]
    p.write_bytes(data)

edit('OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeGeometryContract.h',[
    ('BeginSelectedEyeDepth,GetDepth};','BeginSelectedEyeDepth,GetDepth,BeginSelectedEyeRenderOnly};'),
    ('uint32_t(Operation::GetDepth)','uint32_t(Operation::BeginSelectedEyeRenderOnly)')])
edit('OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePipelineContract.h',[
    ('static_assert(sizeof(ReceiptV1)==80);','''static_assert(sizeof(ReceiptV1)==80);
// V1 remains unchanged for historical capture consumers. V2 certifies a closed
// observed prepass, including frames with no eligible Utility/tree draw.
inline constexpr char DepthExportName[]="OCUAFWFinishedEyePipelineV2";
struct ReceiptV2 {
    uint32_t byteSize=sizeof(ReceiptV2),version=2;
    ReceiptV1 frame;
    uint32_t depthClosed=0,depthObserverReady=0;
    uint64_t depthScopes=0,depthQualified=0,depthMono=0,depthRetained=0,depthRejected=0,depthFailures=0;
};
inline bool DepthCertified(const ReceiptV2& r){
    const auto& f=r.frame;
    return r.byteSize==sizeof(r)&&r.version==2&&f.byteSize==sizeof(f)&&f.version==1&&
        f.complete&&f.restored&&!f.failures&&f.depthCalls==1&&f.worldCalls==1&&
        r.depthClosed==1&&r.depthObserverReady==1&&!r.depthRejected&&!r.depthFailures&&
        r.depthQualified==r.depthMono&&r.depthMono==f.depthConfirmed&&
        (!r.depthQualified||r.depthScopes);
}
using ReadDepthFn=HRESULT(__cdecl*)(const afw_finished_geometry::RequestV1*,ReceiptV2*);
static_assert(sizeof(ReceiptV2)==144);''')])

edit('OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWFinishedEyeGeometry.h',[
    ('bool armed_=false,mono_=false,depthMode_=false,depthLease_=false,leased_=false,confirmed_=false;',
     'bool armed_=false,mono_=false,depthMode_=false,depthLease_=false,colorLease_=false,renderOnly_=false,leased_=false,confirmed_=false;'),
    ('saved_={};leased_=depthLease_=false;','saved_={};leased_=depthLease_=colorLease_=false;'),
    ('result.draws=draws_.data();result.count=count_;result.vertices=stream_.Count();return S_OK;',
     'result.draws=renderOnly_?nullptr:draws_.data();result.count=count_;result.vertices=renderOnly_?0:stream_.Count();return S_OK;'),
    ('depthMode_=request.operation==Operation::BeginSelectedEyeDepth;',
     'renderOnly_=request.operation==Operation::BeginSelectedEyeRenderOnly;\n            depthMode_=request.operation==Operation::BeginSelectedEyeDepth||renderOnly_;'),
    ('Lease();}\n            UINT size=0;',
     'Lease();}\n            if(renderOnly_){colorLease_=true;++count_;return;} // No stream-output shader or geometry retention.\n            UINT size=0;'),
    ('context==context_&&depthLease_){','context==context_&&(depthLease_||colorLease_)){'),
    ('(stream_.Bound()||depthLease_)?1:original;','(stream_.Bound()||depthLease_||colorLease_)?1:original;'),
    ('(stream_.Bound()||depthLease_)){','(stream_.Bound()||depthLease_||colorLease_)){')])

edit('OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWEngineEye.h',[
    ('static inline thread_local DepthCounts depthCounts_;','static inline thread_local DepthCounts depthCounts_;\n    static inline thread_local uint32_t finishedDepthClosed_=0;'),
    ('NativeFrameStage scope(afw_isolation::DepthPrepass);depthView_(a,b);',
     'NativeFrameStage scope(afw_isolation::DepthPrepass);depthView_(a,b);\n        if(finishedPipeline_&&inDepth_&&finishedFrame_.Active()&&!unexpected_&&!scene_.Active())++finishedDepthClosed_;'),
    ('else if(!began){began=true;SKSE::log::info("AFW FinishedPipeline V113 frame_begin seq={} eye={} bindingEntries={} backendReadiness=1",seq,eye,SceneBindings::Entries());}}',
     'else {depthCounts_={};finishedDepthClosed_=0;\n                            if(!began){began=true;SKSE::log::info("AFW FinishedPipeline V113 frame_begin seq={} eye={} bindingEntries={} backendReadiness=1",seq,eye,SceneBindings::Entries());}}}'),
    ('    static bool EarlyEyeRequested(){','''    static HRESULT FinishedDepthReceipt(const afw_finished_geometry::RequestV1& request,afw_finished_pipeline::ReceiptV2& result){
        result={};const auto hr=FinishedReceipt(request,result.frame);if(hr!=S_OK)return hr;
        result.depthClosed=finishedDepthClosed_;
        result.depthObserverReady=frameHooksReady_&&sceneReady_&&sceneDrawHooks_;
        result.depthScopes=depthCounts_.scopes;result.depthQualified=depthCounts_.qualified;
        result.depthMono=depthCounts_.mono;result.depthRetained=depthCounts_.retained;
        result.depthRejected=depthCounts_.rejected;result.depthFailures=depthCounts_.failures;
        return S_OK;
    }
    static bool EarlyEyeRequested(){''')])
edit('OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/Main.cpp',[
    ('extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWPlayerMaskPolicyV1(','''extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWFinishedEyePipelineV2(
    const afw_finished_geometry::RequestV1* request,afw_finished_pipeline::ReceiptV2* result)
{
    return request&&result ? afw_engine::Controller::FinishedDepthReceipt(*request,*result) : E_INVALIDARG;
}

extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWPlayerMaskPolicyV1(''')])

helper='''static void ObserveRenderOnly(ID3D11DeviceContext* context,unsigned eye,const vr::Texture_t* texture,
    const vr::VRTextureBounds_t* bounds,XrCompositionLayerProjectionView& layer,const OCBridgeResourceSnapshot& resources,bool ready,bool after=false)
{
    if(!RenderOnlyRequested())return;
    using namespace afw_render_only;using namespace afw_finished_geometry;
    static ControlFn geometry=nullptr;static afw_finished_pipeline::ReadDepthFn pipeline=nullptr;
    static unsigned observed=0;static UINT widths[2]{},heights[2]{};
    static std::array<XrFovf,2> fovs{};static bool announced=false;
    static uint32_t receiptEyes[2]{},lastLogPhase=~0u;
    if(!geometry||!pipeline)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll")){
        geometry=reinterpret_cast<ControlFn>(GetProcAddress(module,ExportName));
        pipeline=reinterpret_cast<afw_finished_pipeline::ReadDepthFn>(GetProcAddress(module,afw_finished_pipeline::DepthExportName));}
    const auto cancel=[&]{if(geometry){RequestV1 q;q.context=context;ResultV1 r;
        if(FAILED(geometry(&q,&r)))OOVR_ABORTF("AFW RenderOnly V122 could not restore selected renderer");}};
    const auto fail=[&](const char* reason){s_renderOnlyFailed=true;s_renderOnlyPairSelected=false;cancel();
        OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context);
        OOVR_LOGF("AFW RenderOnly V122 STOPPED frames=%u reason=%s",s_renderOnlySchedule.Frames(),reason);};
    if(!announced){announced=true;
        if(oovr_global_configuration.AFWEnabled()||oovr_global_configuration.AFWSourceCanvasTest()||
            oovr_global_configuration.AFWSourceInputsTest()||oovr_global_configuration.ASWEnabled()||
            oovr_global_configuration.DlssEnabled()||oovr_global_configuration.DlaaEnabled()||
            oovr_global_configuration.FsrEnabled()||oovr_global_configuration.FsrNativeAA()||
            oovr_global_configuration.CasEnabled()||oovr_global_configuration.InvertUsingShaders()||
            FinishedEyePresentRequested()||FinishedEyeCompareRequested()||NativeReferenceRequested()||!FinishedEyeEngineRequested()){
            fail("conflicting_configuration");return;}
        OOVR_LOG("AFW RenderCompare V122 phase=0 frames=0 mode=ordinary_native block=512 settle=120 completed=0");}
    if(s_renderOnlyFailed||s_renderOnlySchedule.Complete())return;
    const bool gameplay=ready&&resources.depthTexture&&s_pBridge&&s_pBridge->status==1&&
        !s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen&&!s_pBridge->isMenuOpen;
    if(!gameplay){s_renderOnlySchedule.Source(0,0,false);s_renderOnlyPairSelected=false;cancel();
        OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context);return;}
    if(!geometry||!pipeline){fail("producer_exports_missing");return;}
    const auto sequence=s_pBridge->afwControlSequence;const auto mode=s_renderOnlySchedule.Current();
    D3D11_TEXTURE2D_DESC d{};D3D11_BOX box{};
    if(eye>1||!texture||!SafeGetTextureDesc(static_cast<ID3D11Texture2D*>(texture->handle),&d)||
        !ResolveSubmittedTextureRegion(d,bounds,box)||d.Width%2||box.left!=eye*(d.Width/2)||box.top||
        box.right-box.left!=d.Width/2||box.bottom!=d.Height){fail("source_not_native_grid");return;}
    D3D11_TEXTURE2D_DESC depth{};resources.depthTexture->GetDesc(&depth);
    if(depth.Width!=d.Width||depth.Height!=d.Height){fail("depth_color_grid_mismatch");return;}
    if(!after){
        if(eye==0){s_renderOnlyPairSelected=false;s_renderOnlySequence=sequence;s_renderOnlyGeneration=resources.generation;
            s_renderOnlyMode=mode;
            if(mode!=Mode::Native){
                RequestV1 q;q.context=context;q.mainDepth=resources.depthTexture;q.sequence=sequence;q.sourceEye=sequence&1u;q.operation=Operation::Get;
                ResultV1 g;const auto gh=geometry(&q,&g);
                if(FAILED(gh)){fail("geometry_producer_failed");return;}
                if(gh==S_OK){afw_finished_pipeline::ReceiptV2 r;const auto hr=pipeline(&q,&r);const auto& f=r.frame;
                    if(hr!=S_OK||f.sequence!=sequence||f.eye!=(sequence&1u)||!afw_finished_pipeline::DepthCertified(r)||
                        !f.worldConfirmed||!f.deferredReduced||f.issuedGroups>=f.nativeGroups||g.vertices||g.draws){
                        OOVR_LOGF("AFW RenderOnly V122 invalid_receipt seq=%u eye=%u status=%08X closed=%u observer=%u qualified=%llu mono=%llu retained=%llu rejected=%llu failures=%llu depth=%llu world=%llu deferred=%llu",
                            sequence,sequence&1u,unsigned(hr),r.depthClosed,r.depthObserverReady,r.depthQualified,r.depthMono,r.depthRetained,r.depthRejected,r.depthFailures,f.depthConfirmed,f.worldConfirmed,f.deferredReduced);
                        fail("selected_pipeline_not_certified");return;}
                    s_renderOnlyPairSelected=true;
                    if(++receiptEyes[f.eye]<=2||sequence%128==0)OOVR_LOGF("AFW RenderReceipt V122 seq=%u eye=%u phase=%u depthClosed=%u depthObserver=%u depthQualified=%llu depthMono=%llu depthRetained=%llu depthRejected=%llu depthFailures=%llu world=%llu deferred=%llu nativeGroups=%llu issuedGroups=%llu playerColor=%u playerRetainedVertices=%u restored=%u",
                        sequence,f.eye,s_renderOnlySchedule.Phase(),r.depthClosed,r.depthObserverReady,r.depthQualified,r.depthMono,r.depthRetained,r.depthRejected,r.depthFailures,f.worldConfirmed,f.deferredReduced,f.nativeGroups,f.issuedGroups,g.count,g.vertices,f.restored);
                }
            }
            if(mode!=Mode::Native&&!s_renderOnlyPairSelected)OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context);
            if(OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::BeforeWarp,context,sequence,0))
                OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::AfterWarp,context,sequence,unsigned(s_renderOnlyPairSelected));
        }
        s_renderOnlySchedule.Source(sequence,eye,RenderOnlyEligible()&&s_renderOnlyTimingBegan&&
            (mode==Mode::Native||s_renderOnlyPairSelected));
        return;
    }
    auto& output=layer.subImage.imageRect;
    if(s_renderOnlyPairSelected&&eye!=unsigned(sequence&1u)&&mode==Mode::Blank)output={{0,0},{1,1}};
    const bool blank=s_renderOnlyPairSelected&&eye!=unsigned(sequence&1u)&&mode==Mode::Blank;
    if(output.offset.x||output.offset.y||output.extent.width!=LONG(blank?1:d.Width/2)||output.extent.height!=LONG(blank?1:d.Height)){
        fail("submitted_rectangle_mismatch");return;}
    const auto bit=1u<<eye;
    if(observed&bit){const auto& f=fovs[eye];
        if(widths[eye]!=d.Width/2||heights[eye]!=d.Height||f.angleLeft!=layer.fov.angleLeft||f.angleRight!=layer.fov.angleRight||
            f.angleUp!=layer.fov.angleUp||f.angleDown!=layer.fov.angleDown){fail("native_grid_or_projection_changed");return;}}
    else{widths[eye]=d.Width/2;heights[eye]=d.Height;fovs[eye]=layer.fov;observed|=bit;}
    if(observed==3){if(widths[0]!=widths[1]||heights[0]!=heights[1]){fail("unequal_source_grids");return;}s_renderOnlyReady=true;}
    const auto phase=s_renderOnlySchedule.Phase();
    if(phase!=lastLogPhase){lastLogPhase=phase;
        for(unsigned e=0;e<2;++e)if(observed&(1u<<e))OOVR_LOGF("AFW RenderOutput V122 phase=%u eye=%u source=%ux%u realOutput=%ux%u fov=%.9f,%.9f,%.9f,%.9f canvas=0 history=0 reconstruction=0 playerSO=0 partner=%s",
            phase,e,widths[e],heights[e],widths[e],heights[e],double(tanf(fovs[e].angleLeft)),double(tanf(fovs[e].angleRight)),double(tanf(fovs[e].angleUp)),double(tanf(fovs[e].angleDown)),mode==Mode::Blank?"black_1x1":mode==Mode::Solid?"gray_native_grid":"original");}
    if(s_renderOnlySchedule.Output(sequence,eye,RenderOnlyEligible())&&phase!=s_renderOnlySchedule.Phase())
        OOVR_LOGF("AFW RenderCompare V122 phase=%u frames=%u mode=%s block=512 settle=120 completed=%u partnerAllocations=%u",
            s_renderOnlySchedule.Phase(),s_renderOnlySchedule.Frames(),Name(s_renderOnlySchedule.Current()),unsigned(s_renderOnlySchedule.Complete()),s_renderOnlyPartner.Allocations());
    if(eye==1){RequestV1 q;q.context=context;q.mainDepth=resources.depthTexture;
        q.sequence=sequence+1u;q.sourceEye=q.sequence&1u;
        q.operation=RenderOnlyEligible()&&!s_renderOnlySchedule.Complete()&&s_renderOnlySchedule.Current()!=Mode::Native?
            Operation::BeginSelectedEyeRenderOnly:Operation::Cancel;
        ResultV1 r;if(FAILED(geometry(&q,&r))){fail("next_frame_arming_failed");return;}}
}

'''
edit('OpenCompositeSkyrimVR/OpenOVR/Compositor/dx11compositor.cpp',[
    ('#include "AFWNativeReference.h"','#include "AFWNativeReference.h"\n#include "AFWRenderOnly.h"'),
    ('static afw_finished_compare::Schedule s_finishedCompare;', '''static afw_finished_compare::Schedule s_finishedCompare;
static bool RenderOnlyRequested(){
    static const bool requested=[]{wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeRenderOnly.request",error)&&!error;}();
    return FinishedEyeLiveRequested()&&requested;
}
static afw_render_only::Schedule s_renderOnlySchedule;
static afw_render_only::Partner s_renderOnlyPartner;
static bool s_renderOnlyReady=false,s_renderOnlyFailed=false,s_renderOnlyTimingBegan=false,s_renderOnlyPairSelected=false;
static uint32_t s_renderOnlySequence=0;static uint64_t s_renderOnlyGeneration=0;
static afw_render_only::Mode s_renderOnlyMode=afw_render_only::Mode::Native;
static bool RenderOnlyEligible(){return s_renderOnlyReady&&!s_renderOnlyFailed&&s_pBridge&&s_pBridge->status==1&&
    !s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen&&!s_pBridge->isMenuOpen;}'''),
    ('(!FinishedEyeCompareRequested()||s_finishedCompare.CurrentAFW());',
     '(!FinishedEyeCompareRequested()||s_finishedCompare.CurrentAFW())&&\n    (!RenderOnlyRequested()||(!s_renderOnlyFailed&&!s_renderOnlySchedule.Complete()&&s_renderOnlySchedule.Current()!=afw_render_only::Mode::Native));'),
    ('return (FinishedEyePresentRequested()||NativeReferenceRequested())&&requested;',
     'return (FinishedEyePresentRequested()||NativeReferenceRequested()||RenderOnlyRequested())&&requested;'),
    ('            if(NativeReferenceRequested()){','''            if(RenderOnlyRequested()){
                OOVR_LOGF("AFW RenderTiming V122 sample seq=%u mode=%s phase=%u ordinal=%u valid=%u disjoint=%u markers=%u reason=%u engineMs=%.6f boundaryCopiesMs=%.6f reconstructionMs=%.6f uploadsMs=%.6f totalMs=%.6f reference=ordinary_native settle=%u",
                    r.sequence,afw_render_only::Name(afw_render_only::Schedule::At(r.phase)),r.phase,r.ordinal,unsigned(r.valid),unsigned(r.disjoint),r.bits,r.reason,
                    r.engine,r.boundaryCopies,r.reconstruction,r.uploads,r.total,unsigned(r.ordinal<=120));return;
            }
            if(NativeReferenceRequested()){'''),
    ('        if(NativeReferenceRequested()){\n            if(!NativeReferenceEligible()', '''        if(RenderOnlyRequested()){
            s_renderOnlyTimingBegan=false;
            if(!RenderOnlyEligible()||s_renderOnlySchedule.Complete()){s_finishedFrameTiming.Mark(Op::Cancel,context);return false;}
            s_renderOnlyTimingBegan=s_finishedFrameTiming.Begin(context,s_renderOnlySchedule.Current()!=afw_render_only::Mode::Native?1:0,s_renderOnlySchedule.Phase());
            return s_renderOnlyTimingBegan;
        }
        if(NativeReferenceRequested()){
            if(!NativeReferenceEligible()'''),
    ('    const bool marked=s_finishedFrameTiming.Mark(operation,context,sequence,eye);',
     '    if(RenderOnlyRequested()&&operation==Op::Cancel)s_renderOnlyTimingBegan=false;\n    const bool marked=s_finishedFrameTiming.Mark(operation,context,sequence,eye);\n    if(RenderOnlyRequested()&&operation==Op::Upload)s_renderOnlySchedule.Upload(sequence,eye);'),
    ('const bool collectPlayer = (oovr_global_configuration.AFWEnabled() || sourceInputCapture)',
     'const bool renderOnlyCollection=RenderOnlyRequested()&&!s_renderOnlyFailed&&!s_renderOnlySchedule.Complete()&&s_renderOnlySchedule.Current()!=afw_render_only::Mode::Native;\n\tconst bool collectPlayer = (oovr_global_configuration.AFWEnabled() || sourceInputCapture || renderOnlyCollection)'),
    ('policy.scopeOnly = collectPlayer && s_nativeRuntimeActive && s_nativeHandsVisible',
     'policy.scopeOnly = renderOnlyCollection || (collectPlayer && s_nativeRuntimeActive && s_nativeHandsVisible'),
    ('&& !(s_menuBoundaryActive && s_menuBoundaryActive(control.sequence));',
     '&& !(s_menuBoundaryActive && s_menuBoundaryActive(control.sequence)));'),
    ('control.nativeEyeBits = collectPlayer ? (safeToSkip ? (1u << renderEye) : 3u) : 0u;',
     'control.nativeEyeBits = collectPlayer ? (renderOnlyCollection?(1u << (control.sequence&1u)):(safeToSkip ? (1u << renderEye) : 3u)) : 0u;'),
    ('static void CaptureSourceCanvas(ID3D11Device* device,ID3D11DeviceContext* context,unsigned eye,',
     helper+'static void CaptureSourceCanvas(ID3D11Device* device,ID3D11DeviceContext* context,unsigned eye,'),
    ('    if(!isOverlay&&FinishedEyePresentRequested()&&s_pBridge){', '''    if(!isOverlay&&RenderOnlyRequested()&&s_renderOnlyPairSelected&&s_pBridge&&
        s_renderOnlySequence==s_pBridge->afwControlSequence&&s_currentEyeIdx!=(s_renderOnlySequence&1u)){
        if(!s_renderOnlyPartner.Write(context,imagesHandles[currentIndex].texture,static_cast<DXGI_FORMAT>(createInfo.format),
            s_renderOnlyGeneration,s_renderOnlyMode))OOVR_ABORTF("AFW RenderOnly V122 partner allocation/format mismatch");
        OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Upload,context,s_renderOnlySequence,s_currentEyeIdx);
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        OOVR_FAILED_XR_ABORT(xrReleaseSwapchainImage(chain,&release));return;
    }
    if(!isOverlay&&FinishedEyePresentRequested()&&s_pBridge){'''),
    ('oovr_global_configuration.AFWSourceCanvasTest() || NativeReferenceRequested() ||',
     'oovr_global_configuration.AFWSourceCanvasTest() || NativeReferenceRequested() || RenderOnlyRequested() ||'),
    ('    if(!isOverlay)ObserveNativeReference(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResourcesReady);',
     '    if(!isOverlay)ObserveRenderOnly(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResources,bridgeResourcesReady);\n    if(!isOverlay)ObserveNativeReference(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResourcesReady);'),
    ('    if(!isOverlay)ObserveNativeReference(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResourcesReady,true);',
     '    if(!isOverlay)ObserveRenderOnly(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResources,bridgeResourcesReady,true);\n    if(!isOverlay)ObserveNativeReference(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResourcesReady,true);')])
print('V122 exact-byte renderer, depth receipt, and benchmark edits applied.')
