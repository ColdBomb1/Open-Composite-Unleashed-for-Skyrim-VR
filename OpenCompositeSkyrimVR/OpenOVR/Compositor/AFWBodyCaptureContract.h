#pragma once
#include <cstdint>
#include <d3d11.h>

// Optional same-process, synchronous, capture-only callback. No pointer is
// retained by the receiver. It queues GPU copies before returning. This ABI is
// independent of the production render-target bridge and never supplies warp inputs.
namespace afw_capture {
inline constexpr char ExportName[] = "OCUAFWCaptureBodyPairV1";
struct NativeFrameV1 {
    uint32_t byteSize = sizeof(NativeFrameV1);
    uint32_t version = 1;
    uint32_t sequence = 0;
    uint32_t eye = 0;
    ID3D11Texture2D* color = nullptr; // Original submitted color, NOT AFW/OC-upscaled output.
    ID3D11Texture2D* depth = nullptr; // R32_FLOAT main depth extracted at the submit/cache boundary.
    uint64_t mainDepthIdentity = 0;  // Identity of the original depth-stencil resource.
    D3D11_BOX colorRect{};
    D3D11_BOX depthRect{};
    float jitterX = 0, jitterY = 0; // OC-managed render jitter, pixels; zero when disabled.
    uint32_t flags = 0;
    uint32_t colorSpace = 0; // OpenVR EColorSpace numeric value, separate from DXGI format.
    float viewProjection[16]{}; // Renderer RSS row-major; valid only with flag.
};
enum : uint32_t { ColorFlipV = 1, OCJitterEnabled = 2, ViewProjectionValid = 4 };
using CaptureBodyPairV1 = HRESULT(__cdecl*)(ID3D11DeviceContext*, const NativeFrameV1*);
static_assert(sizeof(void*) == 8 && sizeof(NativeFrameV1) == 168);
} // namespace afw_capture
