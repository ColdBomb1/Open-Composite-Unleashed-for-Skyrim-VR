#pragma once
#include <cstdint>

// Diagnostic control independent of AFW readiness, history and render skipping.
// Both DLLs use this ABI. A decision is valid only for the current frame.
namespace afw_isolation {
inline constexpr char ReadExport[]="OCUAFWRenderIsolationReadV1";
inline constexpr char SelectExport[]="OCUAFWRenderIsolationSelectV1";
struct Frame {
    uint32_t size=sizeof(Frame),version=1,sequence=0,eye=0;
    uint32_t enabled=0,candidate=0,mode=0,reserved=0;
};
static_assert(sizeof(Frame)==32);
using ReadFn=bool(__cdecl*)(Frame*);
using SelectFn=bool(__cdecl*)(uint32_t sequence,uint32_t eye,bool candidate);
// V53 reserves the eye before the engine's depth pass, while Current() still
// describes the previous compositor frame. Begin consumes the reservation.
// Tokens own one player-view invocation; no sequence prediction in the client.
inline constexpr char EarlyEyeExport[]="OCUAFWEarlyEyeV1";
enum class EarlyEyeOp : uint32_t { Reserve, Read, Release };
struct EarlyEye {
    uint32_t size=sizeof(EarlyEye),version=1,token=0,entrySequence=0;
    uint32_t sequence=0,eye=0,advances=0,valid=0;
};
static_assert(sizeof(EarlyEye)==32);
using EarlyEyeFn=bool(__cdecl*)(EarlyEyeOp op,EarlyEye* eye);
// Optional V39 diagnostics. Scope times are exclusive, not additive inclusive
// times. They classify observed boundaries, never certify all work of a family.
inline constexpr char TraceExport[]="OCUAFWRenderIsolationTraceV1";
inline constexpr char ScopeExport[]="OCUAFWRenderIsolationScopeV1";
inline constexpr char ComputeScopeExport[]="OCUAFWRenderIsolationComputeScopeV1";
// Capability-gated coarse frame trace. Earlier backends do not accept the
// added stages; callers must resolve this export before using them.
inline constexpr char FrameTraceExport[]="OCUAFWRenderFrameTraceV1";
// V51 keeps the boolean V1 ABI and exposes why an early start was rejected.
inline constexpr char FrameTraceStatusExport[]="OCUAFWRenderFrameTraceV2";
enum class TraceStart : uint32_t { Started, Disabled, NoTimer, WrongThread, FrameMismatch,
    NoContext, TimerFailed, TimerClosed, RenderComplete, AlreadyStarted, BadMetadata,
    PoolAllocated, PoolFailed, Count };
inline constexpr const char* TraceStartNames[]={"started","disabled","no_timer","wrong_thread","frame_mismatch",
    "no_context","timer_failed","timer_closed","render_complete","already_started","bad_metadata",
    "pool_allocated","pool_failed"};
using FrameTraceStatusFn=TraceStart(__cdecl*)(uint32_t sequence,uint32_t eye,uint32_t phase,uint32_t attempt);
inline constexpr char FrameTimingOwnerExport[]="OCUAFWFrameTimingOwnerV1";
using FrameTimingOwnerFn=bool(__cdecl*)(bool acquire);
// Separate timer objects may have pending results, but must never have active
// disjoint intervals at the same time. Native ownership persists across samples.
struct FrameTimingOwnership {
    bool native=false;
    bool Acquire(bool compositorOpen){if(compositorOpen)return false;native=true;return true;}
    void Release(){native=false;}
    bool Automatic(bool enabled)const{return enabled&&!native;}
};
inline constexpr uint32_t ComputeShaderCapacity=512; // 0 is explicitly unknown.
enum Stage : uint32_t { OutsideWorld, OtherWorld, QualifiedLighting, RetainedIndexed,
    UtilityGeometry, Compute, FinalCopy, Tonemap, Fog, OtherFinal, AfterWorld,
    BeforeWorld, DepthPrepass, ShadowMasks, LightProjection, FirstPerson, WaterEffects, StageCount };
inline constexpr const char* StageNames[StageCount]={"outside_world","other_world",
    "qualified_lighting_helpers","retained_indexed_helpers","utility_geometry",
    "compute_dispatch","final_copy","tonemap","fog","other_final","after_world",
    "before_world","depth_prepass","shadow_masks","light_projection","first_person","water_effects"};
using TraceFn=bool(__cdecl*)(uint32_t sequence,uint32_t eye,uint32_t phase,uint32_t attempt);
using ScopeFn=void(__cdecl*)(uint32_t sequence,uint32_t stage,bool enter);
using ComputeScopeFn=void(__cdecl*)(uint32_t sequence,uint32_t shader,bool enter);
class State {
    Frame frame_;
    EarlyEye early_;
    bool earlyActive_=false;
public:
    void Begin(bool enabled){
        ++frame_.sequence;frame_.eye=frame_.sequence&1u;frame_.enabled=enabled;frame_.candidate=0;
        if(earlyActive_){
            ++early_.advances;
            early_.valid=early_.valid&&enabled&&early_.advances==1&&frame_.sequence==early_.sequence;
            if(early_.valid)frame_.eye=early_.eye;
        }
    }
    void Suspend(){frame_.enabled=frame_.candidate=0;if(earlyActive_)early_.valid=0;}
    bool Early(EarlyEyeOp op,EarlyEye& eye){
        if(eye.size!=sizeof(EarlyEye)||eye.version!=1||!eye.token)return false;
        if(op==EarlyEyeOp::Reserve){
            if(!frame_.enabled||earlyActive_)return false;
            early_={};early_.token=eye.token;early_.entrySequence=frame_.sequence;
            early_.sequence=frame_.sequence+1u;early_.eye=early_.sequence&1u;
            early_.valid=1;earlyActive_=true;
        }else if(op!=EarlyEyeOp::Read&&op!=EarlyEyeOp::Release)return false;
        if(!earlyActive_||eye.token!=early_.token)return false;
        eye=early_;
        if(op==EarlyEyeOp::Release)earlyActive_=false;
        return true;
    }
    bool Select(uint32_t sequence,uint32_t eye,bool candidate) {
        if(!frame_.enabled||sequence!=frame_.sequence||eye!=frame_.eye)return false;
        frame_.candidate=candidate;return true;
    }
    const Frame& Current() const{return frame_;}
    bool Blank(uint32_t eye) const{return frame_.enabled&&frame_.candidate&&eye<2&&eye!=frame_.eye;}
};
// Accessed on the existing render/submit thread, like the native eye state.
inline State state;
}
