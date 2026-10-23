#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>

// Creation-epoch contract for the native packed-width producer. It is not
// installed in the live renderer yet. One-eye storage must be selected BEFORE
// the native function derives downsample chains and aliases, not by halving
// individual allocator arguments afterward. Physical camera indices remain
// 0/1 in the VR constant-buffer ABI independently of image-slot count.
namespace afw_compact_creation {
enum class Mode { NativeStereo, CompactSource };
struct Readiness {
    bool nativeCreationVerified=false;
    bool shaderVariantsComplete=false;
    bool cameraAndViewportQualified=false;
    bool featureTargetsAndDispatchQualified=false;
    bool crossEyeAndTemporalOwnershipQualified=false;
    bool independentTargetsAndUIQualified=false;
    bool submissionQualified=false;
    constexpr bool Complete()const noexcept {
        return nativeCreationVerified&&shaderVariantsComplete&&cameraAndViewportQualified&&
            featureTargetsAndDispatchQualified&&crossEyeAndTemporalOwnershipQualified&&
            independentTargetsAndUIQualified&&submissionQualified;
    }
};
struct Domain {
    uint32_t eyeWidth=0,eyeHeight=0,sceneWidth=0,imageSlots=0;
    Mode mode=Mode::NativeStereo;
    bool valid=false;
};
inline Domain BeginCreation(uint32_t width,uint32_t height,Mode mode,const Readiness& ready)noexcept {
    Domain d{};
    // An equivalent native reference must be representable at the SAME eye grid.
    // Refuse invalid requests rather than silently reducing resolution or
    // running native shaders against compact allocations as a fallback.
    if((mode!=Mode::NativeStereo&&mode!=Mode::CompactSource)||
       width<2||height<2||width>std::numeric_limits<uint32_t>::max()/2||
       (mode==Mode::CompactSource&&!ready.Complete()))return d;
    d.eyeWidth=width;d.eyeHeight=height;d.mode=mode;
    d.imageSlots=mode==Mode::CompactSource?1u:2u;
    d.sceneWidth=width*d.imageSlots;d.valid=true;return d;
}
// A compact epoch cannot fall back to packed native shaders on a later frame.
// Losing qualification requires suspending that path and recreating a coherent
// native epoch; a save reload itself did not recreate targets in V125.
using ColorProperties=std::array<uint8_t,40>;
using DepthProperties=std::array<uint8_t,28>;
inline uint32_t U32(const ColorProperties& p,size_t offset)noexcept {
    uint32_t value=0;std::memcpy(&value,p.data()+offset,4);return value;
}
enum class Action { Unchanged, PreserveIndependentWidth, Reject };
struct ColorArgument {
    ColorProperties owned{};
    Action action=Action::Reject;
    const ColorProperties* original=nullptr;
    const void* Pointer()const noexcept {
        return action==Action::Reject?nullptr:
            action==Action::Unchanged?original->data():owned.data();
    }
};
inline ColorArgument PrepareColor(const Domain& d,uint32_t target,const ColorProperties& original)noexcept {
    ColorArgument r{};r.original=&original;
    if(!d.valid||target>=125)return r;
    r.action=Action::Unchanged;
    if(d.mode==Mode::NativeStereo)return r;
    // Only these independently-sized producers read half the scene width.
    // Book targets use eye HEIGHT directly and need no correction. Fixed UI,
    // shadows, and cube maps also remain with their native independent producer.
    if(target!=16&&target!=17&&target!=76)return r;
    const uint32_t expectedHeight=target==76?d.eyeHeight:d.eyeHeight/2;
    if(U32(original,0)!=d.sceneWidth/2||U32(original,4)!=expectedHeight||
       U32(original,16)!=0xffffffffu){r.action=Action::Reject;return r;}
    r.owned=original;
    std::memcpy(r.owned.data(),&d.eyeWidth,4);
    r.action=Action::PreserveIndependentWidth;return r;
}
struct ParentMipChain {
    uint32_t target=0,width=0,height=0,mips=0,array=0,samples=0;
};
inline bool AliasMatchesParent(const ColorProperties& alias,const ParentMipChain& p)noexcept {
    const uint32_t mip=U32(alias,16);
    if(!p.width||!p.height||!p.mips||p.array!=1||p.samples!=1||
       U32(alias,20)!=p.target||mip>=p.mips||mip>=32)return false;
    const uint32_t w=p.width>>mip,h=p.height>>mip;
    return U32(alias,0)==(w?w:1u)&&U32(alias,4)==(h?h:1u);
}
}
