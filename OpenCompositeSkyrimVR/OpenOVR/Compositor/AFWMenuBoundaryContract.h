#pragma once
#include "AFWBodyCaptureContract.h"

// Passive callbacks only. No return value is a world-rendering permission.
namespace afw_menu_boundary {
inline constexpr char ActiveExport[] = "OCUAFWMenuBoundaryActiveV1";
inline constexpr char SubmitExport[] = "OCUAFWMenuBoundarySubmitV1";
inline constexpr char OutputExport[] = "OCUAFWMenuWarpOutputV1";
using ActiveFn = bool(__cdecl*)(uint32_t sequence);
using SubmitFn = HRESULT(__cdecl*)(ID3D11DeviceContext*, const afw_capture::NativeFrameV1*);
using OutputFn = void(__cdecl*)(ID3D11DeviceContext*,uint32_t,ID3D11Texture2D*,ID3D11Texture2D*);
}
