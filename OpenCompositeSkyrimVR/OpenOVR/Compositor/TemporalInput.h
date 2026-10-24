#pragma once
#include <d3d11.h>
#include <cmath>
#include "DlssContracts.h"

namespace temporal_input {
enum class Kind { Color, Motion, Depth, Mask };
// Copy-compatible typed storage. An sRGB view does not change the stored bytes;
// use UNORM storage for UAV outputs and declare the transfer function to the SDK.
inline DXGI_FORMAT StorageFormat(DXGI_FORMAT f) {
    if (f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_TYPELESS)
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    return f;
}
inline bool Valid(ID3D11Texture2D* texture, const D3D11_BOX* box,
    uint32_t width, uint32_t height, Kind kind) {
    if (!texture) return false;
    D3D11_TEXTURE2D_DESC d{}; texture->GetDesc(&d);
    if (d.SampleDesc.Count != 1 || d.ArraySize != 1 || d.MipLevels != 1) return false;
    const dlss_contract::Region r = box ? dlss_contract::Region{
        box->left,box->top,box->front,box->right,box->bottom,box->back} : dlss_contract::Region{};
    if (!dlss_contract::ValidInputRegion(d.Width,d.Height,width,height,box ? &r : nullptr)) return false;
    switch (kind) {
    case Kind::Color: return StorageFormat(d.Format)==DXGI_FORMAT_R8G8B8A8_UNORM
        || d.Format==DXGI_FORMAT_R16G16B16A16_FLOAT;
    case Kind::Motion: return d.Format==DXGI_FORMAT_R16G16_FLOAT;
    case Kind::Depth: return d.Format==DXGI_FORMAT_R32_FLOAT
        || d.Format==DXGI_FORMAT_R32_TYPELESS || d.Format==DXGI_FORMAT_D32_FLOAT;
    case Kind::Mask: return d.Format==DXGI_FORMAT_R8_UNORM;
    }
    return false;
}
inline bool Dimensions(uint32_t w,uint32_t h,uint32_t outW,uint32_t outH) {
    return w && h && outW>=w && outH>=h && outW<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION
        && outH<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
}
} // namespace temporal_input
