#pragma once
#include <cstdint>
#include <atomic>
struct ID3D11DeviceContext;

namespace afw_runtime {
inline constexpr char Export[]="OCUAFWRuntimeProfileV1";
enum class Op:uint32_t { BeginPlayer, EndPlayer, BindWorld, Cancel,
    RenderStagesActive, BeginRenderStage, EndRenderStage, BeginRenderDetail, EndRenderDetail, ReportReady };
using ControlFn=bool(__cdecl*)(Op,ID3D11DeviceContext*,uint32_t,uint32_t);
inline constexpr char BindingsReadyExport[]="OCUAFWRenderBindingsReadyV1";
using BindingsReadyFn=bool(__cdecl*)(ID3D11DeviceContext*);
enum Stage:uint32_t { Render, Compositor, Cache, CurrentEye, TemporalEye,
    HistoryKernel, StereoDepth, StereoColor, BodyDepth, BodyResolve, NativeHands,
    UI, Output, Pacing, CurrentCopy, CameraMotion, CacheTextures, DepthExtract,
    GameDepth, GameShadowMasks, GameLightProjection, GameWorld, GameFirstPerson,
    GameWater, GameDeferred, GameBurley, GameShadowRaymarch,
    GameOtherCompute, GameFinal, GameTransfers, GameNativeCapture, GameDraws, Count };
inline constexpr uint32_t CoreCount=GameDepth;
inline constexpr const char* Names[]={"render","compositor","cache","current_eye","temporal_eye",
    "history_kernel","stereo_depth","stereo_color","body_depth","body_resolve","native_hands","ui","output","pacing","current_copy","camera_motion","cache_textures","depth_extract",
    "game_depth","game_shadow_masks","game_light_projection","game_world","game_first_person",
    "game_water","game_deferred","game_burley","game_shadow_raymarch",
    "game_other_compute","game_final","game_transfers","game_native_capture","game_draws"};
static_assert(Count<=32,"Timestamp inclusion mask must cover all stages");

// World identity is acquired after WaitGetPoses publishes current control.
// Player entry may precede that publication: never infer the next eye there.
struct Identity {
    uint32_t sequence=0,eye=2;bool bound=false;
    void Clear(){*this={};}
    bool Bind(uint32_t s,uint32_t e){if(bound||!s||e>1)return false;sequence=s;eye=e;bound=true;return true;}
    bool Matches(uint32_t s,uint32_t e)const{return bound&&sequence==s&&eye==e;}
};

// Installation can run on a loader thread. Only an observed world boundary
// with valid current bridge control may establish the rendering owner.
class RenderThreadOwner {
    std::atomic<uint32_t> thread_{0};
public:
    operator uint32_t()const{return thread_.load();}
    bool ObserveWorld(uint32_t thread,uint32_t sequence,uint32_t eye){
        if(!thread||!sequence||eye>1)return false;
        uint32_t empty=0;thread_.compare_exchange_strong(empty,thread);
        return thread_.load()==thread;
    }
};

// Backend-only instrumentation. No render policy is changed by the profiler.
bool Open();
void Mark(Stage stage,bool enter);
class Scope {
    Stage stage_;
public:
    explicit Scope(Stage stage):stage_(stage){Mark(stage_,true);}
    ~Scope(){Mark(stage_,false);}
    Scope(const Scope&)=delete;
};
}
