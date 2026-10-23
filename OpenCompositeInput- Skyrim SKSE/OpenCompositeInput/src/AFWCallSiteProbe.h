#pragma once

#include <Windows.h>
#include <array>
#include <cstddef>
#include <cstdint>

// Diagnostic observation only. The caller owns the explicit request/frame
// budget. No symbols, file/network access, GPU operations, or owner inference.
// Temporary absolute addresses and module paths never leave this helper.
namespace afw_call_site {
inline constexpr std::size_t MaxFrames=24;
inline constexpr std::size_t ModuleNameCapacity=96;

enum RecordFlags : uint32_t {
    CaptureEmpty=1u<<0,
    StackTruncated=1u<<1,
    FrameQueryFailed=1u<<2,
};
enum FrameFlags : uint32_t {
    ModuleResolved=1u<<0,       // Module base and RVA recovered, not a semantic owner.
    ModuleLookupFailed=1u<<1,
    ModuleNameQueryFailed=1u<<2,
    ModulePathTruncated=1u<<3,
    ModuleNameTruncated=1u<<4,
    ModuleNameSanitized=1u<<5,
    AddressRangeInvalid=1u<<6,
};
struct Frame {
    std::array<char,ModuleNameCapacity> module{};
    uint64_t rva=0;
    uint32_t flags=0;
};
struct Record {
    uint32_t version=1;
    uint32_t recoveredFrameCount=0;
    uint32_t resolvedFrameCount=0;
    uint32_t flags=0;
    std::array<Frame,MaxFrames> frames{};
};

namespace detail {
inline void Label(Frame& frame,const char* text) noexcept {
    frame.module.fill(0);
    for(std::size_t i=0;i+1<frame.module.size()&&text[i];++i)frame.module[i]=text[i];
}
inline void ModuleBasename(Frame& frame,const wchar_t* path,std::size_t length) noexcept {
    frame.module.fill(0);
    if(!path||!length){frame.flags|=ModuleNameQueryFailed;Label(frame,"[name-unavailable]");return;}
    std::size_t begin=0;
    for(std::size_t i=0;i<length;++i)if(path[i]==L'\\'||path[i]==L'/')begin=i+1;
    if(begin==length){frame.flags|=ModuleNameQueryFailed;Label(frame,"[name-unavailable]");return;}
    const auto count=length-begin;
    if(count>=frame.module.size())frame.flags|=ModuleNameTruncated;
    for(std::size_t i=0;i<count&&i+1<frame.module.size();++i){
        const auto value=static_cast<uint32_t>(path[begin+i]);
        if(value>=32&&value<=126)frame.module[i]=static_cast<char>(value);
        else {frame.module[i]='?';frame.flags|=ModuleNameSanitized;}
    }
}
struct ModuleReference {
    HMODULE value=nullptr;
    ~ModuleReference() noexcept {if(value)::FreeLibrary(value);}
    ModuleReference()=default;
    ModuleReference(const ModuleReference&)=delete;
    ModuleReference& operator=(const ModuleReference&)=delete;
};
inline Frame DescribeFrame(const void* address) noexcept {
    Frame frame;
    Label(frame,"[unknown]");
    if(!address){frame.flags=ModuleLookupFailed;return frame;}
    ModuleReference module;
    // FROM_ADDRESS treats the string-typed parameter as an address. Do not use
    // UNCHANGED_REFCOUNT: retain the returned module until its name is queried.
    if(!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
        reinterpret_cast<LPCWSTR>(address),&module.value)){
        frame.flags=ModuleLookupFailed;return frame;
    }
    const auto pc=reinterpret_cast<std::uintptr_t>(address);
    const auto base=reinterpret_cast<std::uintptr_t>(module.value);
    if(pc<base){frame.flags=AddressRangeInvalid;return frame;}
    frame.rva=static_cast<uint64_t>(pc-base);frame.flags=ModuleResolved;
    // Bounded stack storage. An unusually long module path is explicitly
    // unavailable: never mislabel its truncated directory tail as a basename.
    std::array<wchar_t,1024> path{};
    const DWORD length=::GetModuleFileNameW(module.value,path.data(),static_cast<DWORD>(path.size()));
    if(!length){frame.flags|=ModuleNameQueryFailed;Label(frame,"[name-unavailable]");}
    else if(length>=path.size()){
        frame.flags|=ModulePathTruncated;Label(frame,"[path-truncated]");
    }else ModuleBasename(frame,path.data(),length);
    return frame;
}
} // namespace detail

// Retain this frame so skipping one always starts at the caller, even in an
// optimized build. Capture 25 temporary addresses to detect >24 truthfully.
__declspec(noinline) inline Record CaptureCallSite() noexcept {
    Record result;
    std::array<void*,MaxFrames+1> addresses{};
    const USHORT count=::CaptureStackBackTrace(1,static_cast<DWORD>(addresses.size()),addresses.data(),nullptr);
    if(!count){result.flags=CaptureEmpty;return result;}
    if(count>MaxFrames)result.flags|=StackTruncated;
    result.recoveredFrameCount=static_cast<uint32_t>(count>MaxFrames?MaxFrames:count);
    for(uint32_t i=0;i<result.recoveredFrameCount;++i){
        auto& frame=result.frames[i];frame=detail::DescribeFrame(addresses[i]);
        if(frame.flags&ModuleResolved)++result.resolvedFrameCount;
        if(frame.flags&(ModuleLookupFailed|ModuleNameQueryFailed|AddressRangeInvalid))result.flags|=FrameQueryFailed;
    }
    return result;
}
} // namespace afw_call_site
