// Actual persistent rendering core + cross-DLL reply contract. No replacement
// lifecycle and no game process needed. Compile standalone with the ordinary
// NativeMaterial test dependencies; --hardware --debug select the GPU driver.
#define NOMINMAX
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <thread>
#include "../src/AFWNativeMaterialTrial.h"
#include "../src/AFWLateColorCapture.h"
#include "../../../OpenCompositeSkyrimVR/DrvOpenXR/AFWHandTrailCapture.h"

using Microsoft::WRL::ComPtr;
namespace runtime=afw_native_runtime;
namespace probe=afw_probe;
static unsigned checks=0,unexpectedDraws=0,unexpectedPerfReads=0,unexpectedPerfControls=0;
static void Check(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
static void HR(HRESULT hr){if(FAILED(hr))throw std::runtime_error("D3D failure "+std::to_string(uint32_t(hr)));}
static HRESULT __cdecl DrawTrap(ID3D11DeviceContext*,const afw_native_material::RequestV1*){++unexpectedDraws;return E_FAIL;}
static HRESULT __cdecl CoverageTrap(ID3D11DeviceContext*,const afw_native_coverage::RequestV1*){++unexpectedDraws;return E_FAIL;}
static HRESULT __cdecl ShadowTrap(ID3D11DeviceContext*,const afw_native_shadow::RequestV1*){++unexpectedDraws;return E_FAIL;}
static bool __cdecl PerfTrap(afw_scene_depth::PerformanceV1*){++unexpectedPerfReads;return false;}
static void __cdecl PerfControlTrap(bool){++unexpectedPerfControls;}

namespace afw_probe {
struct NativeMaterialTrialTestAccess {
    static void Init(NativeMaterialTrial& t,bool discoveryDone=true){
        t.checked_=discoveryDone;t.runtimeBindingsChecked_=true;
        t.draw_=DrawTrap;t.coverageDraw_=CoverageTrap;t.shadowDraw_=ShadowTrap;
        t.perf_=PerfTrap;t.perfControl_=PerfControlTrap;
    }
    static void DiscoveryDone(NativeMaterialTrial& t){t.checked_=true;}
    static void MissingBindings(NativeMaterialTrial& t){t.draw_=nullptr;}
    static void Diagnostic(NativeMaterialTrial& t,bool requested,DepthTrial::Phase phase){
        t.diagnosticOwns_=true;t.requested_=requested;t.visible_=requested;t.timing.phase=phase;
    }
    static bool Snapshot(NativeMaterialTrial& t,ID3D11DeviceContext* c,uint32_t seq,
        uint64_t identity,ID3D11Texture2D* mask,ID3D11Texture2D* depth){
        return t.handVisibility_.Snapshot(c,seq,identity,mask,depth);
    }
    static uint64_t VisibilityBytes(const NativeMaterialTrial& t){return t.handVisibility_.Bytes();}
    static bool Untimed(const NativeMaterialTrial& t){
        return !t.requested_&&!t.reported_&&t.directory_.empty()&&!t.finalColorCapture_&&
            t.timing.phase==DepthTrial::Waiting&&t.timing.Report().empty()&&
            t.benchmarkPlayerDraws_==0&&t.benchmarkCoverageDraws_==0&&t.benchmarkCoverageResolves_==0;
    }
};
}

static HRESULT Tick(probe::NativeMaterialTrial& t,uint32_t seq,uint64_t now,
    bool enabled=true,bool eligible=true,unsigned eye=0){
    runtime::ControlV1 c;c.sequence=seq;c.sourceEye=eye;c.enabled=enabled;c.eligible=eligible;
    const auto hr=t.RuntimeControl(c,now);
    Check(runtime::CanActivate(c,hr,seq,enabled&&eligible)==(hr==runtime::NativeHandsActive),
        "core reply and independent OC activation disagree");
    Check(!runtime::CanActivate(c,hr,seq+1,enabled&&eligible),"old control reply activated next frame");
    Check(!runtime::CanActivate(c,hr,seq,false),"OC independent eligibility was bypassed");
    return hr;
}

static void CoreLifecycle(){
    using State=probe::NativeRuntimeLifecycle::State;
    probe::nativeSceneDepth.observerFailed=false;
    probe::NativeMaterialTrial t;probe::NativeMaterialTrialTestAccess::Init(t,false);t.Domain(0x1000);
    Check(Tick(t,1,0)==S_FALSE,"activated before legacy marker discovery");
    Check(t.RuntimePhase()==State::Waiting&&!t.TechniqueHooksReady(true),"undiscovered mode acquired hooks");
    probe::NativeMaterialTrialTestAccess::DiscoveryDone(t);
    Check(Tick(t,2,100)==S_FALSE&&t.RuntimePhase()==State::Warmup,"warmup missing after discovery");
    Check(!t.TechniqueHooksReady(true)&&!t.Visible()&&t.Live(),"warmup retention gate");
    Check(Tick(t,3,10099)==S_FALSE&&!t.TechniqueHooksReady(true),"warmup ended early");
    Check(Tick(t,4,10100)==S_FALSE&&t.RuntimePhase()==State::Priming,"priming boundary");
    Check(t.TechniqueHooksReady(true)&&!t.TechniqueHooksReady(false)&&!t.Retain(),"priming claimed visible retention");
    Check(Tick(t,5,18099)==S_FALSE,"priming ended early");
    Check(Tick(t,6,18100)==runtime::NativeHandsActive&&t.Visible()&&t.Retain(),"persistent activation missing");
    for(uint32_t i=7;i<27;++i)
        Check(Tick(t,i,18100+uint64_t(i-6)*60000,true,true,i%2)==runtime::NativeHandsActive,
            "persistent mode expired on former diagnostic deadline");
    Check(probe::NativeMaterialTrialTestAccess::Untimed(t),"persistent mode entered benchmark/capture/report path");
    Check(Tick(t,26,1500000,true,false)==S_FALSE&&!t.Visible()&&!t.Live(),"same-sequence menu did not revoke retention/observer lifetime");
    Check(t.RuntimePhase()==State::Waiting&&!t.TechniqueHooksReady(true),"menu kept Fog owner gate active");
    Check(Tick(t,27,1500010)==S_FALSE&&t.RuntimePhase()==State::Warmup,"resume skipped new qualification");
    Check(Tick(t,28,1510010)==S_FALSE&&t.TechniqueHooksReady(true),"resume priming missing");
    Check(Tick(t,29,1518010)==runtime::NativeHandsActive,"resume activation missing");
    t.Domain(0x2000);
    Check(!t.Retain()&&!t.Visible(),"new Setup depth identity was active before next control");
    Check(Tick(t,30,1518020)==S_FALSE&&!t.Visible()&&t.RuntimePhase()==State::Warmup,
        "new depth resource inherited active retention");
    Check(Tick(t,31,1536020)==runtime::NativeHandsActive,"new resource did not requalify");
    Check(Tick(t,31,1536021,false)==S_FALSE&&!t.Live()&&!t.RuntimeConfigured(),"same-sequence disable ignored");
    Check(Tick(t,32,1536030)==S_FALSE,"re-enable reused prior qualification");
    Check(Tick(t,33,1554030)==runtime::NativeHandsActive,"re-enabled mode did not activate");
    t.Abort("integration_hook_failure");
    Check(!t.Live()&&!t.Retain()&&!t.TechniqueHooksReady(true),"runtime fault left rendering active");
    Check(Tick(t,34,1554040,false)==S_FALSE&&Tick(t,35,1600000)==S_FALSE,"option toggle cleared sticky fault");
    Check(std::string(t.RuntimeFaultReason())=="integration_hook_failure","fault reason lost");

    probe::NativeMaterialTrial bad;probe::NativeMaterialTrialTestAccess::Init(bad);bad.Domain(0x1000);
    Tick(bad,1,0);Check(Tick(bad,2,18000)==runtime::NativeHandsActive,"invalid-packet fixture not active");
    runtime::ControlV1 invalid;invalid.version=99;invalid.enabled=invalid.eligible=1;invalid.sequence=3;
    Check(bad.RuntimeControl(invalid,18001)==E_INVALIDARG,"invalid runtime ABI accepted");
    Check(!bad.Retain()&&!bad.Visible(),"invalid runtime packet preserved active core");
    Check(Tick(bad,4,50000)==S_FALSE,"invalid-packet fault silently recovered");

    probe::NativeMaterialTrial missing;probe::NativeMaterialTrialTestAccess::Init(missing);missing.Domain(0x1000);
    probe::NativeMaterialTrialTestAccess::MissingBindings(missing);
    Tick(missing,1,0);Check(Tick(missing,2,10000)==S_FALSE&&!missing.Live(),"missing rendering export did not fault priming");
    Check(std::string(missing.RuntimeFaultReason())=="runtime_required_export_missing","missing export reason");

    probe::NativeMaterialTrial observer;probe::NativeMaterialTrialTestAccess::Init(observer);observer.Domain(0x1000);
    Tick(observer,1,0);probe::nativeSceneDepth.observerFailed=true;
    Check(Tick(observer,2,18000)==S_FALSE&&!observer.Visible(),"failed depth observer permitted native mode");
    Check(std::string(observer.RuntimeFaultReason())=="runtime_depth_observer_failed","observer failure reason");
    probe::nativeSceneDepth.observerFailed=false;
    Check(unexpectedDraws==0&&unexpectedPerfReads==0&&unexpectedPerfControls==0,"control invoked draw/performance callbacks");
}

static void DiagnosticPrecedence(){
    for(bool requested:{false,true})for(auto phase:{probe::DepthTrial::Baseline,probe::DepthTrial::StereoDepth,
        probe::DepthTrial::Recovery,probe::DepthTrial::Finished,probe::DepthTrial::Aborted}){
        probe::NativeMaterialTrial t;probe::NativeMaterialTrialTestAccess::Init(t);
        probe::NativeMaterialTrialTestAccess::Diagnostic(t,requested,phase);t.Domain(0x1000);
        const bool expected=requested&&phase==probe::DepthTrial::StereoDepth;
        for(uint32_t i=0;i<4;++i){
            Check(Tick(t,i,uint64_t(i)*60000)==S_FALSE,"runtime took diagnostic ownership");
            Check(t.DiagnosticRequested()&&t.Retain()==expected,"runtime changed timed trial retention");
            Check(t.timing.phase==phase,"runtime advanced/reset old timer");
        }
    }
}

// Exercise the real one-time startup scan, not TestAccess's discovery flag.
// Deliberately keep these tiny marker fixtures in Temp: Input must not consume
// the observer request, and a failing run must leave its evidence available.
class MarkerDirectory {
    std::filesystem::path previous_;
public:
    std::filesystem::path directory;
    explicit MarkerDirectory(const char* marker):previous_(std::filesystem::current_path()){
        const auto stem="ocu-runtime-marker-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64());
        for(unsigned attempt=0;attempt<100;++attempt){
            directory=std::filesystem::temp_directory_path()/(stem+"-"+std::to_string(attempt));
            if(std::filesystem::create_directory(directory))break;
            directory.clear();
        }
        Check(!directory.empty(),"unable to allocate unique marker test directory");
        {std::ofstream out(directory/marker,std::ios::binary);out<<"integration observer marker\n";out.close();
            Check(bool(out),"unable to write marker test fixture");}
        // Change cwd only after all constructor work that can fail has finished.
        std::filesystem::current_path(directory);
    }
    ~MarkerDirectory() noexcept {
        std::error_code error;std::filesystem::current_path(previous_,error);
        if(error&&!SetCurrentDirectoryW(previous_.c_str()))
            std::cerr<<"FAIL restoring marker-test cwd\n";
    }
    MarkerDirectory(const MarkerDirectory&)=delete;
    MarkerDirectory& operator=(const MarkerDirectory&)=delete;
};

static void MarkerDiscovery(){
    using State=probe::NativeRuntimeLifecycle::State;
    const auto original=std::filesystem::current_path();
    const auto drawsBefore=unexpectedDraws,readsBefore=unexpectedPerfReads,controlsBefore=unexpectedPerfControls;
    auto markerUnchanged=[](const std::filesystem::path& root,const char* name){
        Check(std::filesystem::exists(root/name),"Input consumed an observer-owned marker");
        std::ifstream in(root/name,std::ios::binary);const std::string bytes((std::istreambuf_iterator<char>(in)),{});
        Check(bytes=="integration observer marker\n","Input changed marker contents");
        unsigned entries=0;for(const auto& entry:std::filesystem::directory_iterator(root)){(void)entry;++entries;}
        Check(entries==1,"marker-only discovery created capture/report output");
    };
    for(const auto* marker:{"NativeParallaxAudit.request","MenuBoundaryCapture.request",afw_hand_trail::EdgeRequest}) {
        MarkerDirectory fixture(marker);
        probe::NativeMaterialTrial t;probe::NativeMaterialTrialTestAccess::Init(t,false);t.Domain(0x1000);
        probe::MaterialOracle oracle;
        auto legacy=[&](uint32_t seq){afw_material::ControlV1 c;c.sequence=seq;c.sourceEye=seq%2;c.eligible=1;
            Check(t.Control(c,oracle)==S_FALSE,"observer marker started legacy capture/control");
            Check(!t.DiagnosticRequested(),"parallax observer stole diagnostic ownership");
            Check(!oracle.Armed()&&!oracle.Selected()&&oracle.Directory().empty()&&oracle.saved==0&&oracle.failure.empty(),
                "parallax observer armed/failed Input material oracle");
            Check(probe::NativeMaterialTrialTestAccess::Untimed(t),"observer marker entered timer/capture/report state");};
        legacy(1);
        Check(Tick(t,1,100)==S_FALSE&&t.RuntimePhase()==State::Warmup,"observer marker blocked persistent warmup");
        Check(!t.Retain()&&!t.TechniqueHooksReady(true),"observer warmup issued materials/hooks early");
        legacy(2);
        Check(Tick(t,2,10100)==S_FALSE&&t.RuntimePhase()==State::Priming&&t.TechniqueHooksReady(true),
            "observer marker blocked persistent priming");
        Check(!t.Retain()&&!t.Visible(),"observer priming activated visible materials early");
        legacy(3);
        Check(Tick(t,3,18100)==runtime::NativeHandsActive&&t.Retain()&&t.Visible(),
            "observer marker blocked persistent active phase");
        legacy(4);
        Check(Tick(t,4,1000000)==runtime::NativeHandsActive,"observer inherited timed capture expiration");
        Check(probe::NativeMaterialTrialTestAccess::Untimed(t),"observer activated benchmark state");
        markerUnchanged(fixture.directory,marker);
        std::cout<<"Observer marker fixture retained: "<<fixture.directory.string()<<'\n';
    }
    Check(std::filesystem::current_path()==original,"successful marker test did not restore cwd");
    for(const auto* marker:{"NativeHandTrail.request","AFWEdgeAudit.request","AFWLateColorCapture.request"}) {
        MarkerDirectory fixture(marker);
        probe::NativeMaterialTrial t;probe::NativeMaterialTrialTestAccess::Init(t,false);t.Domain(0x1000);
        probe::MaterialOracle oracle;afw_material::ControlV1 c;c.sequence=1;c.eligible=1;
        Check(t.Control(c,oracle)==S_FALSE,"orphan legacy trail unexpectedly requested native reference");
        Check(t.DiagnosticRequested(),"legacy hand-trail marker no longer owns diagnostic process");
        for(uint32_t sequence=1;sequence<=4;++sequence){
            Check(Tick(t,sequence,uint64_t(sequence-1)*60000)==S_FALSE,"runtime stole legacy hand-trail process");
            Check(!t.Live()&&!t.Retain()&&!t.Visible()&&!t.TechniqueHooksReady(true),
                "legacy hand-trail marker permitted persistent retention");
        }
        Check(!oracle.Armed()&&oracle.Directory().empty(),"orphan legacy trail armed material oracle");
        markerUnchanged(fixture.directory,marker);
        std::cout<<"Legacy marker fixture retained: "<<fixture.directory.string()<<'\n';
    }
    Check(std::filesystem::current_path()==original,"legacy marker test did not restore cwd");
    struct ExpectedFailure {};
    bool caught=false;
    try {MarkerDirectory fixture("NativeParallaxAudit.request");throw ExpectedFailure{};}
    catch(const ExpectedFailure&){caught=true;}
    Check(caught&&std::filesystem::current_path()==original,"failing marker test did not restore cwd");
    Check(unexpectedDraws==drawsBefore&&unexpectedPerfReads==readsBefore&&unexpectedPerfControls==controlsBefore,
        "startup marker discovery invoked draw/performance callbacks");
}

static unsigned readinessDepthDraws=0;
static void STDMETHODCALLTYPE ReadinessDepthOriginal(ID3D11DeviceContext*,UINT,UINT,INT){++readinessDepthDraws;}
static HRESULT __cdecl ReadinessDepthProvider(ID3D11DeviceContext*,const afw_scene_depth::RequestV1* r){
    r->draw(r->user);return S_OK;
}
static void ReadyFrame(probe::NativeMaterialTrial& t,ID3D11DeviceContext* context,uint32_t seq,
    uint64_t identity,uint32_t bits=probe::NativeRuntimeLifecycle::Complete){
    using L=probe::NativeRuntimeLifecycle;
    t.ObserveRuntimeRenderer(context,seq,identity,(bits&L::Renderer)!=0);
    t.ObserveRuntimePipeline(context,seq,(bits&L::Pipeline)!=0);
    auto& depth=probe::nativeSceneDepth;
    depth.enabled=true;depth.clearSequence=(bits&L::Depth)?seq:seq-1;
    depth.clearIdentity=identity;depth.clearContext=context;
    // Exercise the same Utility eligibility and real client routing as Main.
    // The provider models OC acceptance; it forwards exactly once to a stub
    // original, never a GPU world-color draw. Do not manufacture issued counts.
    depth.utility=t.RetainSceneDepth(context,seq);
    const auto previous=depth.drawFn;depth.drawFn=ReadinessDepthProvider;
    const auto before=readinessDepthDraws;
    const bool expected=depth.utility&&(bits&L::Depth);
    const bool routed=depth.Try(context,seq,identity,{.kind=probe::ObservedDraw::Kind::Indexed,
        .original=reinterpret_cast<uintptr_t>(&ReadinessDepthOriginal),.count=3});
    depth.drawFn=previous;depth.utility=false;
    Check(routed==expected&&readinessDepthDraws-before==unsigned(expected),"Utility gate/client did not forward exactly once");
    if(bits&L::FinalCopy)t.ObserveRuntimeFinal(context,seq);
}

static void ReadinessQualification(ID3D11DeviceContext* context){
    using L=probe::NativeRuntimeLifecycle;
    probe::NativeMaterialTrial t;probe::NativeMaterialTrialTestAccess::Init(t);t.Domain(100);
    uint32_t seq=0;uint64_t epoch=7;uint64_t now=0;
    auto tick=[&](bool eligible=true){runtime::ControlV2 c;c.enabled=1;c.eligible=eligible;c.sequence=seq++;c.domainEpoch=epoch;
        return t.RuntimeControl(c,now);};
    Check(tick()==S_FALSE,"fresh V2 activated without evidence");
    now=1000000;Check(tick()==S_FALSE&&!t.TechniqueHooksReady(true),"elapsed time substituted for readiness");
    std::thread foreign([&]{t.ObserveRuntimeRenderer(context,seq-1,100,true);});foreign.join();
    Check(t.RuntimeEvidence()==0,"foreign Setup thread published renderer readiness");
    t.ObserveRuntimeRenderer(context,seq-1,100,false);
    Check(t.RuntimeEvidence()==0,"missing original trampoline certified renderer");
    t.ObserveRuntimeRenderer(context,seq-2,100,true);
    t.ObserveRuntimeRenderer(context,seq-1,101,true);
    Check(t.RuntimeEvidence()==0,"wrong sequence/depth domain certified renderer");
    ComPtr<ID3D11Device> device;context->GetDevice(&device);
    ComPtr<ID3D11DeviceContext> deferred;HR(device->CreateDeferredContext(0,&deferred));
    t.ObserveRuntimeRenderer(deferred.Get(),seq-1,100,true);
    Check(t.RuntimeEvidence()==0,"deferred context certified renderer");
    ReadyFrame(t,context,seq-1,100,L::Renderer);
    Check(!t.RetainSceneDepth(context,seq-1),"renderer-only warmup permitted depth retention");
    Check(tick()==S_FALSE&&t.TechniqueHooksReady(true),"renderer receipt did not permit priming");
    t.ObserveRuntimeRenderer(context,seq-1,100,true);
    Check(!t.RetainSceneDepth(context,seq-1),"missing pipeline permitted priming depth");
    ReadyFrame(t,context,seq-1,100,L::Complete&~L::FinalCopy);
    Check(t.RetainSceneDepth(context,seq-1)&&!t.Retain()&&!t.Visible(),"priming requires depth-only permission before native color activation");
    Check(!t.RetainSceneDepth(context,seq-2)&&!t.RetainSceneDepth(deferred.Get(),seq-1),"stale or wrong-context priming depth permitted");
    bool foreignDepth=true;std::thread depthWorker([&]{foreignDepth=t.RetainSceneDepth(context,seq-1);});depthWorker.join();
    Check(!foreignDepth,"foreign worker received priming depth permission");
    t.ObserveRuntimeFinal(context,seq-2);
    t.ObserveRuntimeFinal(deferred.Get(),seq-1);
    Check(!(t.RuntimeEvidence()&L::FinalCopy),"wrong sequence/context certified final copy");
    Check(tick()==S_FALSE,"missing final copy activated native mode");
    ReadyFrame(t,context,seq-1,100);
    Check(tick()==S_FALSE,"one complete frame activated native mode");
    ReadyFrame(t,context,seq-1,100,L::Complete&~L::Depth);
    Check(tick()==S_FALSE,"stale clear counted as current depth evidence");
    ReadyFrame(t,context,seq-1,100);Check(tick()==S_FALSE,"incomplete frame failed to reset readiness streak");
    ReadyFrame(t,context,seq-1,100);Check(tick()==runtime::NativeHandsActive,"two original pipeline frames failed activation");
    ++epoch;ReadyFrame(t,context,seq-1,100);
    Check(tick()==S_FALSE&&!t.TechniqueHooksReady(true),"resource epoch inherited old readiness");
    ReadyFrame(t,context,seq-1,100);tick();ReadyFrame(t,context,seq-1,100);tick();
    ReadyFrame(t,context,seq-1,100);Check(tick()==runtime::NativeHandsActive,"new domain could not requalify");
    ReadyFrame(t,context,seq-1,100);seq+=4;
    Check(tick()==S_FALSE&&!t.Retain(),"control gap retained old native permission");
    Check(tick(false)==S_FALSE&&!t.Live(),"loading state retained readiness observers");
    Check(!t.RetainSceneDepth(context,seq-1),"loading retained priming depth permission");
    Check(unexpectedDraws==0&&unexpectedPerfReads==0&&unexpectedPerfControls==0,"readiness invoked rendering/diagnostic callbacks");
}

static uint64_t edgeClock=1000;
static void LateColorMarkerIntegration(ID3D11DeviceContext* context){
    // Start exactly as the game does: legacy marker discovery runs before V2
    // readiness, and the passive recorder ticks only once native mode is live.
    MarkerDirectory fixture(afw_late_color::Request);
    probe::NativeMaterialTrial t;probe::NativeMaterialTrialTestAccess::Init(t,false);t.Domain(100);
    probe::MaterialOracle oracle;
    auto tick=[&](uint32_t seq){
        afw_material::ControlV1 legacy;legacy.sequence=seq;legacy.sourceEye=seq%2;legacy.eligible=1;
        Check(t.Control(legacy,oracle)==S_FALSE&&!t.DiagnosticRequested(),
            "late-color marker took Input policy ownership");
        runtime::ControlV2 ctl;ctl.sequence=seq;ctl.sourceEye=seq%2;ctl.enabled=ctl.eligible=1;ctl.domainEpoch=7;
        return t.RuntimeControl(ctl,1000); // No timer or benchmark transition.
    };
    for(uint32_t seq=1;seq<=3;++seq){
        Check(tick(seq)==S_FALSE&&!t.Visible(),"late-color fixture skipped readiness evidence");
        ReadyFrame(t,context,seq,100,seq==1?probe::NativeRuntimeLifecycle::Renderer:probe::NativeRuntimeLifecycle::Complete);
    }
    Check(tick(4)==runtime::NativeHandsActive&&t.Visible(),"late-color marker blocked V2 native readiness");
    afw_late_color::Capture capture;capture.Tick(context,fixture.directory);
    Check(capture.Active(),"late-color recorder did not arm after native readiness");
    Check(!std::filesystem::exists(fixture.directory/afw_late_color::Request),"late-color request not consumed");
    Check(std::filesystem::exists(capture.Directory()/"request.txt"),"late-color request evidence missing");
    Check(tick(5)==runtime::NativeHandsActive&&t.Visible(),"capture consumption revoked native hands");
    Check(probe::NativeMaterialTrialTestAccess::Untimed(t)&&!oracle.Armed(),"passive capture activated rendering experiment");
    // A genuine exclusive experiment must still block normal native retention,
    // even when a passive request is present alongside it.
    std::ofstream(fixture.directory/afw_late_color::Request)<<"passive";
    std::ofstream(fixture.directory/"AFWEdgeAudit.request")<<"exclusive";
    probe::NativeMaterialTrial exclusive;probe::NativeMaterialTrialTestAccess::Init(exclusive,false);exclusive.Domain(100);
    probe::MaterialOracle exclusiveOracle;afw_material::ControlV1 legacy;legacy.sequence=1;legacy.eligible=1;
    Check(exclusive.Control(legacy,exclusiveOracle)==S_FALSE&&exclusive.DiagnosticRequested(),"passive request bypassed exclusive ownership");
    runtime::ControlV2 ctl;ctl.sequence=1;ctl.enabled=ctl.eligible=1;ctl.domainEpoch=7;
    Check(exclusive.RuntimeControl(ctl,1000)==S_FALSE&&!exclusive.Live()&&!exclusive.Visible(),"exclusive experiment lost isolation");
    std::cout<<"Late-color startup integration fixture retained: "<<fixture.directory.string()<<'\n';
}
static uint64_t EdgeClock() noexcept {return edgeClock;}
static void EdgeMarkerIntegration(ID3D11Device* device,ID3D11DeviceContext* context){
    // Exercise the real Input discovery, readiness-based V2 activation and
    // backend recorder in one process, using the recorder's actual filename.
    MarkerDirectory fixture(afw_hand_trail::EdgeRequest);
    probe::NativeMaterialTrial t;probe::NativeMaterialTrialTestAccess::Init(t,false);t.Domain(100);
    probe::MaterialOracle oracle;
    auto tick=[&](uint32_t seq){
        afw_material::ControlV1 legacy;legacy.sequence=seq;legacy.sourceEye=seq%2;legacy.eligible=1;
        Check(t.Control(legacy,oracle)==S_FALSE&&!t.DiagnosticRequested(),"edge marker took Input policy ownership");
        runtime::ControlV2 ctl;ctl.sequence=seq;ctl.sourceEye=seq%2;ctl.enabled=ctl.eligible=1;ctl.domainEpoch=7;
        return t.RuntimeControl(ctl,1000); // elapsed time cannot activate V2
    };
    for(uint32_t seq=1;seq<=3;++seq){
        Check(tick(seq)==S_FALSE&&!t.Visible(),"edge fixture skipped readiness evidence");
        ReadyFrame(t,context,seq,100,seq==1?probe::NativeRuntimeLifecycle::Renderer:probe::NativeRuntimeLifecycle::Complete);
    }
    Check(tick(4)==runtime::NativeHandsActive&&t.Visible(),"edge marker blocked V2 native readiness");
    afw_hand_trail::Capture capture(EdgeClock);edgeClock=1000;
    Check(!capture.Begin(context,t.Visible(),0,101,fixture.directory,"integration"),"edge sample skipped schedule");
    Check(!std::filesystem::exists(fixture.directory/afw_hand_trail::EdgeRequest),"backend did not consume edge marker");
    Check(tick(5)==runtime::NativeHandsActive&&t.Visible(),"marker consumption revoked native mode");
    edgeClock=11000;
    Check(capture.Begin(context,t.Visible(),0,102,fixture.directory,"integration"),"qualified edge recorder never sampled");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=desc.Height=2;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_DEFAULT;
    const uint32_t pixels[]{0xff123456,0xff789abc,0xffabcdef,0xfffedcba};
    D3D11_SUBRESOURCE_DATA data{pixels,8,0};ComPtr<ID3D11Texture2D> texture;
    HR(device->CreateTexture2D(&desc,&data,&texture));
    capture.Texture(context,"world",texture.Get());capture.End(context);
    context->Flush();const auto until=GetTickCount64()+20000;
    while(capture.Busy()&&GetTickCount64()<until){capture.Poll(context);Sleep(1);}
    Check(!capture.Busy(),"edge integration capture failed to drain");
    unsigned completed=0;
    for(const auto& entry:std::filesystem::recursive_directory_iterator(fixture.directory)){
        Check(entry.path().filename()!="failure.txt","edge integration reported failure");
        if(entry.path().filename()=="world.afw"){
            std::ifstream in(entry.path(),std::ios::binary);std::string bytes((std::istreambuf_iterator<char>(in)),{});
            Check(bytes.size()==36+sizeof(pixels)&&!memcmp(bytes.data()+36,pixels,sizeof(pixels)),"edge integration texture corrupted");
            ++completed;
        }
    }
    Check(completed==1,"edge integration produced no capture");
    Check(probe::NativeMaterialTrialTestAccess::Untimed(t)&&!oracle.Armed(),"edge observer activated rendering experiment");
}

static void VisibilityRevocation(ID3D11Device* device,ID3D11DeviceContext* context,bool fastRecovery=false){
    auto Tick=[&](probe::NativeMaterialTrial& t,uint32_t seq,uint64_t now,bool enabled=true,bool eligible=true){
        if(!fastRecovery)return ::Tick(t,seq,now,enabled,eligible);
        runtime::ControlV2 c;c.sequence=seq;c.enabled=enabled;c.eligible=eligible;c.domainEpoch=7;
        c.menuRecovery=enabled?(eligible?2u:1u):0u;
        return t.RuntimeControl(c,now);
    };
    constexpr UINT W=16,H=8;
    D3D11_TEXTURE2D_DESC d{};d.Width=W;d.Height=H;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
    d.Format=DXGI_FORMAT_R24G8_TYPELESS;d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint32_t> depthBytes(W*H,0x00800000u);D3D11_SUBRESOURCE_DATA data{depthBytes.data(),W*4,0};
    ComPtr<ID3D11Texture2D> depth;HR(device->CreateTexture2D(&d,&data,&depth));
    std::vector<uint8_t> maskBytes(W*H,255);data={maskBytes.data(),W,0};
    d.Format=DXGI_FORMAT_R8_UINT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> mask;HR(device->CreateTexture2D(&d,&data,&mask));
    std::vector<float> finalBytes(W*H,.5f);data={finalBytes.data(),W*4,0};d.Format=DXGI_FORMAT_R32_FLOAT;
    ComPtr<ID3D11Texture2D> finalDepth;HR(device->CreateTexture2D(&d,&data,&finalDepth));
    const auto identity=reinterpret_cast<uint64_t>(depth.Get());
    probe::NativeMaterialTrial t;probe::NativeMaterialTrialTestAccess::Init(t);t.Domain(identity);
    if(fastRecovery){
        Tick(t,0xfffffffdu,0);ReadyFrame(t,context,0xfffffffdu,identity,probe::NativeRuntimeLifecycle::Renderer);
        Tick(t,0xfffffffeu,0);ReadyFrame(t,context,0xfffffffeu,identity);
        Tick(t,0xffffffffu,0);ReadyFrame(t,context,0xffffffffu,identity);
        Check(Tick(t,0,0)==runtime::NativeHandsActive,"V2 visibility initialization lacks complete-frame evidence");
    }
    Tick(t,1,0);Check(Tick(t,2,18000)==runtime::NativeHandsActive,"visibility fixture did not activate");
    auto request=[&](uint32_t sequence,unsigned eye){afw_native_hands::RequestV1 r;
        r.sequence=sequence;r.eye=eye;r.mainDepthIdentity=identity;r.finalDepth=finalDepth.Get();
        r.rect={eye*W/2,0,0,(eye+1)*W/2,H,1};return r;};
    auto snapshot=[&](uint32_t sequence){Check(probe::NativeMaterialTrialTestAccess::Snapshot(t,context,sequence,
        identity,mask.Get(),depth.Get()),"native visibility snapshot failed");};
    auto resolve=[&](uint32_t sequence,unsigned eye,bool expected){
        auto r=request(sequence,eye);afw_native_hands::ResultV1 result;
        const auto hr=t.ResolveHands(context,r,result);
        Check((hr==S_OK)==expected,"native visibility readiness differs");
        Check(afw_native_hands::Usable(r,result)==expected,"native visibility tuple differs");
        if(expected){
            D3D11_TEXTURE2D_DESC s{};result.mask->GetDesc(&s);s.BindFlags=0;s.Usage=D3D11_USAGE_STAGING;s.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> read;HR(device->CreateTexture2D(&s,nullptr,&read));context->CopyResource(read.Get(),result.mask);
            D3D11_MAPPED_SUBRESOURCE mapped{};HR(context->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));
            for(UINT y=0;y<H;++y)for(UINT x=eye*W/2;x<(eye+1)*W/2;++x)
                Check(static_cast<const uint8_t*>(mapped.pData)[y*mapped.RowPitch+x]==255,"validated current hand mask changed");
            context->Unmap(read.Get(),0);
        }else Check(result.mask==nullptr,"failed visibility returned old mask reference");
        if(result.mask)result.mask->Release();
    };
    snapshot(2);resolve(2,0,true);resolve(2,1,true);
    resolve(1,0,false);resolve(3,1,false);
    Check(Tick(t,3,18001)==runtime::NativeHandsActive,"ordinary frame lost persistent activation");
    resolve(3,0,false);resolve(2,1,false); // BeginFrame invalidates even matching-old requests.
    snapshot(3);resolve(3,0,true);resolve(3,1,true);
    Check(Tick(t,3,18002,true,false)==S_FALSE,"menu did not deactivate current native mask");
    resolve(3,0,false);resolve(3,1,false);
    Check(probe::NativeMaterialTrialTestAccess::VisibilityBytes(t)==0,"menu retained private visibility resources");
    const auto resume=Tick(t,4,18003);
    Check((resume==runtime::NativeHandsActive)==fastRecovery,"V2 menu recovery must not repeat warmup");
    resolve(3,0,false);resolve(4,0,false);resolve(4,1,false);
    if(fastRecovery){snapshot(4);resolve(4,0,true);resolve(4,1,true);}
    Check(Tick(t,5,fastRecovery?18004:36003)==runtime::NativeHandsActive,"menu resume did not requalify");
    resolve(5,0,false);snapshot(5);resolve(5,1,true);
    t.Domain(identity+1);Check(!t.Visible(),"Setup identity switch did not immediately revoke visibility");
    Check(Tick(t,6,36004)==S_FALSE,"resource change left native mask enabled");
    resolve(5,1,false);Check(probe::NativeMaterialTrialTestAccess::VisibilityBytes(t)==0,"resource switch retained old mask");
    Check(unexpectedDraws==0&&unexpectedPerfReads==0&&unexpectedPerfControls==0,"persistent lifecycle issued diagnostic callbacks");
    Check(probe::NativeMaterialTrialTestAccess::Untimed(t),"visibility runtime created diagnostic report state");
}

int main(int argc,char** argv)try{
    bool hardware=false,debug=false;for(int i=1;i<argc;++i){hardware|=std::string(argv[i])=="--hardware";debug|=std::string(argv[i])=="--debug";}
    CoreLifecycle();DiagnosticPrecedence();MarkerDiscovery();
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
    ComPtr<ID3D11InfoQueue> messages;if(debug)HR(device.As(&messages));
    ReadinessQualification(context.Get());
    LateColorMarkerIntegration(context.Get());
    EdgeMarkerIntegration(device.Get(),context.Get());
    VisibilityRevocation(device.Get(),context.Get());
    VisibilityRevocation(device.Get(),context.Get(),true);context->ClearState();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n{};messages->GetMessage(i,nullptr,&n);
        std::vector<uint8_t> storage(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&n));
        Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);
    }
    std::cout<<"PASS persistent native integration "<<checks<<" checks, "<<(hardware?"hardware":"WARP")<<(debug?" debug":"")<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
