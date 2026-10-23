#pragma once
#include <string_view>
namespace afw_compact_trial {
struct PostContract {
    std::string_view name,hash;
    unsigned sourceSlot,sourceTarget,outputTarget;
    bool sourceConnected,allowsNoDepth,newOutput;
    unsigned sourceKind=0;
};
inline constexpr PostContract PostContracts[]{
    {"normal_downsample","51e4483d6724f6c01829e62e4b751443460f7941a480df55df027ebd6c52d933",0,4,6,true,true,true},
    {"ssr_raytrace","a83fb7eb2c79c46934786a38bca56986837c07a5677bd3ec5fff1e21ebd5d6c9",0,6,110,true,true,true},
    {"bloom_vertical","101a41414554a1bf106a7ec4d2fb7c0d6485bd269013455015afd25b994d07c1",0,26,22,true,true,true},
    {"bloom_horizontal","ca4869ffe8d269be5463fab1e994d5cb849d2b42efbf8a1f727311de204e05a2",0,22,24,true,true,true},
    {"hdr_color","74575925d52b1e609a7ac4f721c5ac5a9654d7d8facac3bc706e02fddfd78d00",0,2,26,true,true,true},
    {"hdr_luminance","70d0038ddf5a115d2fdda4c657e589df2c13f743be419b2a8e46f6125a3d01b4",0,26,27,true,true,true},
    {"hdr_reduce","d2457159c4cd5ffd24170638f9766dcc4abccfdbbbe31b420c546d598e37ee34",0,27,28,true,true,true},
    {"hdr_adapt","0044c044b54907019fd94087444018f0200f92ae8959a9c8e8b7d6eee4dc8aef",0,30,31,true,true,true},
    {"volumetric_apply","b41509b62ae8ef25d57831119792d52718847c77d6c24d3c04911be3eed5d81d",0,0,44,true,true,true,1},
    {"fog_reflections","61004d645ac1634bead7e0c049d8e4c3bffef0ff83725237e624cfa23932c867",0,113,1,true,false,false},
    {"water_blend","f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6",0,88,1,false,false,false},
    {"volumetric_composite","61b05505ceb5c0aa70c4eeaca233d5513774c55e8a13a2a2c4a3bf26af5cfc24",0,44,1,false,true,false},
    {"refraction","db4e9b470edc46da0c52507490b21e4dbbfeb4c7d0b369023655ea144dd616e4",0,1,2,true,true,true},
    {"tonemap","37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d",1,2,41,true,false,true},
    {"fullscreen_vr","eeb552f8b0e74aabab5512044f4cee061504a4b27fe9b32b992b316f73d0099a",0,41,114,true,false,true},
    {"ui_composite","622b98f7c48ed59f924f1ffdff5948acb710fca80f08ceb09b9c5903be6d73f4",0,14,114,false,true,false}
};
inline const PostContract* FindPostContract(std::string_view name){
    for(const auto& p:PostContracts)if(p.name==name)return &p;
    return nullptr;
}
inline bool PostSourceTarget(const PostContract& post,unsigned target){
    // Native volumetric filtering alternates the final image between this
    // pair. Select the actual SRV's registered identity, never frame parity.
    return target==post.sourceTarget||(post.name=="normal_downsample"&&target==5)||(post.name=="volumetric_composite"&&target==43)||
        ((post.name=="hdr_color"||post.name=="tonemap")&&target==1)||
        (post.name=="hdr_reduce"&&target>=27&&target<=29);
}
inline bool PostOutputTarget(const PostContract& post,unsigned target){
    return target==post.outputTarget||(post.name=="volumetric_apply"&&target==43)||
        (post.name=="hdr_reduce"&&target>=28&&target<=30)||(post.name=="hdr_adapt"&&target==33);
}
inline bool NativeTonemapInput(unsigned slot,unsigned target){
    // Eye adaptation alternates 31/33. These are exposure images, not the
    // intervening luminance target32; resolve the current bound resource.
    return (slot==0&&target==24)||(slot==2&&(target==31||target==33));
}
}
