#pragma once
// OFFLINE integration prototype. No runtime hook, export, native-goal input or
// capture arming. Intentionally compiled only by the dedicated test target.
#ifndef OCU_AFW_NATIVE_LAYER_TEST
#error Native layer integration has not passed the live producer acceptance gates
#endif
#include "../OpenOVR/Compositor/AFWNativeLayerContract.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <array>

namespace afw_native_layer {
template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
struct PlaneSet {
    // Borrowed shader views: color, device depth, backward UV MV, provenance
    // (base) or exact visible opaque coverage (layer). Single-eye, single mip.
    std::array<ID3D11ShaderResourceView*, 4> views{};
};
struct NativeLayer { Metadata metadata; PlaneSet planes; };
struct CompositeResult {
    FrameKey key;
    // color, depth, motion, owner, decision; independent of all input resources.
    std::array<Ptr<ID3D11Texture2D>, 5> textures;
    bool queued = false; // not a GPU completion signal or a whole-frame quality claim
};
class Composite {
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext> deferred_;
    Ptr<ID3D11ComputeShader> shader_;
public:
    HRESULT Initialize(ID3D11Device* device);
    // Clears result first, including on failure, so a caller cannot reuse the
    // last valid player's surface after a stale/partial/other-eye request.
    HRESULT Run(ID3D11DeviceContext* immediate, const FrameKey& key, const PlaneSet& base,
        const NativeLayer& layer, CompositeResult& result);
};
}
