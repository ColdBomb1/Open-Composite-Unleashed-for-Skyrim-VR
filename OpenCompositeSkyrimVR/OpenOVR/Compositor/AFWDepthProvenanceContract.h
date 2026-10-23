#pragma once
#include <d3d11.h>
#include <cstdint>

// Read-only, same-process observation. Neither export grants a render exception
// or changes the bridge, native-hand lifetime, or AFW output policy.
namespace afw_depth_provenance {
inline constexpr char ActiveExport[] = "OCUAFWDepthProvenanceActiveV1";
inline constexpr char ObserveExport[] = "OCUAFWDepthProvenanceObserveV1";
using ActiveFn = bool(__cdecl*)(ID3D11DeviceContext*, uint32_t);
using ObserveFn = void(__cdecl*)(ID3D11DeviceContext*, uint32_t, uint32_t);
} // namespace afw_depth_provenance
