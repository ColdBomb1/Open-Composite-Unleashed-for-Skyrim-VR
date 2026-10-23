#pragma once
#include <d3d11.h>
#include <array>
#include <cstring>
#include <span>

// Immutable original creation descriptors attached by the public layout hook.
// D3D11 has no input-layout descriptor getter and does not guarantee that
// recreating a layout returns the same object. Pointer equality cannot recover
// its input frequencies. Unknown/malformed metadata is explicit, never guessed.
namespace afw_input_layout {
inline constexpr GUID Layout{0x73c83023,0x35ce,0x481a,{0xb4,0x93,0xc1,0x10,0xa2,0x96,0x00,0x98}};
struct Element {char semantic[64]{};UINT index{},format{},slot{},offset{},classification{},step{};};
static_assert(sizeof(Element)==88);
inline bool Matches(ID3D11InputLayout* layout,std::span<const D3D11_INPUT_ELEMENT_DESC> requested){
    if(!layout||requested.empty()||requested.size()>32)return false;
    UINT bytes=UINT(requested.size()*sizeof(Element));std::array<Element,32> captured{};
    if(FAILED(layout->GetPrivateData(Layout,&bytes,captured.data()))||bytes!=requested.size()*sizeof(Element))return false;
    for(size_t i=0;i<requested.size();++i){const auto& a=captured[i];const auto& b=requested[i];
        if(!b.SemanticName||!memchr(a.semantic,0,sizeof(a.semantic))||strcmp(a.semantic,b.SemanticName)||
           a.index!=b.SemanticIndex||a.format!=b.Format||a.slot!=b.InputSlot||a.offset!=b.AlignedByteOffset||
           a.classification!=b.InputSlotClass||a.step!=b.InstanceDataStepRate)return false;
    }return true;
}
}
