#pragma once
// Include after CommonLib/PCH, before any independently included Windows header.
#include <RE/B/BSFixedString.h>
#include <RE/B/BSTArray.h>
#include <RE/B/BSImagespaceShader.h>
#include <REL/Module.h>
#include <REL/Relocation.h>
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <MinHook.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include "AFWTechniqueObservation.h"

namespace afw_probe {
// Semantic lifecycle plus independently gated capture observation. This hooks the verified BeginTechnique
// implementation, not another guessed image-space vtable. Existing CS wrappers
// stay in its original trampoline chain. No shader/constant/raster replacement,
// draw, readback, gain correction or claim that a later draw uses this technique.
template<class Tag=void> class BasicTechniqueProbe {
public:
    using Enabled=bool(*)();
    using Callback=void(*)(const TechniqueObservation&);
    struct LifecycleCallbacks {
        using Begin=uint64_t(*)(ID3D11DeviceContext*);
        using Complete=void(*)(ID3D11DeviceContext*,uint64_t,RE::BSShader*,uint32_t,uint32_t,bool,bool);
        using Invalidate=void(*)(ID3D11DeviceContext*);
        Begin begin=nullptr;
        Complete complete=nullptr;
        Invalidate invalidate=nullptr;
        bool Valid()const{return begin&&complete&&invalidate;}
        bool Empty()const{return !begin&&!complete&&!invalidate;}
    };
    enum class AttachResult : uint8_t {
        NeverAttempted, Attached, Disabled, NullContext, InvalidCaptureCallbacks,
        InvalidLifecycleCallbacks, NoCallbacks, NotImmediateContext, NotVR,
        RelocationException, StickyFailure, ContextMismatch, ThreadMismatch,
        MissingTarget, MinHookInitializeFailed, MinHookCreateFailed,
        MinHookEnableFailed, NotInstalled, LifecyclePauseFailed
    };
    struct AttachmentStatus {
        AttachResult result=AttachResult::NeverAttempted;
        AttachResult lastRejection=AttachResult::NeverAttempted;
        DWORD ownerThread=0,callerThread=0;
        uintptr_t retainedContext=0,requestedContext=0;
        uint32_t errors=0;
        bool installed=false,failed=false,capturePublished=false,lifecyclePublished=false;
    };
    static const char* ResultName(AttachResult r)noexcept {
        switch(r){
        case AttachResult::NeverAttempted:return "never_attempted";
        case AttachResult::Attached:return "attached";
        case AttachResult::Disabled:return "disabled";
        case AttachResult::NullContext:return "null_context";
        case AttachResult::InvalidCaptureCallbacks:return "invalid_capture_callbacks";
        case AttachResult::InvalidLifecycleCallbacks:return "invalid_lifecycle_callbacks";
        case AttachResult::NoCallbacks:return "no_callbacks";
        case AttachResult::NotImmediateContext:return "not_immediate_context";
        case AttachResult::NotVR:return "not_vr";
        case AttachResult::RelocationException:return "relocation_exception";
        case AttachResult::StickyFailure:return "sticky_failure";
        case AttachResult::ContextMismatch:return "context_mismatch";
        case AttachResult::ThreadMismatch:return "thread_mismatch";
        case AttachResult::MissingTarget:return "missing_target";
        case AttachResult::MinHookInitializeFailed:return "minhook_initialize_failed";
        case AttachResult::MinHookCreateFailed:return "minhook_create_failed";
        case AttachResult::MinHookEnableFailed:return "minhook_enable_failed";
        case AttachResult::NotInstalled:return "not_installed";
        case AttachResult::LifecyclePauseFailed:return "lifecycle_pause_failed";
        }
        return "unknown";
    }
    // The calling thread's last Attach result cannot be overwritten by another
    // caller before it logs its false return. Live flags/identities are atomic
    // observations, not a render-thread transfer or a GPU-state query.
    static AttachmentStatus Status()noexcept {
        auto result=lastAttach_;
        result.ownerThread=ownerThread_.load(std::memory_order_acquire);
        result.retainedContext=reinterpret_cast<uintptr_t>(context_.load(std::memory_order_acquire));
        result.errors=Errors();result.installed=Installed();result.failed=failed_.load(std::memory_order_acquire);
        result.capturePublished=enabled_.load(std::memory_order_acquire)&&callback_.load(std::memory_order_acquire);
        result.lifecyclePublished=lifecycleBegin_.load(std::memory_order_acquire)&&
            lifecycleComplete_.load(std::memory_order_acquire)&&lifecycleInvalidate_.load(std::memory_order_acquire);
        return result;
    }
    static bool Attach(bool requestEnabled,ID3D11DeviceContext* c,Enabled enabled,Callback callback,
        LifecycleCallbacks lifecycle={}) {
        BeginAttach(c);
        if(!requestEnabled)return Reject(AttachResult::Disabled);
        const auto valid=Validate(c,enabled,callback,lifecycle);
        if(valid!=AttachResult::Attached)return Reject(valid);
        if(!REL::Module::IsVR())return Reject(AttachResult::NotVR);
        try {
            const auto target=REL::RelocationID(101341,108328).address();
            return AttachAt(c,enabled,callback,target,lifecycle);
        }catch(...){return Reject(AttachResult::RelocationException,true);}
    }
    static void Pause(){
        callback_.store(nullptr,std::memory_order_release);enabled_.store(nullptr,std::memory_order_release);
        lifecycleBegin_.store(nullptr,std::memory_order_release);lifecycleComplete_.store(nullptr,std::memory_order_release);
        const auto invalidate=lifecycleInvalidate_.exchange(nullptr,std::memory_order_acq_rel);
        if(invalidate){Guard guard;try{invalidate(context_.load());}catch(...){failed_=true;++errors_;}}
    }
    static bool Installed(){return installed_.load(std::memory_order_acquire);}
    static uint32_t Errors(){return errors_.load(std::memory_order_relaxed);}
private:
    friend struct TechniqueProbeTestAccess;
    using Original=bool(*)(RE::BSShader*,uint32_t,uint32_t,bool);
    static inline std::mutex mutex_;
    static inline bool attempted_=false;
    static inline std::atomic<bool> installed_=false,failed_=false;
    static inline std::atomic<uint32_t> errors_=0,ownerThread_=0;
    static inline std::atomic<Original> original_=nullptr;
    static inline std::atomic<ID3D11DeviceContext*> context_=nullptr;
    static inline std::atomic<Enabled> enabled_=nullptr;
    static inline std::atomic<Callback> callback_=nullptr;
    static inline std::atomic<typename LifecycleCallbacks::Begin> lifecycleBegin_=nullptr;
    static inline std::atomic<typename LifecycleCallbacks::Complete> lifecycleComplete_=nullptr;
    static inline std::atomic<typename LifecycleCallbacks::Invalidate> lifecycleInvalidate_=nullptr;
    static inline thread_local unsigned callbackDepth_=0;
    static inline thread_local AttachmentStatus lastAttach_{};
    struct Guard{Guard(){++callbackDepth_;}~Guard(){--callbackDepth_;}};
    static void Fail(){failed_=true;++errors_;Pause();}
    static void BeginAttach(ID3D11DeviceContext* c)noexcept {
        lastAttach_.callerThread=GetCurrentThreadId();lastAttach_.requestedContext=reinterpret_cast<uintptr_t>(c);
    }
    static bool Reject(AttachResult reason,bool sticky=false) {
        // Preserve the exact rejection even if Pause invokes a lifecycle callback.
        lastAttach_.result=reason;lastAttach_.lastRejection=reason;
        if(sticky)Fail();else Pause();
        return false;
    }
    static AttachResult Validate(ID3D11DeviceContext* c,Enabled enabled,Callback callback,LifecycleCallbacks lifecycle={}){
        if(!c)return AttachResult::NullContext;
        if(bool(enabled)!=bool(callback))return AttachResult::InvalidCaptureCallbacks;
        if(!lifecycle.Empty()&&!lifecycle.Valid())return AttachResult::InvalidLifecycleCallbacks;
        if(!enabled&&!lifecycle.Valid())return AttachResult::NoCallbacks;
        return c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE ? AttachResult::Attached : AttachResult::NotImmediateContext;
    }
    static bool AttachAt(ID3D11DeviceContext* c,Enabled enabled,Callback callback,uintptr_t target,LifecycleCallbacks lifecycle={}){
        BeginAttach(c);
        const auto valid=Validate(c,enabled,callback,lifecycle);
        if(valid!=AttachResult::Attached)return Reject(valid);
        std::lock_guard lock(mutex_);
        if(failed_)return Reject(AttachResult::StickyFailure);
        if(context_.load()&&context_.load()!=c)return Reject(AttachResult::ContextMismatch);
        if(ownerThread_.load()&&ownerThread_.load()!=GetCurrentThreadId())return Reject(AttachResult::ThreadMismatch);
        if(!attempted_){
            attempted_=true;
            if(!target)return Reject(AttachResult::MissingTarget,true);
            const auto initialized=MH_Initialize();
            if(initialized!=MH_OK&&initialized!=MH_ERROR_ALREADY_INITIALIZED)return Reject(AttachResult::MinHookInitializeFailed,true);
            void* original=nullptr;
            if(MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(&Thunk),&original)!=MH_OK||!original)
                return Reject(AttachResult::MinHookCreateFailed,true);
            // Original and retained context must be published before activation.
            original_.store(reinterpret_cast<Original>(original),std::memory_order_release);
            c->AddRef();context_.store(c,std::memory_order_release);ownerThread_=GetCurrentThreadId();
            if(MH_EnableHook(reinterpret_cast<void*>(target))!=MH_OK)return Reject(AttachResult::MinHookEnableFailed,true);
            installed_=true;
        }
        if(!Installed())return Reject(AttachResult::NotInstalled);
        if(lifecycleBegin_.load()!=lifecycle.begin||lifecycleComplete_.load()!=lifecycle.complete||
            lifecycleInvalidate_.load()!=lifecycle.invalidate)Pause();
        if(failed_)return Reject(AttachResult::LifecyclePauseFailed);
        lifecycleInvalidate_.store(lifecycle.invalidate,std::memory_order_release);
        lifecycleComplete_.store(lifecycle.complete,std::memory_order_release);
        lifecycleBegin_.store(lifecycle.begin,std::memory_order_release);
        enabled_.store(enabled,std::memory_order_release);callback_.store(callback,std::memory_order_release);
        lastAttach_.result=AttachResult::Attached;
        return true;
    }
    static bool Read(uintptr_t address,void* out,size_t bytes)noexcept{
        if(!address||!out||!bytes||address>(std::numeric_limits<uintptr_t>::max)()-bytes)return false;
        SIZE_T read=0;
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,bytes,&read)&&read==bytes;
    }
    template<class T>static bool Field(uintptr_t address,size_t offset,T& out)noexcept{
        return address<=(std::numeric_limits<uintptr_t>::max)()-offset&&Read(address+offset,&out,sizeof(out));
    }
    template<size_t N>static void Name(uintptr_t address,char(&out)[N],uint8_t& readable,uint8_t& truncated)noexcept{
        // Normal strings take a few fixed 32-byte reads. Near a page boundary,
        // fall back within that chunk so a valid terminator is not discarded.
        size_t offset=0;
        while(offset<N-1){
            const auto count=(std::min)(size_t(32),N-1-offset);std::array<char,32> chunk{};
            if(address>(std::numeric_limits<uintptr_t>::max)()-offset)return;
            if(Read(address+offset,chunk.data(),count)){
                for(size_t i=0;i<count;++i){out[offset++]=chunk[i];if(!chunk[i]){readable=1;return;}}
            }else{
                for(size_t i=0;i<count;++i){
                    char value{};
                    if(address>(std::numeric_limits<uintptr_t>::max)()-offset||!Read(address+offset,&value,1))return;
                    out[offset++]=value;if(!value){readable=1;return;}
                }
            }
        }
        out[N-1]=0;readable=1;truncated=1;
    }
    static TechniqueObservation Snapshot(ID3D11DeviceContext* c,RE::BSShader* shader,uint32_t vd,uint32_t pd,
        bool skip,bool result,Microsoft::WRL::ComPtr<ID3D11PixelShader>& retainedPS)noexcept{
        TechniqueObservation r;r.contextIdentity=reinterpret_cast<uint64_t>(c);r.shaderObject=reinterpret_cast<uint64_t>(shader);
        r.vertexDescriptor=vd;r.pixelDescriptor=pd;r.skipPixelShader=skip;r.result=result;
        const auto address=reinterpret_cast<uintptr_t>(shader);
        r.vtableRead=Field(address,0,r.shaderVtable);
        r.typeRead=Field(address,offsetof(RE::BSShader,shaderType),r.shaderType);
        if(r.typeRead&&r.shaderType==static_cast<uint32_t>(RE::BSShader::Type::ImageSpace)){
            uintptr_t name=0,original=0;
            if(Field(address,offsetof(RE::BSImagespaceShader,name),name))Name(name,r.name,r.nameRead,r.nameTruncated);
            if(Field(address,offsetof(RE::BSImagespaceShader,originalShaderName),original))
                Name(original,r.originalShaderName,r.originalNameRead,r.originalNameTruncated);
        }
        c->PSGetShader(&retainedPS,nullptr,nullptr);r.boundPixelShader=reinterpret_cast<uint64_t>(retainedPS.Get());
        return r;
    }
    static bool Eligible(Enabled enabled)noexcept{
        if(!enabled)return false;
        Guard guard;
        try{return enabled();}catch(...){Fail();return false;}
    }
    static bool Thunk(RE::BSShader* shader,uint32_t vd,uint32_t pd,bool skip){
        const auto original=original_.load(std::memory_order_acquire);
        const bool owner=callbackDepth_==0&&GetCurrentThreadId()==ownerThread_.load();
        const auto lifecycleBegin=lifecycleBegin_.load(std::memory_order_acquire);
        const auto lifecycleComplete=lifecycleComplete_.load(std::memory_order_acquire);
        if(callbackDepth_==0&&!owner){
            const auto invalidate=lifecycleInvalidate_.load(std::memory_order_acquire);
            // No foreign context getter/object snapshot/lease mutation here.
            // The lifecycle callback must only publish atomic revocation.
            if(invalidate){Guard guard;try{invalidate(context_.load());}catch(...){Fail();}}
        }
        uint64_t token=0;
        if(owner&&lifecycleBegin&&lifecycleComplete){
            Guard guard;try{token=lifecycleBegin(context_.load());}catch(...){Fail();}
        }
        const auto callback=callback_.load(std::memory_order_acquire);
        const auto enabled=enabled_.load(std::memory_order_acquire);
        const bool observe=callback&&owner&&Eligible(enabled);
        const bool result=original(shader,vd,pd,skip); // Exact existing chain, once even if observer fails.
        if(token&&lifecycleBegin==lifecycleBegin_.load(std::memory_order_acquire)&&
            lifecycleComplete==lifecycleComplete_.load(std::memory_order_acquire)){
            Guard guard;try{lifecycleComplete(context_.load(),token,shader,vd,pd,skip,result);}catch(...){Fail();}
        }
        if(!observe||callback!=callback_.load(std::memory_order_acquire)||!Eligible(enabled)||
            callback!=callback_.load(std::memory_order_acquire)||enabled!=enabled_.load(std::memory_order_acquire))return result;
        Guard guard;
        try{
            Microsoft::WRL::ComPtr<ID3D11PixelShader> retainedPS;
            const auto record=Snapshot(context_.load(),shader,vd,pd,skip,result,retainedPS);
            callback(record); // retainedPS prevents address recycling through this callback.
        }catch(...){Fail();}
        return result;
    }
};
using TechniqueProbe=BasicTechniqueProbe<>;
}
