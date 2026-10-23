"""One-shot, asserted integration edits for V60. Not a deployment script."""
from pathlib import Path

ROOT=Path(__file__).resolve().parents[2]
def edit(path, replacements):
    p=ROOT/path
    text=p.read_text(encoding='utf-8-sig')
    for old,new in replacements:
        assert text.count(old)==1,(path,old[:120],text.count(old))
        text=text.replace(old,new)
    p.write_text(text,encoding='utf-8',newline='\r\n')

edit('OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWEngineEye.h',[
('#include "AFWWorldWorkAudit.h"','#include "AFWWorldWorkAudit.h"\n#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRuntimeProfile.h"'),
('    static inline bool earlyRequested_=false;', '''    static inline bool runtime_=false,runtimeProfile_=false;
    static inline afw_runtime::Identity runtimeIdentity_;
    static inline afw_runtime::ControlFn runtimeControl_=nullptr;
    static inline std::array<uint32_t,2> runtimeFrames_{};
    static bool RuntimeProfile(afw_runtime::Op op,ID3D11DeviceContext* c=nullptr,uint32_t seq=0,uint32_t eye=2){
        if(!runtime_||!runtimeProfile_)return false;
        if(!runtimeControl_)if(auto m=GetModuleHandleW(L"openvr_api.dll"))
            runtimeControl_=reinterpret_cast<afw_runtime::ControlFn>(GetProcAddress(m,afw_runtime::Export));
        return runtimeControl_&&runtimeControl_(op,c,seq,eye);
    }
    static bool ReadPolicy(afw_isolation::Frame& f){
        if(!runtime_)return IsolationClient::Read(f);
        ID3D11DeviceContext* c=nullptr;uint32_t seq=0,eye=2;
        if(!query_||!query_(true,c,eye,seq)||!runtimeIdentity_.Matches(seq,eye))return false;
        f.sequence=seq;f.eye=eye;f.enabled=1;f.candidate=1;return true;
    }
    static inline bool earlyRequested_=false;'''),
('&&IsolationClient::Read(frame)&&frame.sequence','&&ReadPolicy(frame)&&frame.sequence'),
# Second instance has a newline before its following identity checks.
('current==c&&IsolationClient::Read(frame)&&','current==c&&ReadPolicy(frame)&&'),
('        if(!frameProfile_){playerView_(a,b,c);if(blurRequested_)EndBlurPlayer();return;}', '''        if(runtime_){
            runtimeIdentity_.Clear();
            ID3D11DeviceContext* context=renderContext_.Get();
            RuntimeProfile(afw_runtime::Op::BeginPlayer,context);
        }
        if(!frameProfile_){
            playerView_(a,b,c);
            RuntimeProfile(afw_runtime::Op::EndPlayer);
            if(blurRequested_)EndBlurPlayer();
            if(runtime_)runtimeIdentity_.Clear();
            return;
        }'''),
('        if(!owner_)owner_=GetCurrentThreadId();\n        if(GetCurrentThreadId()!=owner_){world_(a);return;}', '''        if(!owner_)owner_=GetCurrentThreadId();
        if(GetCurrentThreadId()!=owner_){world_(a);return;}
        if(runtime_){
            if(!inPlayer_||!runtimeIdentity_.Bind(seq,eye)){
                RuntimeProfile(afw_runtime::Op::Cancel);world_(a);return;
            }
            RuntimeProfile(afw_runtime::Op::BindWorld,context,seq,eye);
            ++runtimeFrames_[eye];
        }'''),
('        const bool receiptSample=!unexpected_&&((coveragePass?', '        const bool receiptSample=!unexpected_&&(runtime_?(runtimeFrames_[eye]<=2||runtimeFrames_[eye]%128==0):((coveragePass?'),
('||IsolationClient::Tracing()||censusSample);','||IsolationClient::Tracing()||censusSample));'),
('        if(blurRequested_)blurReceipt_.sample=receiptSample;', '''        if(runtime_&&receiptSample){
            SKSE::log::info("AFW RuntimeEye sample seq={} eye={} mono={} confirmed={} sceneMono={} sceneConfirmed={} stateFailures={} restored={} policy={} build=V60",
                seq,eye,mono_,confirmedMono_,scene_.counts.mono,scene_.counts.confirmed,scene_.counts.stateFailures,!scene_.Active(),computeReady_);
        }
        if(blurRequested_)blurReceipt_.sample=receiptSample;'''),
('        profile_=GetPrivateProfileIntW(L"Experiment",L"profile",0,path.c_str())==1;', '''        runtime_=GetPrivateProfileIntW(L"Experiment",L"runtime",0,path.c_str())==1;
        runtimeProfile_=runtime_&&GetPrivateProfileIntW(L"Experiment",L"runtimeProfile",0,path.c_str())==1;
        profile_=!runtime_&&GetPrivateProfileIntW(L"Experiment",L"profile",0,path.c_str())==1;'''),
('(frameProfile_||worldAuditRequested_)&&GetPrivateProfileIntW(L"Experiment",L"vegetationEye"','(runtime_||frameProfile_||worldAuditRequested_)&&GetPrivateProfileIntW(L"Experiment",L"vegetationEye"'),
('computeRequested_&&worldAuditRequested_&&GetPrivateProfileIntW(L"Experiment",L"volumetricBlur"','computeRequested_&&(runtime_||worldAuditRequested_)&&GetPrivateProfileIntW(L"Experiment",L"volumetricBlur"'),
('sceneCoverageRequested_=sceneRequested_&&GetPrivateProfileIntW','sceneCoverageRequested_=!runtime_&&sceneRequested_&&GetPrivateProfileIntW'),
('        if(!configured_)return false;\n        if(context)', '''        if(!configured_)return false;
        if(runtime_&&IsolationClient::Mode()){SKSE::log::error("AFW RuntimeEye requires isolation OFF");return false;}
        if(runtime_){owner_=GetCurrentThreadId();renderContext_=context;}
        if(context)'''),
('if(computeRequested_&&IsolationClient::Mode())','if(computeRequested_&&(runtime_||IsolationClient::Mode()))'),
('contextTable&&computeReady_&&IsolationClient::Mode()&&table','contextTable&&computeReady_&&(runtime_||IsolationClient::Mode())&&table'),
('        if(blurRequested_&&!frameProfile_){','        if((blurRequested_||runtime_)&&!frameProfile_){'),
('        if(sceneRequested_)SKSE::log::info("AFW SceneCompare V1','        if(!runtime_&&sceneRequested_)SKSE::log::info("AFW SceneCompare V1'),
('        installed_=true;SKSE::log::info(', '''        if(runtime_)SKSE::log::info("AFW RuntimeEye V1 ready={} profile={} isolation=0 preparation=1 warp=1 control=current_bridge_frame scene={} vegetation={} blur={} depth=stereo build=V60",
            sceneReady_&&computeReady_&&bool(playerView_),runtimeProfile_,sceneReady_,vegetationRequested_,blurRequested_);
        installed_=true;SKSE::log::info('''),
])
