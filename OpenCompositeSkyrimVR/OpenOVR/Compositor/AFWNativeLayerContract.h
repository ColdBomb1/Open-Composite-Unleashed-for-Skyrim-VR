#pragma once
#include <cmath>
#include <cstdint>

// Proposed internal contract, NOT an exported ABI or a ready runtime producer.
// NativePlayerProbe's raw MRTs deliberately cannot satisfy this contract yet.
namespace afw_native_layer {
enum class Origin : uint32_t { Unknown, TopLeft, BottomLeft };
enum class Depth : uint32_t { Unknown, DeviceZeroToOne, DeviceOneToZero };
enum class Motion : uint32_t { Unknown, PreviousMinusCurrentUnjitteredEyeUV };
enum class Color : uint32_t { Unknown, Linear, GammaEncoded };
enum class Stage : uint32_t { Unknown, RawMaterialMRT, ShadedPreTemporal, PostTemporal };
enum class Visibility : uint32_t { Unknown, PlayerSelfOnly, CurrentTargetScene };
enum class Content : uint32_t { Unknown, OpaquePlayer, TransparentOrHUD };
enum class Status : uint32_t { Unavailable, Partial, Ready, ReadyEmpty };
enum class Owner : uint32_t { Unknown, World, NativePlayer, HistoricalPlayer, HUD };
enum class Decision : uint32_t { Base, NativePlayer, InvalidCoverage, InvalidNativeTuple, EmptyLayer };

// Every plane shares this exact grid. No implicit crop, flip, scale, jitter
// removal, exposure adjustment or other-eye MV conversion happens in composite.
// View keys identify actual camera/projection samples, not a resource pointer.
// Pipeline identifies the common shading/postprocessing/color-transform domain;
// equal dimensions and color encoding alone do not establish equal stages.
// Producer must attest motion endpoints against the consumer's last evaluated
// SAME-EYE history, not just say that its raw game MRT was copied correctly.
struct FrameKey {
    uint64_t epoch = 0, frame = 0, previousFrame = 0;
    uint64_t view = 0, previousView = 0, pipeline = 0;
    uint32_t width = 0, height = 0, eye = 2;
    Origin origin = Origin::Unknown;
    Depth depth = Depth::Unknown;
    Motion motion = Motion::Unknown;
    Color color = Color::Unknown;
    float jitterX = 0, jitterY = 0, previousJitterX = 0, previousJitterY = 0;
    float preExposure = 1;
    bool operator==(const FrameKey&) const = default;
};

inline bool Valid(const FrameKey& f) {
    return f.epoch && f.previousFrame && f.frame > f.previousFrame && f.view && f.previousView && f.pipeline &&
        f.width && f.height && f.width <= 16384 && f.height <= 16384 && f.eye < 2 &&
        (f.origin == Origin::TopLeft || f.origin == Origin::BottomLeft) &&
        (f.depth == Depth::DeviceZeroToOne || f.depth == Depth::DeviceOneToZero) &&
        f.motion == Motion::PreviousMinusCurrentUnjitteredEyeUV &&
        (f.color == Color::Linear || f.color == Color::GammaEncoded) &&
        std::isfinite(f.jitterX) && std::isfinite(f.jitterY) &&
        std::isfinite(f.previousJitterX) && std::isfinite(f.previousJitterY) &&
        std::isfinite(f.preExposure) && f.preExposure > 0;
}

struct Metadata {
    FrameKey key;
    Status status = Status::Unavailable;
    Stage stage = Stage::Unknown;
    Visibility visibility = Visibility::Unknown;
    Content content = Content::Unknown;
    bool motionEndpointsVerified = false;
};

enum class Rejection {
    None, FrameContract, LayerUnavailable, UnfinishedShading, UnresolvedSceneVisibility,
    UnsupportedContent, UnverifiedMotion
};
inline Rejection Validate(const FrameKey& consumer, const Metadata& layer) {
    if (!Valid(consumer) || !Valid(layer.key) || consumer != layer.key) return Rejection::FrameContract;
    if (layer.status != Status::Ready && layer.status != Status::ReadyEmpty) return Rejection::LayerUnavailable;
    if (layer.stage != Stage::ShadedPreTemporal) return Rejection::UnfinishedShading;
    if (layer.visibility != Visibility::CurrentTargetScene) return Rejection::UnresolvedSceneVisibility;
    if (layer.content != Content::OpaquePlayer) return Rejection::UnsupportedContent;
    if (!layer.motionEndpointsVerified) return Rejection::UnverifiedMotion;
    return Rejection::None;
}
} // namespace afw_native_layer
