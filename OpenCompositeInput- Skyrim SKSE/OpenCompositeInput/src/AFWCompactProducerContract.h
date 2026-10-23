#pragma once
#include <d3d11.h>
#include <cstdint>

// Versioned same-process interface. All pointers are borrowed for the call;
// the producer retains its device, shader objects and immutable source bytes.
// Input owns native allocation/camera/UI/XR qualification. CS owns compiler
// recipes and feature producers. Neither DLL infers compact mode from width.
namespace afw_compact_producer {
inline constexpr uint32_t Version=2, CompleteReadiness=127;
inline constexpr char ExportName[]="CommunityShadersAFWCompactV2";
struct Frame {uint64_t generation;uint32_t sequence,physicalEye,width,height;};
struct Interface {
    uint32_t version,size;
    bool (*prepare)(ID3D11Device*,const wchar_t* nativeRoot,const wchar_t* overlayRoot,const wchar_t* cacheRoot);
    bool (*seal)(uint64_t,ID3D11ShaderResourceView*,ID3D11DeviceChild* const*,uint32_t,uint32_t readiness);
    bool (*begin)(const Frame*);
    bool (*end)();
    uint32_t (*shaderCount)();
    // Borrowed shader objects stay owned by CS. Copy and seal both validate
    // the exact catalog; concurrent new compilation prevents sealing it.
    bool (*copyCatalog)(ID3D11DeviceChild**,uint32_t capacity,uint32_t* count);
    // Healthy allocation transition outside a frame. Never a packed fallback
    // or fault reset; explicit new tagged resources and readiness must reseal.
    bool (*openEpoch)(uint64_t nextGeneration);
};
using GetInterface=const Interface*(*)(uint32_t version);
static_assert(sizeof(Frame)==24);
static_assert(sizeof(Interface)==64);
}
