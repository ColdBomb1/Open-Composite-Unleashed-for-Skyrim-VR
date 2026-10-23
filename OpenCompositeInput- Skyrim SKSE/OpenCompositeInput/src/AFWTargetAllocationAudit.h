#pragma once
#include <Windows.h>
#include <d3d11.h>
#include <MinHook.h>
#include <intrin.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace afw_target_audit {
// Verified Skyrim VR allocator workers, not the already-detoured target-manager
// entry points. Native VR properties are opaque 40/28-byte records; the public
// SE-prefix property types must never be used to copy or modify these arguments.
enum class Kind:uint32_t {Color=0,Depth=1};
using Worker=void(*)(void*,uint32_t,void*,const void*);
struct Record {
    Kind kind{};uint32_t ordinal=0,id=0,thread=0,propertyBytes=0;
    uintptr_t renderer=0,caller=0,texture=0;
    std::array<uint8_t,40> properties{};
    bool beforeReadable=false,afterUnchanged=false,descriptorValid=false;
    D3D11_TEXTURE2D_DESC desc{};
};
inline uint32_t Word(const Record& r,size_t offset){uint32_t v=0;memcpy(&v,r.properties.data()+offset,sizeof(v));return v;}
inline bool Readable(const void* pointer,size_t bytes)noexcept{
    if(!pointer||!bytes)return false;uintptr_t p=reinterpret_cast<uintptr_t>(pointer);
    if(p+bytes<p)return false;const auto end=p+bytes;
    while(p<end){MEMORY_BASIC_INFORMATION m{};if(!VirtualQuery(reinterpret_cast<void*>(p),&m,sizeof(m)))return false;
        const auto access=m.Protect&0xff;const bool read=access==PAGE_READONLY||access==PAGE_READWRITE||access==PAGE_WRITECOPY||access==PAGE_EXECUTE_READ||access==PAGE_EXECUTE_READWRITE||access==PAGE_EXECUTE_WRITECOPY;
        if(m.State!=MEM_COMMIT||!read||(m.Protect&PAGE_GUARD))return false;
        const auto next=reinterpret_cast<uintptr_t>(m.BaseAddress)+m.RegionSize;if(next<=p)return false;p=next;
    }return true;
}
inline bool ReadDescriptor(void* renderer,Kind kind,uint32_t id,uintptr_t& identity,D3D11_TEXTURE2D_DESC& desc)noexcept{
    if(id>=(kind==Kind::Color?125u:21u))return false;
    const auto offset=kind==Kind::Color?0xa60u+id*0x30u:0x21d0u+id*0x98u;
    auto slot=reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(renderer)+offset);
    if(!Readable(slot,sizeof(void*)))return false;
    // GetDesc is read-only and submits no GPU commands. Guard the transient
    // borrowed native object against a mismatched layout; retain no references.
    __try{
        ID3D11Texture2D* texture=nullptr;memcpy(&texture,slot,sizeof(texture));
        if(!texture)return false;texture->GetDesc(&desc);identity=reinterpret_cast<uintptr_t>(texture);return true;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline Record Invoke(Worker original,Kind kind,void* renderer,uint32_t id,void* names,const void* properties,uintptr_t caller){
    Record r{};r.kind=kind;r.id=id;r.renderer=reinterpret_cast<uintptr_t>(renderer);r.caller=caller;r.thread=GetCurrentThreadId();r.propertyBytes=kind==Kind::Color?40u:28u;
    r.beforeReadable=Readable(properties,r.propertyBytes);if(r.beforeReadable)memcpy(r.properties.data(),properties,r.propertyBytes);
    // Exactly the incoming pointers and original call, with no parameter edit,
    // image allocation, GPU copy, shader substitution or render-state operation.
    original(renderer,id,names,properties);
    r.afterUnchanged=r.beforeReadable&&Readable(properties,r.propertyBytes)&&memcmp(r.properties.data(),properties,r.propertyBytes)==0;
    r.descriptorValid=ReadDescriptor(renderer,kind,id,r.texture,r.desc);return r;
}
class Audit {
    static inline Worker color_=nullptr,depth_=nullptr;
    static inline uintptr_t module_=0;
    static inline std::atomic<uint32_t> count_=0;
    static constexpr uint32_t Limit=2048;
    static void Emit(Record& r){
        r.ordinal=count_.fetch_add(1)+1;
        if(r.ordinal>Limit){if(r.ordinal==Limit+1)SKSE::log::error("AFW TargetDomain V125: overflow limit={}",Limit);return;}
        static constexpr char digits[]="0123456789abcdef";std::string hex;hex.reserve(r.propertyBytes*2);
        for(uint32_t i=0;i<r.propertyBytes;++i){hex+=digits[r.properties[i]>>4];hex+=digits[r.properties[i]&15];}
        auto callerRVA=(r.caller>=module_&&r.caller<module_+0x392e000)?r.caller-module_:0;
        SKSE::log::info("AFW TargetDomain V125: record ordinal={} kind={} id={} thread={} renderer={:x} caller={:x} callerRVA={:x} props={} readable={} unchanged={} texture={:x} valid={} width={} height={} format={} mips={} array={} samples={} quality={} usage={} bind={} cpu={} misc={}",
            r.ordinal,static_cast<uint32_t>(r.kind),r.id,r.thread,r.renderer,r.caller,callerRVA,hex,r.beforeReadable,r.afterUnchanged,r.texture,r.descriptorValid,
            r.desc.Width,r.desc.Height,static_cast<uint32_t>(r.desc.Format),r.desc.MipLevels,r.desc.ArraySize,r.desc.SampleDesc.Count,r.desc.SampleDesc.Quality,static_cast<uint32_t>(r.desc.Usage),r.desc.BindFlags,r.desc.CPUAccessFlags,r.desc.MiscFlags);
    }
    static void Color(void* renderer,uint32_t id,void* names,const void* props){auto r=Invoke(color_,Kind::Color,renderer,id,names,props,reinterpret_cast<uintptr_t>(_ReturnAddress()));try{Emit(r);}catch(...){}}
    static void Depth(void* renderer,uint32_t id,void* names,const void* props){auto r=Invoke(depth_,Kind::Depth,renderer,id,names,props,reinterpret_cast<uintptr_t>(_ReturnAddress()));try{Emit(r);}catch(...){}}
public:
    static void Checkpoint(uint32_t message){SKSE::log::info("AFW TargetDomain V125: lifecycle message={} records={}",message,count_.load());}
    static void EarlyInstall(){
        // Explicit evidence-only marker. No dependency on AFW enabled state.
        wchar_t exe[MAX_PATH]{};auto module=GetModuleHandleW(nullptr);auto length=GetModuleFileNameW(module,exe,MAX_PATH);
        if(!length||length>=MAX_PATH)return;std::wstring marker(exe);const auto slash=marker.find_last_of(L"/\\");if(slash==std::wstring::npos)return;marker.resize(slash+1);marker+=L"AFWTargetDomainAudit.request";
        if(GetFileAttributesW(marker.c_str())==INVALID_FILE_ATTRIBUTES)return;
        module_=reinterpret_cast<uintptr_t>(module);
        const std::array<uint8_t,20> colorPrefix{0x48,0x8b,0xc4,0x48,0x89,0x58,0x20,0x55,0x56,0x57,0x48,0x8b,0xec,0x48,0x81,0xec,0x80,0,0,0};
        const std::array<uint8_t,15> depthPrefix{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20};
        void* ct=reinterpret_cast<void*>(module_+0xdbc440);void* dt=reinterpret_cast<void*>(module_+0xdbc860);
        if(!Readable(ct,colorPrefix.size())||!Readable(dt,depthPrefix.size())||memcmp(ct,colorPrefix.data(),colorPrefix.size())||memcmp(dt,depthPrefix.data(),depthPrefix.size())){SKSE::log::error("AFW TargetDomain V125: rejected allocator prefix; no hooks installed");return;}
        const auto init=MH_Initialize();if(init!=MH_OK&&init!=MH_ERROR_ALREADY_INITIALIZED){SKSE::log::error("AFW TargetDomain V125: MinHook init rejected status={}",int(init));return;}
        auto a=MH_CreateHook(ct,reinterpret_cast<void*>(&Color),reinterpret_cast<void**>(&color_));
        if(a!=MH_OK){SKSE::log::error("AFW TargetDomain V125: color hook rejected status={}",int(a));return;}
        auto b=MH_CreateHook(dt,reinterpret_cast<void*>(&Depth),reinterpret_cast<void**>(&depth_));
        if(b!=MH_OK){MH_RemoveHook(ct);SKSE::log::error("AFW TargetDomain V125: depth hook rejected status={}",int(b));return;}
        // Enable only our two hooks; do not apply another plugin's queued work.
        a=MH_EnableHook(ct);b=a==MH_OK?MH_EnableHook(dt):a;
        auto applied=a==MH_OK?b:a;
        if(applied!=MH_OK){MH_DisableHook(ct);MH_DisableHook(dt);MH_RemoveHook(ct);MH_RemoveHook(dt);SKSE::log::error("AFW TargetDomain V125: enable rejected status={}",int(applied));return;}
        SKSE::log::info("AFW TargetDomain V125: installed colorRVA=dbc440 depthRVA=dbc860 colorBytes=40 depthBytes=28 readOnly=true limit={}",Limit);
    }
};
}
