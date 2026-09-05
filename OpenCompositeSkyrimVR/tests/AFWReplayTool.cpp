// Deterministic GPU replay tool for one AFWCaptures/Capture-* bundle.
//
// Build from a Visual Studio x64 developer prompt:
//   cl /nologo /EHsc /O2 /std:c++17 /Fe:gpu_afw_replay.exe AFWReplayTool.cpp /link d3d11.lib d3dcompiler.lib dxgi.lib
//
// Usage:
//   gpu_afw_replay.exe <capture-folder> [options]
// Options:
//   --mv-scale <n>             Override captured AFW motion-vector scale.
//   --mv-scale-x <n>           Override only horizontal MV scale in the shader.
//   --mv-scale-y <n>           Override only vertical MV scale in the shader.
//   --rotation-scale <n>       Scale captured rotation away from identity.
//   --pose-yaw-radians <n>     Replace captured pose rotation with direct Y-axis yaw.
//   --translation-scale <n>    Multiply the captured matrix translation.
//   --transpose-matrix         Transpose the captured pose matrix.
//   --invert-matrix            Invert the captured pose matrix.
//   --z-conjugate              Apply F*M*F with F=diag(1,1,-1,1).
//   --no-confidence-blend      Use warped color whenever reprojection is valid.
//   --forward-splat            Overlay a source-to-target depth-tested forward warp.
//   --forward-splat-other-eye  Overlay current other-eye color/depth in target-eye space.
//   --splat-radius <0|1>       Forward-warp footprint radius (default: 0).
//   --splat-crack-fill         Fill only one-pixel holes bracketed by matching depths.
//   --splat-near <raw-depth>   Preserve source pixels below this first-person guard.
//   --target-motion-vectors    Diagnostic oracle: use the real target frame's MV.
//   --source-motion-vectors    Force previous same-eye MV on guide-layout captures.
//   --other-eye-motion-vectors Use current authoritative other-eye MV guidance.
//   --other-eye-fov-remap      Sample other-eye MV at the matching tangent-space ray.
//   --other-eye-depth-remap    Include stereo pose and source depth in that remap.
//   --other-eye-vector-transform  Convert the other-eye MV endpoint into source-eye UV.
//   --other-eye-translation-scale <n>  Metres-to-depth units for stereo remap.
//   --history-mv-weight <n>     Blend previous same-eye MV into other-eye guidance.
//   --history-mv-reject <n>     Use same-eye MV when guide disagreement exceeds n UV.
//   --guide-reject <n>           Override a captured runtime guide rejection threshold.
//   --camera-residual-threshold <n>  Relative squared threshold for temporal object residuals.
//   --camera-residual-scale <n>   Scale temporal object residuals after exact camera reprojection.
//   --stereo-fill-threshold <n>   Replace low-confidence temporal pixels from the current other eye.
//   --stereo-fill-all             Diagnostic: reconstruct every valid pixel from the current other eye.
//   --stereo-search-radius <0..16> Gather depth-tested current-eye coverage near a backward stereo lookup.
//   --runtime-stereo-mode <n>    Override captured runtime stereo enable (0 disables it).
//   --runtime-stereo-scale <n>   Rebuild captured runtime stereo transforms at this units/metre scale.
//   --runtime-stereo-confidence <n> Override runtime low-confidence fill threshold.
//   --runtime-stereo-radius <0..32> Override runtime forward-gather horizontal radius.
//   --runtime-stereo-vertical-radius <0..4> Override runtime forward-gather vertical radius.
//   --runtime-stereo-near <n>    Override runtime raw-depth near/first-person guard.
//   --runtime-stereo-depth-ratio <n> Also fill when temporal/current-stereo depths disagree.
//   --runtime-stereo-disparity <n> Also fill when those depths imply n pixels of stereo disagreement.
//   --runtime-stereo-mv-disagreement <n> Also fill where current/history MV fields disagree.
//   --runtime-stereo-backward   Bypass forward ownership search for diagnosis.
//   --roi <x0> <y0> <x1> <y1> Print RGB error for a region of interest.
//   --point-sampling             Use nearest-neighbour sampling instead of bilinear.
//   --mv-iterations <1..4>     Fixed-point iterations for temporal MV advection.
//   --mv-advection <n>         Fraction of the predicted displacement used to advect MV.
//   --capture-fit-mv           Diagnostic affine fit from source MV to this capture's target MV.
//   --tag <name>               Output filename stem (default: offline_replay).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

namespace fs = std::filesystem;

struct TextureHeader {
    char magic[8];
    uint32_t version;
    uint32_t headerBytes;
    uint32_t width;
    uint32_t height;
    uint32_t dxgiFormat;
    uint32_t bytesPerPixel;
    uint32_t packedRowBytes;
};
static_assert(sizeof(TextureHeader) == 36);

struct TextureDump {
    TextureHeader header = {};
    std::vector<uint8_t> pixels;
};

struct ReplayOptions {
    fs::path captureFolder;
    std::string tag = "offline_replay";
    bool overrideMvScale = false;
    float mvScale = 0.0f;
    bool overrideMvScaleX = false;
    bool overrideMvScaleY = false;
    float mvScaleX = 0.0f;
    float mvScaleY = 0.0f;
    float rotationScale = 1.0f;
    bool overridePoseYaw = false;
    float poseYawRadians = 0.0f;
    float translationScale = 1.0f;
    bool transposeMatrix = false;
    bool invertMatrix = false;
    bool zConjugate = false;
    bool noConfidenceBlend = false;
    bool forwardSplat = false;
    bool forwardSplatOtherEye = false;
    int splatRadius = 0;
    bool splatCrackFill = false;
    float splatNear = 0.0f;
    bool targetMotionVectors = false;
    bool sourceMotionVectors = false;
    bool otherEyeMotionVectors = false;
    bool otherEyeFovRemap = false;
    bool otherEyeDepthRemap = false;
    bool otherEyeVectorTransform = false;
    float otherEyeTranslationScale = 72.0f;
    bool overrideOtherEyeTranslationScale = false;
    float bodyTranslationScale = 72.0f;
    bool overrideBodyTranslationScale = false;
    float historyMvWeight = 0.0f;
    float historyMvReject = 0.0f;
    bool overrideGuideReject = false;
    float guideReject = 0.0f;
    bool overrideCameraResidualThreshold = false;
    float cameraResidualThreshold = 0.0025f;
    bool overrideCameraResidualScale = false;
    float cameraResidualScale = 1.0f;
    bool stereoFill = false;
    bool stereoFillAll = false;
    float stereoFillThreshold = 0.25f;
    int stereoSearchRadius = 0;
    bool overrideRuntimeStereoMode = false;
    float runtimeStereoMode = 1.0f;
    bool overrideRuntimeStereoConfidence = false;
    float runtimeStereoConfidence = 0.95f;
    bool overrideRuntimeStereoRadius = false;
    int runtimeStereoRadius = 12;
    bool overrideRuntimeStereoVerticalRadius = false;
    int runtimeStereoVerticalRadius = 1;
    bool overrideRuntimeStereoNear = false;
    float runtimeStereoNear = 0.87f;
    bool overrideRuntimeStereoDepthRatio = false;
    float runtimeStereoDepthRatio = 1.1f;
    bool overrideRuntimeStereoDisparity = false;
    float runtimeStereoDisparity = 1.0f;
    bool overrideRuntimeStereoMvDisagreement = false;
    float runtimeStereoMvDisagreement = 0.005f;
    bool runtimeStereoBackward = false;
    bool roiEnabled = false;
    int roi[4] = {};
    bool pointSampling = false;
    int mvIterations = 1;
    float mvAdvection = 1.0f;
    bool captureFitMv = false;
};

static const char* kForwardScatterHLSL = R"(
Texture2D<float4> prevColor     : register(t0);
Texture2D<float2> motionVectors : register(t1);
Texture2D<float>  depthTex      : register(t2);
Texture2D<float>  targetDepthTex : register(t3);
Texture2D<float2> sameEyeGameMv : register(t4);
Texture2D<float2> sameEyeCameraMv : register(t5);
Texture2D<float> sameEyeSourceDepth : register(t6);
Texture2D<float4> sameEyeSourceColor : register(t7);
Texture2D<float2> currentOtherCameraMv : register(t8);
RWTexture2D<float4> output      : register(u0);
RWTexture2D<uint> atomicDepth   : register(u1);
SamplerState linearClamp        : register(s0);

cbuffer WarpParams : register(b0) {
    row_major float4x4 poseDeltaMatrix; // SOURCE view -> TARGET view in this pass
    float2 resolution;
    float nearZ, farZ;
    float targetFovTanLeft, targetFovTanRight, targetFovTanUp, targetFovTanDown;
    float sourceFovTanLeft, sourceFovTanRight, sourceFovTanUp, sourceFovTanDown;
    float depthScale;
    float edgeFadeWidth;
    float nearFadeDepth;
    float debugMode;
    float2 depthResolution;
    float2 sourceFlip;
    float2 targetFlip;
    float mvScale;
    float temporalMode;
};

float LinearizeDepth(float d) {
    float denom = farZ - d * (farZ - nearZ);
    return (abs(denom) > 0.0001) ? (nearZ * farZ / denom) : farZ;
}

float GetSourceRawDepth(uint2 sourcePixel) {
    float2 textureUV = ((float2)sourcePixel + 0.5) / resolution;
    float2 sourceUV = lerp(textureUV, 1.0 - textureUV, sourceFlip);
    float2 depthTextureUV = lerp(sourceUV, 1.0 - sourceUV, sourceFlip);
    int2 depthMax = int2((int)depthResolution.x - 1,
        (int)depthResolution.y - 1);
    int2 depthPixel = clamp((int2)(depthTextureUV * depthResolution),
        int2(0, 0), depthMax);
    return depthTex[depthPixel];
}

bool ProjectSourceToTarget(float2 sourceUV, float linearDepth,
    out float2 targetUV, out float targetDepth) {
    float scaledDepth = max(linearDepth * depthScale, 0.001);
    float tanX = lerp(sourceFovTanLeft, sourceFovTanRight, sourceUV.x);
    float tanY = lerp(sourceFovTanUp, sourceFovTanDown, sourceUV.y);
    float3 sourceViewPos = float3(tanX * scaledDepth, tanY * scaledDepth, -scaledDepth);
    float3 targetViewPos = mul(poseDeltaMatrix, float4(sourceViewPos, 1.0)).xyz;
    targetDepth = -targetViewPos.z;
    if (targetDepth <= 0.001) {
        targetUV = float2(-2.0, -2.0);
        return false;
    }
    float targetTanX = targetViewPos.x / targetDepth;
    float targetTanY = targetViewPos.y / targetDepth;
    targetUV = float2(
        (targetTanX - targetFovTanLeft) / (targetFovTanRight - targetFovTanLeft),
        (targetTanY - targetFovTanUp) / (targetFovTanDown - targetFovTanUp));
    return true;
}

bool GetForwardSample(uint2 sourcePixel, out float2 targetUV,
    out float targetDepth, out float4 color) {
    float2 textureUV = ((float2)sourcePixel + 0.5) / resolution;
    float2 sourceUV = lerp(textureUV, 1.0 - textureUV, sourceFlip);
    float2 depthTextureUV = lerp(sourceUV, 1.0 - sourceUV, sourceFlip);
    float rawDepth = GetSourceRawDepth(sourcePixel);
    // A same-time stereo world fill must not treat the locally rendered player
    // body as ordinary scene geometry. The previous same-eye temporal result
    // already has that body's correct eye-space placement; projecting the
    // other eye's hand over it creates the large cutouts seen at the wrists.
    if (temporalMode < 0.5 && rawDepth < 0.95) {
        float maxResidual = 0.0;
        int2 sourceLimit = int2((int)resolution.x - 1,
            (int)resolution.y - 1);
        [unroll] for (int oy = -2; oy <= 2; ++oy) {
            [unroll] for (int ox = -2; ox <= 2; ++ox) {
                int2 samplePixel = clamp(int2(sourcePixel) + int2(ox, oy),
                    int2(0, 0), sourceLimit);
                maxResidual = max(maxResidual, length(
                    motionVectors[samplePixel]
                    - currentOtherCameraMv[samplePixel]));
            }
        }
        if (maxResidual > 0.005)
            return false;
    }
    float linearDepth = LinearizeDepth(rawDepth);
    if (!ProjectSourceToTarget(sourceUV, linearDepth, targetUV, targetDepth))
        return false;

    float2 mv = motionVectors[sourcePixel];
    if (sourceFlip.y > 0.5)
        mv.y = -mv.y;
    // The captured backward shader uses sourceUV = poseBackward(targetUV) -
    // mv*mvScale. Its first-order inverse is targetUV = poseForward(sourceUV)
    // + mv*mvScale. A captured override of -0.45 therefore moves the forward
    // sample in the same direction as the validated +0.45 backward candidate.
    targetUV += mv * mvScale;
    color = prevColor[sourcePixel];
    return !any(targetUV < 0.0) && !any(targetUV >= 1.0);
}

bool IsStableBodyCore(int2 pixel) {
    return sameEyeSourceDepth[pixel] < 0.95
        && length(sameEyeGameMv[pixel] - sameEyeCameraMv[pixel]) > 0.01;
}

bool OccludedByStableNearField(int2 targetPixel, float candidateDepth) {
    if (temporalMode >= 0.5 || any(targetPixel < 0)
        || targetPixel.x >= (int)resolution.x
        || targetPixel.y >= (int)resolution.y)
        return false;

    // Preserve the local-player silhouette already present in the temporal
    // same-eye result. Depth alone is not a safe classifier because the hand,
    // sleeve, and oblique ground overlap in raw-depth space. Their game motion
    // instead disagrees strongly with the reconstructed camera field.
    int2 limit = int2((int)resolution.x - 1,
        (int)resolution.y - 1);
    [unroll] for (int oy = -3; oy <= 3; ++oy) {
        [unroll] for (int ox = -3; ox <= 3; ++ox) {
            int2 samplePixel = clamp(targetPixel + int2(ox, oy),
                int2(0, 0), limit);
            if (IsStableBodyCore(samplePixel))
                return true;
        }
    }
    return false;
}

[numthreads(8, 8, 1)]
void CSStableBodyRestore(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y
        || !OccludedByStableNearField(int2(tid.xy), 0.0))
        return;

    // Skyrim's first-person body is camera-relative during locomotion. Copying
    // its previous same-eye sample at the same pixel is a better predictor than
    // applying the scene reprojection, which can punch holes through the hand.
    output[tid.xy] = sameEyeSourceColor[tid.xy];
}

// First-person hands/body are not a disocclusion-fill problem.  Preserve their
// target-eye silhouette and use its already-warped depth to gather the matching
// current-frame color from the rendered eye.  This avoids the holes and jagged
// ownership produced when a forward point cloud is used for very near geometry.
[numthreads(8, 8, 1)]
void CSNearGather(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;

    float rawTargetDepth = targetDepthTex[tid.xy];
    float2 motionResidual = sameEyeGameMv[tid.xy]
        - sameEyeCameraMv[tid.xy];
    bool firstPersonMotion = length(motionResidual) > 0.01;
    if (rawTargetDepth >= __SPLAT_NEAR__ && !firstPersonMotion)
        return;

    if (firstPersonMotion) {
        float sourceRawDepth = sameEyeSourceDepth[tid.xy];
        if (sourceRawDepth < 0.95)
            rawTargetDepth = sourceRawDepth;
    }

    float2 targetTextureUV = ((float2)tid.xy + 0.5) / resolution;
    float2 targetUV = lerp(targetTextureUV, 1.0 - targetTextureUV, targetFlip);
    float targetLinearDepth = max(LinearizeDepth(rawTargetDepth) * depthScale,
        0.001);
    float targetTanX = lerp(targetFovTanLeft, targetFovTanRight, targetUV.x);
    float targetTanY = lerp(targetFovTanUp, targetFovTanDown, targetUV.y);
    float3 sourcePosition = mul(poseDeltaMatrix, float4(
        targetTanX * targetLinearDepth, targetTanY * targetLinearDepth,
        -targetLinearDepth, 1.0)).xyz;
    float sourceLinearDepth = -sourcePosition.z;
    if (sourceLinearDepth <= 0.001)
        return;
    float2 sourceUV = float2(
        (sourcePosition.x / sourceLinearDepth - sourceFovTanLeft)
            / (sourceFovTanRight - sourceFovTanLeft),
        (sourcePosition.y / sourceLinearDepth - sourceFovTanUp)
            / (sourceFovTanDown - sourceFovTanUp));
    if (any(sourceUV < 0.0) || any(sourceUV >= 1.0))
        return;
    float2 sourceTextureUV = lerp(sourceUV, 1.0 - sourceUV, sourceFlip);
    output[tid.xy] = prevColor.SampleLevel(linearClamp, sourceTextureUV, 0);
}

bool GetBodyForwardSample(uint2 sourcePixel, out float2 targetUV,
    out float targetDepth, out float4 color) {
    float rawDepth = sameEyeSourceDepth[sourcePixel];
    float2 gameMv = sameEyeGameMv[sourcePixel];
    // Depth by itself cannot separate an oblique hand/sleeve from the ground.
    // The player body instead has almost no Skyrim game MV during locomotion,
    // while the reconstructed camera field contains the full world motion.
    // Dilate that ownership signal slightly because vectors at rasterized body
    // edges intermittently belong to the newly exposed background.
    float maxResidual = 0.0;
    int2 sourceLimit = int2((int)resolution.x - 1,
        (int)resolution.y - 1);
    [unroll] for (int oy = -2; oy <= 2; ++oy) {
        [unroll] for (int ox = -2; ox <= 2; ++ox) {
            int2 samplePixel = clamp(int2(sourcePixel) + int2(ox, oy),
                int2(0, 0), sourceLimit);
            maxResidual = max(maxResidual, length(
                sameEyeGameMv[samplePixel] - sameEyeCameraMv[samplePixel]));
        }
    }
    if (rawDepth >= 0.95 || maxResidual <= 0.01)
        return false;

    float2 textureUV = ((float2)sourcePixel + 0.5) / resolution;
    float2 sourceUV = lerp(textureUV, 1.0 - textureUV, sourceFlip);
    if (!ProjectSourceToTarget(sourceUV, LinearizeDepth(rawDepth),
            targetUV, targetDepth))
        return false;
    if (sourceFlip.y > 0.5)
        gameMv.y = -gameMv.y;
    // The temporal shader gathers source = target + MV. Its forward mapping is
    // therefore target = source - MV.
    targetUV -= gameMv * mvScale;
    color = sameEyeSourceColor[sourcePixel];
    return !any(targetUV < 0.0) && !any(targetUV >= 1.0);
}

[numthreads(8, 8, 1)]
void CSBodyDepth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    float4 color;
    if (!GetBodyForwardSample(tid.xy, targetUV, targetDepth, color))
        return;
    int2 pixel = int2(floor(targetUV * resolution));
    if (all(pixel >= 0) && pixel.x < (int)resolution.x
        && pixel.y < (int)resolution.y)
        InterlockedMin(atomicDepth[pixel], asuint(max(targetDepth, 0.001)));
}

[numthreads(8, 8, 1)]
void CSBodyColor(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    float4 color;
    if (!GetBodyForwardSample(tid.xy, targetUV, targetDepth, color))
        return;
    int2 pixel = int2(floor(targetUV * resolution));
    uint packedDepth = asuint(max(targetDepth, 0.001));
    if (all(pixel >= 0) && pixel.x < (int)resolution.x
        && pixel.y < (int)resolution.y && atomicDepth[pixel] == packedDepth)
        output[pixel] = color;
}

 )";

static const char* kForwardScatterTailHLSL = R"(
bool GetCurrentBodyForwardSample(uint2 sourcePixel, out float2 targetUV,
    out float targetDepth, out float4 color) {
    float rawDepth = GetSourceRawDepth(sourcePixel);
    float maxResidual = 0.0;
    int2 sourceLimit = int2((int)resolution.x - 1,
        (int)resolution.y - 1);
    [unroll] for (int oy = -2; oy <= 2; ++oy) {
        [unroll] for (int ox = -2; ox <= 2; ++ox) {
            int2 samplePixel = clamp(int2(sourcePixel) + int2(ox, oy),
                int2(0, 0), sourceLimit);
            maxResidual = max(maxResidual, length(
                motionVectors[samplePixel] - currentOtherCameraMv[samplePixel]));
        }
    }
    if (rawDepth >= 0.95 || maxResidual <= 0.005)
        return false;

    float2 textureUV = ((float2)sourcePixel + 0.5) / resolution;
    float2 sourceUV = lerp(textureUV, 1.0 - textureUV, sourceFlip);
    if (!ProjectSourceToTarget(sourceUV, LinearizeDepth(rawDepth),
            targetUV, targetDepth))
        return false;
    color = prevColor[sourcePixel];
    return !any(targetUV < 0.0) && !any(targetUV >= 1.0);
}

[numthreads(8, 8, 1)]
void CSCurrentBodyDepth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    float4 color;
    if (!GetCurrentBodyForwardSample(tid.xy, targetUV, targetDepth, color))
        return;
    int2 center = int2(floor(targetUV * resolution));
    uint packedDepth = asuint(max(targetDepth, 0.001));
    if (all(center >= 0) && center.x < (int)resolution.x
        && center.y < (int)resolution.y)
        InterlockedMin(atomicDepth[center], packedDepth);

    const uint2 neighbours[2] = { uint2(1, 0), uint2(0, 1) };
    [unroll] for (int neighbourIndex = 0; neighbourIndex < 2;
            ++neighbourIndex) {
        uint2 neighbourPixel = tid.xy + neighbours[neighbourIndex];
        if (neighbourPixel.x >= (uint)resolution.x
            || neighbourPixel.y >= (uint)resolution.y)
            continue;
        float2 neighbourUV;
        float neighbourDepth;
        float4 neighbourColor;
        if (!GetCurrentBodyForwardSample(neighbourPixel, neighbourUV,
                neighbourDepth, neighbourColor))
            continue;
        int2 neighbourCenter = int2(floor(neighbourUV * resolution));
        int2 delta = neighbourCenter - center;
        int steps = max(abs(delta.x), abs(delta.y));
        float ratio = max(targetDepth, neighbourDepth)
            / max(min(targetDepth, neighbourDepth), 0.001);
        if (steps <= 1 || steps > 24 || ratio >= 1.10)
            continue;
        [loop] for (int step = 1; step < steps; ++step) {
            float t = (float)step / (float)steps;
            int2 pixel = int2(round(lerp((float2)center,
                (float2)neighbourCenter, t)));
            if (all(pixel >= 0) && pixel.x < (int)resolution.x
                && pixel.y < (int)resolution.y) {
                uint lineDepth = asuint(max(lerp(targetDepth,
                    neighbourDepth, t), 0.001));
                InterlockedMin(atomicDepth[pixel], lineDepth);
            }
        }
    }
}

[numthreads(8, 8, 1)]
void CSCurrentBodyColor(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    float4 color;
    if (!GetCurrentBodyForwardSample(tid.xy, targetUV, targetDepth, color))
        return;
    int2 center = int2(floor(targetUV * resolution));
    uint packedDepth = asuint(max(targetDepth, 0.001));
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            int2 pixel = center + int2(x, y);
            if (all(pixel >= 0) && pixel.x < (int)resolution.x
                && pixel.y < (int)resolution.y
                && atomicDepth[pixel] == packedDepth)
                output[pixel] = color;
        }
    }
}

// Once current-eye body depth has been rasterized into target space, gather
// color backward from that same current frame. This avoids the stripes that a
// point-color scatter creates when close geometry expands between the eyes.
[numthreads(8, 8, 1)]
void CSCurrentBodyResolve(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    uint packedDepth = atomicDepth[tid.xy];
    if (packedDepth == 0xffffffffu)
        return;

    // The temporal same-eye body is both temporally newer than the previous
    // source and already in the correct target-eye location. Only use the
    // projected current other eye to extend that silhouette where the old
    // body mask has no authoritative pixel.
    float targetDepth = asfloat(packedDepth);
    float2 targetTextureUV = ((float2)tid.xy + 0.5) / resolution;
    float2 targetUV = lerp(targetTextureUV, 1.0 - targetTextureUV,
        targetFlip);
    float targetTanX = lerp(targetFovTanLeft, targetFovTanRight, targetUV.x);
    float targetTanY = lerp(targetFovTanUp, targetFovTanDown, targetUV.y);
    float3 sourcePosition = mul(poseDeltaMatrix, float4(
        targetTanX * targetDepth, targetTanY * targetDepth, -targetDepth,
        1.0)).xyz;
    float sourceDepth = -sourcePosition.z;
    if (sourceDepth <= 0.001)
        return;
    float2 sourceUV = float2(
        (sourcePosition.x / sourceDepth - sourceFovTanLeft)
            / (sourceFovTanRight - sourceFovTanLeft),
        (sourcePosition.y / sourceDepth - sourceFovTanUp)
            / (sourceFovTanDown - sourceFovTanUp));
    if (any(sourceUV < 0.0) || any(sourceUV >= 1.0))
        return;
    float2 sourceTextureUV = lerp(sourceUV, 1.0 - sourceUV, sourceFlip);
    output[tid.xy] = prevColor.SampleLevel(linearClamp, sourceTextureUV, 0);
}

 )";

static const char* kForwardScatterBodyTailHLSL = R"(
bool IsOldBodyPixel(int2 pixel) {
    float rawDepth = sameEyeSourceDepth[pixel];
    float residual = length(sameEyeGameMv[pixel]
        - sameEyeCameraMv[pixel]);
    return rawDepth < 0.95 && residual > 0.01;
}

// Pixels vacated by a moving first-person hand are absent from both temporal
// backward gathering and the previous same-eye color. Estimate their world
// depth from the nearest non-body neighbour, then sample the current rendered
// eye at the vacated target ray. The following current-body resolve covers the
// new silhouette, so this pass only repairs the exposed background.
[numthreads(8, 8, 1)]
void CSOldBodyDisocclusion(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y
        || atomicDepth[tid.xy] == 0xffffffffu)
        return;
    int2 targetPixel = int2(tid.xy);

    int2 limit = int2((int)resolution.x - 1,
        (int)resolution.y - 1);
    const int2 directions[8] = {
        int2(-1,0), int2(1,0), int2(0,-1), int2(0,1),
        int2(-1,-1), int2(1,-1), int2(-1,1), int2(1,1)
    };
    int2 backgroundPixel = targetPixel;
    bool foundBackground = false;
    [loop] for (int radius = 2; radius <= 64 && !foundBackground;
            radius += 2) {
        [unroll] for (int direction = 0; direction < 8; ++direction) {
            int2 candidate = clamp(targetPixel
                + directions[direction] * radius, int2(0, 0), limit);
            float candidateRawDepth = targetDepthTex[candidate];
            if (candidateRawDepth >= 0.87
                && atomicDepth[candidate] == 0xffffffffu) {
                backgroundPixel = candidate;
                foundBackground = true;
                break;
            }
        }
    }
    if (!foundBackground)
        return;

    float rawBackgroundDepth = targetDepthTex[backgroundPixel];
    float backgroundDepth = max(LinearizeDepth(rawBackgroundDepth)
        * depthScale, 0.001);
    // Sample the visible background neighbour itself. Reconstructing the old
    // body pixel's ray can still hit that body in the current rendered eye.
    float2 targetTextureUV = ((float2)backgroundPixel + 0.5) / resolution;
    float2 targetUV = lerp(targetTextureUV, 1.0 - targetTextureUV,
        targetFlip);
    float targetTanX = lerp(targetFovTanLeft, targetFovTanRight, targetUV.x);
    float targetTanY = lerp(targetFovTanUp, targetFovTanDown, targetUV.y);
    float3 sourcePosition = mul(poseDeltaMatrix, float4(
        targetTanX * backgroundDepth, targetTanY * backgroundDepth,
        -backgroundDepth, 1.0)).xyz;
    float sourceDepth = -sourcePosition.z;
    if (sourceDepth <= 0.001)
        return;
    float2 sourceUV = float2(
        (sourcePosition.x / sourceDepth - sourceFovTanLeft)
            / (sourceFovTanRight - sourceFovTanLeft),
        (sourcePosition.y / sourceDepth - sourceFovTanUp)
            / (sourceFovTanDown - sourceFovTanUp));
    if (any(sourceUV < 0.0) || any(sourceUV >= 1.0))
        return;
    float2 sourceTextureUV = lerp(sourceUV, 1.0 - sourceUV, sourceFlip);
    output[targetPixel] = prevColor.SampleLevel(linearClamp,
        sourceTextureUV, 0);
}

[numthreads(8, 8, 1)]
void CSClearDepth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x < (uint)resolution.x && tid.y < (uint)resolution.y)
        atomicDepth[tid.xy] = 0xffffffffu;
}

[numthreads(8, 8, 1)]
void CSForwardDepth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    float4 color;
    if (!GetForwardSample(tid.xy, targetUV, targetDepth, color))
        return;
    uint packedDepth = asuint(max(targetDepth, 0.001));
    int2 center = int2(floor(targetUV * resolution));
    // Current-other body pixels are rejected in GetForwardSample.  Let its
    // world/background samples replace the previous same-eye body silhouette;
    // the current-body pass below will subsequently draw the new silhouette.
    // Protecting the old silhouette here retained the stale hand position.
    const int radius = __SPLAT_RADIUS__;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            int2 pixel = center + int2(x, y);
            if (all(pixel >= 0) && pixel.x < (int)resolution.x && pixel.y < (int)resolution.y)
                InterlockedMin(atomicDepth[pixel], packedDepth);
        }
    }

    // Forward point splats leave one-pixel vertical cracks where stereo
    // projection expands a nearby surface horizontally. Join adjacent source
    // samples only when they are demonstrably on the same continuous surface;
    // unlike a square radius splat, this cannot grow a silhouette past the
    // projected neighbour centers.
    if (tid.x + 1 < (uint)resolution.x) {
        float2 neighbourUV;
        float neighbourDepth;
        float4 neighbourColor;
        if (GetForwardSample(tid.xy + uint2(1, 0), neighbourUV,
                neighbourDepth, neighbourColor)) {
            int2 neighbourCenter = int2(floor(neighbourUV * resolution));
            int deltaX = neighbourCenter.x - center.x;
            int deltaY = neighbourCenter.y - center.y;
            float ratio = max(targetDepth, neighbourDepth)
                / max(min(targetDepth, neighbourDepth), 0.001);
            int steps = abs(deltaX);
            if (steps > 1 && steps <= 4 && abs(deltaY) <= 2
                && ratio < 1.05) {
                int direction = deltaX > 0 ? 1 : -1;
                [loop] for (int step = 1; step < steps; ++step) {
                    float t = (float)step / (float)steps;
                    int2 pixel = int2(center.x + direction * step,
                        (int)round(lerp((float)center.y,
                            (float)neighbourCenter.y, t)));
                    if (all(pixel >= 0) && pixel.x < (int)resolution.x
                        && pixel.y < (int)resolution.y) {
                        uint spanDepth = asuint(max(lerp(targetDepth,
                            neighbourDepth, t), 0.001));
                        InterlockedMin(atomicDepth[pixel], spanDepth);
                    }
                }
            }
        }
    }
}

[numthreads(8, 8, 1)]
void CSForwardColor(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    float4 color;
    if (!GetForwardSample(tid.xy, targetUV, targetDepth, color))
        return;
    uint packedDepth = asuint(max(targetDepth, 0.001));
    int2 center = int2(floor(targetUV * resolution));
    const int radius = __SPLAT_RADIUS__;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            int2 pixel = center + int2(x, y);
            if (all(pixel >= 0) && pixel.x < (int)resolution.x && pixel.y < (int)resolution.y
                && atomicDepth[pixel] == packedDepth)
                output[pixel] = color;
        }
    }

    if (tid.x + 1 < (uint)resolution.x) {
        float2 neighbourUV;
        float neighbourDepth;
        float4 neighbourColor;
        if (GetForwardSample(tid.xy + uint2(1, 0), neighbourUV,
                neighbourDepth, neighbourColor)) {
            int2 neighbourCenter = int2(floor(neighbourUV * resolution));
            int deltaX = neighbourCenter.x - center.x;
            int deltaY = neighbourCenter.y - center.y;
            float ratio = max(targetDepth, neighbourDepth)
                / max(min(targetDepth, neighbourDepth), 0.001);
            int steps = abs(deltaX);
            if (steps > 1 && steps <= 4 && abs(deltaY) <= 2
                && ratio < 1.05) {
                int direction = deltaX > 0 ? 1 : -1;
                [loop] for (int step = 1; step < steps; ++step) {
                    float t = (float)step / (float)steps;
                    int2 pixel = int2(center.x + direction * step,
                        (int)round(lerp((float)center.y,
                            (float)neighbourCenter.y, t)));
                    uint spanDepth = asuint(max(lerp(targetDepth,
                        neighbourDepth, t), 0.001));
                    if (all(pixel >= 0) && pixel.x < (int)resolution.x
                        && pixel.y < (int)resolution.y
                        && atomicDepth[pixel] == spanDepth)
                        output[pixel] = lerp(color, neighbourColor, t);
                }
            }
        }
    }
}

[numthreads(8, 8, 1)]
void CSForwardCrackFill(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y
        || atomicDepth[tid.xy] != 0xffffffffu)
        return;
    int2 pixel = int2(tid.xy);
    int2 limit = int2((int)resolution.x - 1, (int)resolution.y - 1);
    int2 left = max(pixel - int2(1,0), int2(0,0));
    int2 right = min(pixel + int2(1,0), limit);
    int2 up = max(pixel - int2(0,1), int2(0,0));
    int2 down = min(pixel + int2(0,1), limit);
    uint leftDepth = atomicDepth[left], rightDepth = atomicDepth[right];
    uint upDepth = atomicDepth[up], downDepth = atomicDepth[down];
    bool horizontalCrack = leftDepth != 0xffffffffu
        && rightDepth != 0xffffffffu;
    bool verticalCrack = upDepth != 0xffffffffu
        && downDepth != 0xffffffffu;
    float horizontalRatio = horizontalCrack
        ? max(asfloat(leftDepth), asfloat(rightDepth))
            / max(min(asfloat(leftDepth), asfloat(rightDepth)), 0.001)
        : 1e6;
    float verticalRatio = verticalCrack
        ? max(asfloat(upDepth), asfloat(downDepth))
            / max(min(asfloat(upDepth), asfloat(downDepth)), 0.001)
        : 1e6;
    // Seal subpixel raster cracks on a continuous surface, but preserve real
    // foreground/background holes for the temporal result underneath.
    if (horizontalRatio < 1.10) {
        output[pixel] = 0.5 * (output[left] + output[right]);
    } else if (verticalRatio < 1.10) {
        output[pixel] = 0.5 * (output[up] + output[down]);
    }
}
)";

template <typename T>
void Release(T*& object)
{
    if (object) {
        object->Release();
        object = nullptr;
    }
}

bool ReadBinary(const fs::path& path, std::vector<uint8_t>& bytes)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        return false;
    const std::streamsize size = file.tellg();
    if (size < 0)
        return false;
    bytes.resize(static_cast<size_t>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), size);
    return file.good();
}

bool ReadManifestFloat4(const fs::path& path, const char* key, float values[4])
{
    std::vector<uint8_t> bytes;
    if (!ReadBinary(path, bytes))
        return false;
    const std::string json(bytes.begin(), bytes.end());
    const std::string needle = std::string("\"") + key + "\"";
    size_t position = json.find(needle);
    if (position == std::string::npos)
        return false;
    position = json.find('[', position + needle.size());
    if (position == std::string::npos)
        return false;
    const char* cursor = json.c_str() + position + 1;
    for (int i = 0; i < 4; ++i) {
        char* end = nullptr;
        values[i] = std::strtof(cursor, &end);
        if (end == cursor)
            return false;
        cursor = end;
        if (i < 3) {
            while (*cursor && *cursor != ',')
                ++cursor;
            if (*cursor != ',')
                return false;
            ++cursor;
        }
    }
    return true;
}

bool ParseJsonFloatArray(const std::string& json, size_t start,
    float* values, int count, size_t* endPosition = nullptr)
{
    size_t position = json.find('[', start);
    if (position == std::string::npos)
        return false;
    const char* cursor = json.c_str() + position + 1;
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        values[i] = std::strtof(cursor, &end);
        if (end == cursor)
            return false;
        cursor = end;
        if (i < count - 1) {
            while (*cursor && *cursor != ',')
                ++cursor;
            if (*cursor != ',')
                return false;
            ++cursor;
        }
    }
    if (endPosition)
        *endPosition = static_cast<size_t>(cursor - json.c_str());
    return true;
}

bool ReadManifestPose(const fs::path& path, const char* key, float pose[7])
{
    std::vector<uint8_t> bytes;
    if (!ReadBinary(path, bytes))
        return false;
    const std::string json(bytes.begin(), bytes.end());
    size_t position = json.find(std::string("\"") + key + "\"");
    if (position == std::string::npos)
        return false;
    position = json.find("\"orientation\"", position);
    size_t afterOrientation = 0;
    if (position == std::string::npos
        || !ParseJsonFloatArray(json, position, pose, 4, &afterOrientation))
        return false;
    position = json.find("\"position\"", afterOrientation);
    return position != std::string::npos
        && ParseJsonFloatArray(json, position, pose + 4, 3);
}

void BuildPoseDeltaMatrix(const float oldPose[7], const float newPose[7],
    float translationScale, float matrix[16])
{
    const float inverseNew[4] = {
        -newPose[0], -newPose[1], -newPose[2], newPose[3]
    };
    auto multiplyQuaternion = [](const float a[4], const float b[4], float out[4]) {
        out[3] = a[3] * b[3] - a[0] * b[0]
            - a[1] * b[1] - a[2] * b[2];
        out[0] = a[3] * b[0] + a[0] * b[3]
            + a[1] * b[2] - a[2] * b[1];
        out[1] = a[3] * b[1] - a[0] * b[2]
            + a[1] * b[3] + a[2] * b[0];
        out[2] = a[3] * b[2] + a[0] * b[1]
            - a[1] * b[0] + a[2] * b[3];
    };
    float rotation[4];
    multiplyQuaternion(inverseNew, oldPose, rotation);

    const float difference[3] = {
        oldPose[4] - newPose[4],
        oldPose[5] - newPose[5],
        oldPose[6] - newPose[6]
    };
    const float qx = inverseNew[0], qy = inverseNew[1];
    const float qz = inverseNew[2], qw = inverseNew[3];
    const float cx = qy * difference[2] - qz * difference[1] + qw * difference[0];
    const float cy = qz * difference[0] - qx * difference[2] + qw * difference[1];
    const float cz = qx * difference[1] - qy * difference[0] + qw * difference[2];
    const float translation[3] = {
        difference[0] + 2.0f * (qy * cz - qz * cy),
        difference[1] + 2.0f * (qz * cx - qx * cz),
        difference[2] + 2.0f * (qx * cy - qy * cx)
    };

    const float rx = rotation[0], ry = rotation[1];
    const float rz = rotation[2], rw = rotation[3];
    matrix[0] = 1 - 2 * (ry * ry + rz * rz);
    matrix[1] = 2 * (rx * ry - rw * rz);
    matrix[2] = 2 * (rx * rz + rw * ry);
    matrix[3] = translation[0] * translationScale;
    matrix[4] = 2 * (rx * ry + rw * rz);
    matrix[5] = 1 - 2 * (rx * rx + rz * rz);
    matrix[6] = 2 * (ry * rz - rw * rx);
    matrix[7] = translation[1] * translationScale;
    matrix[8] = 2 * (rx * rz - rw * ry);
    matrix[9] = 2 * (ry * rz + rw * rx);
    matrix[10] = 1 - 2 * (rx * rx + ry * ry);
    matrix[11] = translation[2] * translationScale;
    matrix[12] = matrix[13] = matrix[14] = 0.0f;
    matrix[15] = 1.0f;
}

void RotateVector(const float quaternion[4], const float input[3], float output[3])
{
    const float qx = quaternion[0], qy = quaternion[1];
    const float qz = quaternion[2], qw = quaternion[3];
    const float cx = qy * input[2] - qz * input[1] + qw * input[0];
    const float cy = qz * input[0] - qx * input[2] + qw * input[1];
    const float cz = qx * input[1] - qy * input[0] + qw * input[2];
    output[0] = input[0] + 2.0f * (qy * cz - qz * cy);
    output[1] = input[1] + 2.0f * (qz * cx - qx * cz);
    output[2] = input[2] + 2.0f * (qx * cy - qy * cx);
}

bool LoadTexture(const fs::path& path, TextureDump& texture)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "ERROR: cannot open %s\n", path.string().c_str());
        return false;
    }
    file.read(reinterpret_cast<char*>(&texture.header), sizeof(texture.header));
    if (!file || std::memcmp(texture.header.magic, "AFWTEX1", 7) != 0
        || texture.header.version != 1
        || texture.header.headerBytes < sizeof(TextureHeader)
        || texture.header.packedRowBytes
            != texture.header.width * texture.header.bytesPerPixel) {
        std::fprintf(stderr, "ERROR: invalid AFWTEX1 header in %s\n", path.string().c_str());
        return false;
    }
    file.seekg(texture.header.headerBytes);
    const size_t size = static_cast<size_t>(texture.header.packedRowBytes)
        * texture.header.height;
    texture.pixels.resize(size);
    file.read(reinterpret_cast<char*>(texture.pixels.data()),
        static_cast<std::streamsize>(size));
    if (!file) {
        std::fprintf(stderr, "ERROR: truncated texture %s\n", path.string().c_str());
        return false;
    }
    return true;
}

bool WriteBitmap(const fs::path& path, const uint8_t* rgba, uint32_t width,
    uint32_t height, uint32_t stride)
{
    const uint32_t rowBytes = width * 3;
    const uint32_t paddedRowBytes = (rowBytes + 3) & ~3u;
    const uint32_t imageBytes = paddedRowBytes * height;
    uint8_t header[54] = {};
    header[0] = 'B';
    header[1] = 'M';
    const uint32_t fileBytes = sizeof(header) + imageBytes;
    const uint32_t pixelOffset = sizeof(header);
    const uint32_t dibBytes = 40;
    const int32_t signedWidth = static_cast<int32_t>(width);
    const int32_t signedHeight = -static_cast<int32_t>(height);
    const uint16_t planes = 1;
    const uint16_t bits = 24;
    std::memcpy(header + 2, &fileBytes, 4);
    std::memcpy(header + 10, &pixelOffset, 4);
    std::memcpy(header + 14, &dibBytes, 4);
    std::memcpy(header + 18, &signedWidth, 4);
    std::memcpy(header + 22, &signedHeight, 4);
    std::memcpy(header + 26, &planes, 2);
    std::memcpy(header + 28, &bits, 2);
    std::memcpy(header + 34, &imageBytes, 4);

    std::ofstream file(path, std::ios::binary);
    if (!file)
        return false;
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    std::vector<uint8_t> row(paddedRowBytes, 0);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* source = rgba + static_cast<size_t>(y) * stride;
        for (uint32_t x = 0; x < width; ++x) {
            row[x * 3 + 0] = source[x * 4 + 2];
            row[x * 3 + 1] = source[x * 4 + 1];
            row[x * 3 + 2] = source[x * 4 + 0];
        }
        file.write(reinterpret_cast<const char*>(row.data()), paddedRowBytes);
    }
    return file.good();
}

bool CreateTextureAndSRV(ID3D11Device* device, const TextureDump& dump,
    ID3D11Texture2D** texture, ID3D11ShaderResourceView** view)
{
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = dump.header.width;
    desc.Height = dump.header.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = static_cast<DXGI_FORMAT>(dump.header.dxgiFormat);
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = dump.pixels.data();
    data.SysMemPitch = dump.header.packedRowBytes;
    HRESULT hr = device->CreateTexture2D(&desc, &data, texture);
    if (FAILED(hr))
        return false;
    hr = device->CreateShaderResourceView(*texture, nullptr, view);
    return SUCCEEDED(hr);
}

void PrintComparison(const char* label, const std::vector<uint8_t>& actual,
    const std::vector<uint8_t>& reference)
{
    if (actual.size() != reference.size()) {
        std::printf("%s: size mismatch\n", label);
        return;
    }
    double absoluteSum = 0.0;
    double squaredSum = 0.0;
    uint64_t differing = 0;
    for (size_t i = 0; i < actual.size(); ++i) {
        const int difference = static_cast<int>(actual[i]) - reference[i];
        absoluteSum += std::abs(difference);
        squaredSum += static_cast<double>(difference) * difference;
        differing += difference != 0;
    }
    const double mae = absoluteSum / actual.size();
    const double mse = squaredSum / actual.size();
    const double psnr = mse > 0.0
        ? 10.0 * std::log10((255.0 * 255.0) / mse)
        : std::numeric_limits<double>::infinity();
    std::printf("%s: MAE=%.6f bytes, PSNR=%.3f dB, differing=%llu/%zu\n",
        label, mae, psnr, static_cast<unsigned long long>(differing), actual.size());
}

void PrintRGBDepthMaskedComparison(const char* label,
    const std::vector<uint8_t>& actual, const std::vector<uint8_t>& reference,
    const TextureDump& depth, uint32_t width, uint32_t height,
    int x0, int y0, int x1, int y1, float rawDepthLimit)
{
    if (actual.size() != reference.size() || depth.header.bytesPerPixel != 4
        || depth.header.width != width || depth.header.height != height)
        return;
    x0 = std::max(0, std::min(x0, static_cast<int>(width)));
    x1 = std::max(x0, std::min(x1, static_cast<int>(width)));
    y0 = std::max(0, std::min(y0, static_cast<int>(height)));
    y1 = std::max(y0, std::min(y1, static_cast<int>(height)));
    double absoluteError = 0.0;
    double squaredError = 0.0;
    uint64_t samples = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const size_t pixel = static_cast<size_t>(y) * width + x;
            float rawDepth = 1.0f;
            std::memcpy(&rawDepth, depth.pixels.data() + pixel * 4, 4);
            if (rawDepth >= rawDepthLimit)
                continue;
            for (size_t channel = 0; channel < 3; ++channel) {
                const int delta = static_cast<int>(actual[pixel * 4 + channel])
                    - static_cast<int>(reference[pixel * 4 + channel]);
                absoluteError += std::abs(delta);
                squaredError += static_cast<double>(delta) * delta;
                ++samples;
            }
        }
    }
    if (!samples)
        return;
    const double mae = absoluteError / samples;
    const double mse = squaredError / samples;
    const double psnr = mse == 0.0 ? std::numeric_limits<double>::infinity()
        : 10.0 * std::log10(255.0 * 255.0 / mse);
    std::printf("%s depth<%.3f: MAE=%.6f bytes, PSNR=%.3f dB, samples=%llu\n",
        label, rawDepthLimit, mae, psnr,
        static_cast<unsigned long long>(samples / 3));
}

void PrintRGBRegionComparison(const char* label,
    const std::vector<uint8_t>& actual, const std::vector<uint8_t>& expected,
    uint32_t width, uint32_t height, int x0, int y0, int x1, int y1)
{
    if (actual.size() != expected.size() || actual.size() < size_t(width) * height * 4)
        return;
    x0 = std::clamp(x0, 0, static_cast<int>(width));
    x1 = std::clamp(x1, 0, static_cast<int>(width));
    y0 = std::clamp(y0, 0, static_cast<int>(height));
    y1 = std::clamp(y1, 0, static_cast<int>(height));
    if (x1 <= x0 || y1 <= y0)
        return;
    double absoluteSum = 0.0;
    double squaredSum = 0.0;
    uint64_t samples = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const size_t offset = (size_t(y) * width + x) * 4;
            for (int channel = 0; channel < 3; ++channel) {
                const double delta = double(actual[offset + channel])
                    - double(expected[offset + channel]);
                absoluteSum += std::abs(delta);
                squaredSum += delta * delta;
                ++samples;
            }
        }
    }
    const double mae = absoluteSum / samples;
    const double mse = squaredSum / samples;
    const double psnr = mse > 0.0
        ? 10.0 * std::log10((255.0 * 255.0) / mse)
        : std::numeric_limits<double>::infinity();
    std::printf("%s RGB [%d,%d)-[%d,%d): MAE=%.6f bytes, PSNR=%.3f dB\n",
        label, x0, y0, x1, y1, mae, psnr);
}

bool ParseOptions(int argc, char** argv, ReplayOptions& options)
{
    if (argc < 2)
        return false;
    options.captureFolder = argv[1];
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&](float& output) {
            if (++i >= argc)
                return false;
            output = std::strtof(argv[i], nullptr);
            return true;
        };
        if (arg == "--mv-scale") {
            if (!value(options.mvScale)) return false;
            options.overrideMvScale = true;
        } else if (arg == "--mv-scale-x") {
            if (!value(options.mvScaleX)) return false;
            options.overrideMvScaleX = true;
        } else if (arg == "--mv-scale-y") {
            if (!value(options.mvScaleY)) return false;
            options.overrideMvScaleY = true;
        } else if (arg == "--rotation-scale") {
            if (!value(options.rotationScale)) return false;
        } else if (arg == "--pose-yaw-radians") {
            if (!value(options.poseYawRadians)) return false;
            options.overridePoseYaw = true;
        } else if (arg == "--translation-scale") {
            if (!value(options.translationScale)) return false;
        } else if (arg == "--transpose-matrix") {
            options.transposeMatrix = true;
        } else if (arg == "--invert-matrix") {
            options.invertMatrix = true;
        } else if (arg == "--z-conjugate") {
            options.zConjugate = true;
        } else if (arg == "--no-confidence-blend") {
            options.noConfidenceBlend = true;
        } else if (arg == "--forward-splat") {
            options.forwardSplat = true;
        } else if (arg == "--forward-splat-other-eye") {
            options.forwardSplat = true;
            options.forwardSplatOtherEye = true;
        } else if (arg == "--splat-radius") {
            if (++i >= argc) return false;
            options.splatRadius = std::atoi(argv[i]);
            if (options.splatRadius < 0 || options.splatRadius > 1)
                return false;
        } else if (arg == "--splat-crack-fill") {
            options.splatCrackFill = true;
        } else if (arg == "--splat-near") {
            if (!value(options.splatNear)) return false;
        } else if (arg == "--target-motion-vectors") {
            options.targetMotionVectors = true;
        } else if (arg == "--source-motion-vectors") {
            options.sourceMotionVectors = true;
        } else if (arg == "--other-eye-motion-vectors") {
            options.otherEyeMotionVectors = true;
        } else if (arg == "--other-eye-fov-remap") {
            options.otherEyeFovRemap = true;
        } else if (arg == "--other-eye-depth-remap") {
            options.otherEyeDepthRemap = true;
            options.otherEyeFovRemap = true;
        } else if (arg == "--other-eye-vector-transform") {
            options.otherEyeVectorTransform = true;
            options.otherEyeFovRemap = true;
        } else if (arg == "--other-eye-translation-scale") {
            if (!value(options.otherEyeTranslationScale)) return false;
            options.overrideOtherEyeTranslationScale = true;
        } else if (arg == "--body-translation-scale") {
            if (!value(options.bodyTranslationScale)) return false;
            options.overrideBodyTranslationScale = true;
        } else if (arg == "--history-mv-weight") {
            if (!value(options.historyMvWeight)) return false;
        } else if (arg == "--history-mv-reject") {
            if (!value(options.historyMvReject)) return false;
        } else if (arg == "--guide-reject") {
            if (!value(options.guideReject)) return false;
            options.overrideGuideReject = true;
        } else if (arg == "--camera-residual-threshold") {
            if (!value(options.cameraResidualThreshold)) return false;
            options.overrideCameraResidualThreshold = true;
        } else if (arg == "--camera-residual-scale") {
            if (!value(options.cameraResidualScale)) return false;
            options.overrideCameraResidualScale = true;
        } else if (arg == "--stereo-fill-threshold") {
            if (!value(options.stereoFillThreshold)) return false;
            options.stereoFill = true;
        } else if (arg == "--stereo-fill-all") {
            options.stereoFill = true;
            options.stereoFillAll = true;
        } else if (arg == "--stereo-search-radius") {
            if (++i >= argc) return false;
            options.stereoSearchRadius = std::atoi(argv[i]);
            if (options.stereoSearchRadius < 0 || options.stereoSearchRadius > 16)
                return false;
            options.stereoFill = true;
        } else if (arg == "--runtime-stereo-mode") {
            if (!value(options.runtimeStereoMode)) return false;
            options.overrideRuntimeStereoMode = true;
        } else if (arg == "--runtime-stereo-scale") {
            if (!value(options.otherEyeTranslationScale)) return false;
            options.overrideOtherEyeTranslationScale = true;
        } else if (arg == "--runtime-stereo-confidence") {
            if (!value(options.runtimeStereoConfidence)) return false;
            options.overrideRuntimeStereoConfidence = true;
        } else if (arg == "--runtime-stereo-radius") {
            if (++i >= argc) return false;
            options.runtimeStereoRadius = std::atoi(argv[i]);
            if (options.runtimeStereoRadius < 0 || options.runtimeStereoRadius > 32)
                return false;
            options.overrideRuntimeStereoRadius = true;
        } else if (arg == "--runtime-stereo-vertical-radius") {
            if (++i >= argc) return false;
            options.runtimeStereoVerticalRadius = std::atoi(argv[i]);
            if (options.runtimeStereoVerticalRadius < 0
                || options.runtimeStereoVerticalRadius > 4)
                return false;
            options.overrideRuntimeStereoVerticalRadius = true;
        } else if (arg == "--runtime-stereo-near") {
            if (!value(options.runtimeStereoNear)) return false;
            options.overrideRuntimeStereoNear = true;
        } else if (arg == "--runtime-stereo-depth-ratio") {
            if (!value(options.runtimeStereoDepthRatio)) return false;
            options.overrideRuntimeStereoDepthRatio = true;
        } else if (arg == "--runtime-stereo-disparity") {
            if (!value(options.runtimeStereoDisparity)) return false;
            options.overrideRuntimeStereoDisparity = true;
        } else if (arg == "--runtime-stereo-mv-disagreement") {
            if (!value(options.runtimeStereoMvDisagreement)) return false;
            options.overrideRuntimeStereoMvDisagreement = true;
        } else if (arg == "--runtime-stereo-backward") {
            options.runtimeStereoBackward = true;
        } else if (arg == "--roi") {
            if (i + 4 >= argc) return false;
            for (int coordinate = 0; coordinate < 4; ++coordinate)
                options.roi[coordinate] = std::atoi(argv[++i]);
            options.roiEnabled = true;
        } else if (arg == "--point-sampling") {
            options.pointSampling = true;
        } else if (arg == "--mv-iterations") {
            if (++i >= argc) return false;
            options.mvIterations = std::atoi(argv[i]);
            if (options.mvIterations < 1 || options.mvIterations > 4)
                return false;
        } else if (arg == "--mv-advection") {
            if (!value(options.mvAdvection)) return false;
        } else if (arg == "--capture-fit-mv") {
            options.captureFitMv = true;
        } else if (arg == "--tag") {
            if (++i >= argc) return false;
            options.tag = argv[i];
        } else {
            std::fprintf(stderr, "ERROR: unknown option %s\n", arg.c_str());
            return false;
        }
    }
    return true;
}

int main(int argc, char** argv)
{
    ReplayOptions options;
    if (!ParseOptions(argc, argv, options)) {
        std::fprintf(stderr,
            "Usage: gpu_afw_replay.exe <capture-folder> [--mv-scale n] "
            "[--mv-scale-x n] [--mv-scale-y n] [--rotation-scale n] "
            "[--pose-yaw-radians n] "
            "[--translation-scale n] [--transpose-matrix] [--invert-matrix] "
            "[--z-conjugate] [--no-confidence-blend] [--forward-splat] "
            "[--forward-splat-other-eye] "
            "[--splat-radius 0|1] [--splat-crack-fill] [--splat-near n] "
            "[--target-motion-vectors] [--source-motion-vectors] "
            "[--other-eye-motion-vectors] [--other-eye-fov-remap] "
            "[--other-eye-depth-remap] [--other-eye-vector-transform] "
            "[--other-eye-translation-scale n] "
            "[--body-translation-scale n] "
            "[--history-mv-weight n] [--history-mv-reject n] "
            "[--guide-reject n] [--camera-residual-threshold n] "
            "[--camera-residual-scale n] "
            "[--stereo-fill-threshold n] [--stereo-fill-all] "
            "[--stereo-search-radius 0..16] "
            "[--runtime-stereo-mode n] [--runtime-stereo-scale n] "
            "[--runtime-stereo-confidence n] [--runtime-stereo-radius 0..32] "
            "[--runtime-stereo-vertical-radius 0..4] [--runtime-stereo-near n] "
            "[--runtime-stereo-depth-ratio n] "
            "[--runtime-stereo-disparity n] "
            "[--runtime-stereo-mv-disagreement n] "
            "[--runtime-stereo-backward] [--roi x0 y0 x1 y1] "
            "[--point-sampling] "
            "[--mv-iterations 1..4] "
            "[--mv-advection n] [--capture-fit-mv] "
            "[--tag name]\n");
        return 2;
    }
    const bool useHistoryMvExperiment = std::abs(options.historyMvWeight) > 0.000001f
        || options.historyMvReject > 0.0f;
    std::error_code constantsSizeError;
    const uintmax_t capturedConstantsBytes = fs::file_size(
        options.captureFolder / "warp_constants.bin", constantsSizeError);
    const bool capturedGuideLayout = !constantsSizeError
        && (capturedConstantsBytes == 192 || capturedConstantsBytes == 208
            || capturedConstantsBytes == 336 || capturedConstantsBytes == 432
            || capturedConstantsBytes == 496);
    const bool capturedStereoLayout = !constantsSizeError
        && (capturedConstantsBytes == 432 || capturedConstantsBytes == 496);
    const bool replayCapturedGuide = capturedGuideLayout
        && !options.targetMotionVectors && !options.sourceMotionVectors
        && !options.otherEyeMotionVectors;
    const bool bindHistoryMv = useHistoryMvExperiment || replayCapturedGuide;

    TextureDump sourceColor, sourceDepth, sourceMv, historyMv, sourceCameraMv;
    TextureDump targetColor, targetDepthNative, capturedWarp;
    TextureDump forwardColor, forwardDepth, forwardTargetDepth,
        forwardCameraMv;
    TextureDump stereoColor, stereoDepth;
    if (!LoadTexture(options.captureFolder / "source_color.afwtex", sourceColor)
        || !LoadTexture(options.captureFolder / "source_depth.afwtex", sourceDepth)
        || !LoadTexture(options.captureFolder / "native_target_color.afwtex", targetColor)
        || !LoadTexture(options.captureFolder / "native_target_depth.afwtex",
            targetDepthNative)
        || !LoadTexture(options.captureFolder / "warped_output.afwtex", capturedWarp))
        return 1;
    if (options.forwardSplatOtherEye
        && (!LoadTexture(options.captureFolder / "current_other_eye_color.afwtex",
                forwardColor)
            || !LoadTexture(options.captureFolder / "current_other_eye_depth.afwtex",
                forwardDepth)
            || !LoadTexture(options.captureFolder / "warped_output_depth.afwtex",
                forwardTargetDepth)
            || !LoadTexture(options.captureFolder
                    / "current_other_eye_camera_motion_vectors.afwtex",
                forwardCameraMv)))
        return 1;
    const bool bindStereoInputs = options.stereoFill || capturedStereoLayout;
    if (bindStereoInputs
        && (!LoadTexture(options.captureFolder / "current_other_eye_color.afwtex",
                stereoColor)
            || !LoadTexture(options.captureFolder / "current_other_eye_depth.afwtex",
                stereoDepth)))
        return 1;

    const int selectedMvSources = (options.targetMotionVectors ? 1 : 0)
        + (options.sourceMotionVectors ? 1 : 0)
        + (options.otherEyeMotionVectors ? 1 : 0);
    if (selectedMvSources > 1) {
        std::fprintf(stderr,
            "ERROR: select only one alternate motion-vector source\n");
        return 1;
    }
    if (options.otherEyeFovRemap && !options.otherEyeMotionVectors) {
        std::fprintf(stderr,
            "ERROR: --other-eye-fov-remap requires --other-eye-motion-vectors\n");
        return 1;
    }
    if (useHistoryMvExperiment && !options.otherEyeMotionVectors) {
        std::fprintf(stderr,
            "ERROR: history MV options require --other-eye-motion-vectors\n");
        return 1;
    }
    const char* mvFilename = options.targetMotionVectors
        ? "native_target_motion_vectors.afwtex"
        : ((options.otherEyeMotionVectors || replayCapturedGuide)
            ? "current_other_eye_motion_vectors.afwtex"
            : "source_motion_vectors.afwtex");
    const fs::path mvPath = options.captureFolder / mvFilename;
    if (!LoadTexture(mvPath, sourceMv)) {
        sourceMv.header = sourceColor.header;
        sourceMv.header.dxgiFormat = DXGI_FORMAT_R16G16_FLOAT;
        sourceMv.header.bytesPerPixel = 4;
        sourceMv.header.packedRowBytes = sourceMv.header.width * 4;
        sourceMv.pixels.assign(static_cast<size_t>(sourceMv.header.packedRowBytes)
            * sourceMv.header.height, 0);
        std::printf("Motion-vector capture absent; replaying with a zero texture.\n");
    }
    if (bindHistoryMv
        && !LoadTexture(options.captureFolder / "source_motion_vectors.afwtex",
            historyMv))
        return 1;
    if (!LoadTexture(options.captureFolder / "source_camera_motion_vectors.afwtex",
            sourceCameraMv)) {
        sourceCameraMv.header = sourceMv.header;
        sourceCameraMv.pixels.assign(
            static_cast<size_t>(sourceCameraMv.header.packedRowBytes)
                * sourceCameraMv.header.height,
            0);
        std::printf("Camera-motion-vector capture absent; replaying with a zero texture.\n");
    }

    std::vector<uint8_t> constantsBytes;
    if (!ReadBinary(options.captureFolder / "warp_constants.bin", constantsBytes)
        || (constantsBytes.size() != 160 && constantsBytes.size() != 192
            && constantsBytes.size() != 208 && constantsBytes.size() != 336
            && constantsBytes.size() != 432 && constantsBytes.size() != 496)) {
        std::fprintf(stderr,
            "ERROR: unsupported warp_constants.bin layout (%zu bytes)\n",
            constantsBytes.size());
        return 1;
    }
    float* constants = reinterpret_cast<float*>(constantsBytes.data());
    if (capturedGuideLayout
        && (options.targetMotionVectors || options.sourceMotionVectors))
        constants[47] = 0.0f;
    if (capturedGuideLayout && options.overrideGuideReject)
        constants[46] = options.guideReject;
    if (options.overrideMvScale)
        constants[38] = options.mvScale;
    if (capturedStereoLayout && options.overrideRuntimeStereoMode)
        constants[122] = options.runtimeStereoMode;
    if (capturedStereoLayout && options.overrideRuntimeStereoNear)
        constants[123] = options.runtimeStereoNear;
    if (capturedStereoLayout && options.overrideOtherEyeTranslationScale) {
        float targetPose[7] = {};
        float otherPose[7] = {};
        if (!ReadManifestPose(options.captureFolder / "manifest.json",
                "warpTargetPose", targetPose)
            || !ReadManifestPose(options.captureFolder / "manifest.json",
                "currentOtherEyeRenderPose", otherPose)) {
            std::fprintf(stderr,
                "ERROR: current stereo poses missing for runtime stereo scale\n");
            return 1;
        }
        BuildPoseDeltaMatrix(targetPose, otherPose,
            options.otherEyeTranslationScale, constants + 84);
        BuildPoseDeltaMatrix(otherPose, targetPose,
            options.otherEyeTranslationScale, constants + 100);
    }
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const int index = row * 4 + column;
            const float identity = row == column ? 1.0f : 0.0f;
            constants[index] = identity
                + (constants[index] - identity) * options.rotationScale;
        }
    }
    if (options.overridePoseYaw) {
        const float c = std::cos(options.poseYawRadians);
        const float s = std::sin(options.poseYawRadians);
        for (int row = 0; row < 4; ++row)
            for (int column = 0; column < 4; ++column)
                constants[row * 4 + column] = row == column ? 1.0f : 0.0f;
        constants[0] = c;
        constants[2] = s;
        constants[8] = -s;
        constants[10] = c;
    }
    constants[3] *= options.translationScale;
    constants[7] *= options.translationScale;
    constants[11] *= options.translationScale;

    DirectX::XMFLOAT4X4 matrix;
    std::memcpy(&matrix, constants, sizeof(matrix));
    DirectX::XMMATRIX xm = DirectX::XMLoadFloat4x4(&matrix);
    if (options.transposeMatrix)
        xm = DirectX::XMMatrixTranspose(xm);
    if (options.invertMatrix)
        xm = DirectX::XMMatrixInverse(nullptr, xm);
    DirectX::XMStoreFloat4x4(&matrix, xm);
    std::memcpy(constants, &matrix, sizeof(matrix));
    if (options.zConjugate) {
        constants[2] = -constants[2];
        constants[6] = -constants[6];
        constants[8] = -constants[8];
        constants[9] = -constants[9];
        constants[11] = -constants[11];
    }

    std::vector<uint8_t> shaderBytes;
    if (!ReadBinary(options.captureFolder / "warp_shader.hlsl", shaderBytes)) {
        std::fprintf(stderr, "ERROR: cannot read warp_shader.hlsl\n");
        return 1;
    }
    std::string shaderSource(shaderBytes.begin(), shaderBytes.end());
    auto replaceShaderAll = [&](const std::string& original,
                                const std::string& replacement) {
        size_t position = 0;
        bool found = false;
        while ((position = shaderSource.find(original, position))
            != std::string::npos) {
            shaderSource.replace(position, original.size(), replacement);
            position += replacement.size();
            found = true;
        }
        return found;
    };
    // Skyrim's local first-person body does not follow the scene camera motion
    // during locomotion.  Keep it at the previous same-eye screen coordinate,
    // and reject the copy that the ordinary world warp would otherwise leave at
    // a displaced coordinate.  Depth alone is insufficient because the hands,
    // sleeves, and oblique ground overlap; the reliable signal in our captures
    // is disagreement between Skyrim's game MV and the reconstructed camera MV.
    {
        const std::string mainAnchor = R"(
[numthreads(8, 8, 1)]
void CSMain)";
        const std::string bodyHelpers = R"(
bool IsStableLocalBodyCore(float2 canonicalUV) {
    float2 textureUV = lerp(saturate(canonicalUV),
        1.0 - saturate(canonicalUV), sourceFlip);
    int2 pixel = clamp((int2)(textureUV * resolution), int2(0, 0),
        int2((int)resolution.x - 1, (int)resolution.y - 1));
    int2 bodyDepthPixel = clamp((int2)(textureUV * depthResolution),
        int2(0, 0), int2((int)depthResolution.x - 1,
            (int)depthResolution.y - 1));
    float2 historyMV = historyMotionVectors[pixel];
    float2 cameraMV = cameraMotionVectors[pixel];
    return depthTex[bodyDepthPixel] < 0.95
        && length(historyMV - cameraMV) > 0.01;
}

bool IsStableLocalBody(float2 canonicalUV) {
    float2 centerPixel = canonicalUV * resolution - 0.5;
    [unroll] for (int oy = -2; oy <= 2; ++oy) {
        [unroll] for (int ox = -2; ox <= 2; ++ox) {
            float2 sampleUV = (floor(centerPixel) + float2(ox, oy) + 0.5)
                / resolution;
            if (all(sampleUV >= 0.0) && all(sampleUV <= 1.0)
                && IsStableLocalBodyCore(sampleUV))
                return true;
        }
    }
    return false;
}

[numthreads(8, 8, 1)]
void CSMain)";
        const size_t mainPosition = shaderSource.find(mainAnchor);
        if (mainPosition == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: CSMain anchor not found for local-body identity path\n");
            return 1;
        }
        shaderSource.replace(mainPosition, mainAnchor.size(), bodyHelpers);

        const std::string uvAnchor =
            "float2 uv = ((float2)tid.xy + 0.5) / resolution;";
        const std::string uvReplacement = uvAnchor + R"(
    bool stableLocalBody = temporalMode > 0.5
        && cameraMvAvailable > 0.5 && IsStableLocalBody(uv);)";
        const size_t uvPosition = shaderSource.find(uvAnchor);
        if (uvPosition == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: output UV anchor not found for local-body identity path\n");
            return 1;
        }
        shaderSource.replace(uvPosition, uvAnchor.size(), uvReplacement);

        const std::string debugAnchor = R"(
    // 2. First projection estimate, then refine once using depth at the actual)";
        const std::string identityPath = R"(
    // Camera-relative body/hands remain at their prior same-eye screen
    // coordinate during locomotion.  Returning here also prevents stereo
    // disocclusion repair from replacing them with the opposite eye.
    if (stableLocalBody && false) {
        float2 identityColorUV = lerp(uv, 1.0 - uv, sourceFlip);
        int2 identityDepthPixel = clamp(
            (int2)(identityColorUV * depthResolution), int2(0, 0), dmax);
        output[tid.xy] = prevColor.SampleLevel(linearClamp,
            identityColorUV, 0);
        warpMotionOutput[tid.xy] = float2(0.0, 0.0);
        warpedDepthOutput[tid.xy] = depthTex[identityDepthPixel];
        return;
    }

    // 2. First projection estimate, then refine once using depth at the actual)";
        const size_t debugPosition = shaderSource.find(debugAnchor);
        if (debugPosition == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: projection anchor not found for local-body identity path\n");
            return 1;
        }
        shaderSource.replace(debugPosition, debugAnchor.size(), identityPath);

        const std::string sampleAnchor =
            "float2 sourceUV = saturate(parallaxUV);";
        const std::string sampleReplacement = R"(bool rejectedDisplacedBody =
        temporalMode > 0.5 && cameraMvAvailable > 0.5
        && IsStableLocalBody(parallaxUV);
    float2 sourceUV = saturate(parallaxUV);)";
        const size_t samplePosition = shaderSource.find(sampleAnchor);
        if (samplePosition == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: source sample anchor not found for local-body rejection\n");
            return 1;
        }
        shaderSource.replace(samplePosition, sampleAnchor.size(),
            sampleReplacement);

        if (!replaceShaderAll(
                "&& !sourceRayOOB && !firstProjectionOOB && !sourceOOB;",
                "&& !sourceRayOOB && !firstProjectionOOB && !sourceOOB\n"
                "        && !rejectedDisplacedBody;")) {
            std::fprintf(stderr,
                "ERROR: temporal validity anchor not found for body rejection\n");
            return 1;
        }
        if (!replaceShaderAll(
                "|| sourceRayOOB || firstProjectionOOB || sourceOOB;",
                "|| sourceRayOOB || firstProjectionOOB || sourceOOB\n"
                "        || rejectedDisplacedBody;")) {
            std::fprintf(stderr,
                "ERROR: stereo disocclusion anchor not found for body rejection\n");
            return 1;
        }
    }
    // Depth alone misses oblique fingertips and sleeves.  Camera-attached body
    // pixels are more reliably identified when Skyrim's game MV remains near
    // zero while the reconstructed camera MV carries locomotion.
    if (!replaceShaderAll(
            "bool firstPerson = d < 0.87;",
            "bool firstPerson = d < 0.87"
            " || length(historyMV - cameraMV) > 0.01;")) {
        std::fprintf(stderr,
            "ERROR: first-person classifier not found for MV residual test\n");
        return 1;
    }
    if (capturedStereoLayout && options.overrideRuntimeStereoConfidence) {
        if (!replaceShaderAll("warpConfidence < 0.95",
                "warpConfidence < " + std::to_string(
                    options.runtimeStereoConfidence))) {
            std::fprintf(stderr,
                "ERROR: runtime stereo confidence expression not found\n");
            return 1;
        }
    }
    if (capturedStereoLayout && options.overrideRuntimeStereoRadius) {
        if (!replaceShaderAll("static const int stereoSearchRadius = 12;",
                "static const int stereoSearchRadius = "
                    + std::to_string(options.runtimeStereoRadius) + ";")) {
            std::fprintf(stderr,
                "ERROR: runtime stereo search radius expression not found\n");
            return 1;
        }
    }
    if (capturedStereoLayout && options.overrideRuntimeStereoVerticalRadius) {
        const std::string radius = std::to_string(
            options.runtimeStereoVerticalRadius);
        if (!replaceShaderAll("for (int gatherY = -1; gatherY <= 1; ++gatherY)",
                "for (int gatherY = -" + radius + "; gatherY <= " + radius
                    + "; ++gatherY)")) {
            std::fprintf(stderr,
                "ERROR: runtime stereo vertical radius expression not found\n");
            return 1;
        }
    }
    if (capturedStereoLayout && options.runtimeStereoBackward) {
        if (!replaceShaderAll("otherValid = forwardCoverage;",
                "otherValid = otherValid;")) {
            std::fprintf(stderr,
                "ERROR: runtime stereo forward-coverage expression not found\n");
            return 1;
        }
    }
    if (capturedStereoLayout && (options.overrideRuntimeStereoDepthRatio
            || options.overrideRuntimeStereoDisparity)) {
        const std::string originalMask = R"(bool stereoDisocclusion = warpConfidence < 0.95
	    || sourceRayOOB || firstProjectionOOB || sourceOOB;)";
        const std::string broadMask = "bool stereoDisocclusion = true;";
        if (!replaceShaderAll(originalMask, broadMask)) {
            std::fprintf(stderr,
                "ERROR: runtime stereo disocclusion mask not found\n");
            return 1;
        }
        const std::string depthRead =
            "stereoRawDepth = currentOtherEyeDepth[finalOtherDepthPixel];";
        const std::string depthTest = depthRead + R"(
		float preliminaryStereoDepth = LinearizeDepth(
		    stereoRawDepth, nearZ, farZ) * depthScale;
		float stereoTemporalDepthRatio = max(preliminaryStereoDepth,
		    finalDepth * depthScale) / max(min(preliminaryStereoDepth,
		    finalDepth * depthScale), 0.001);
		float temporalStereoDepth = max(finalDepth * depthScale, 0.001);
		float4 temporalTargetPosition = float4(tanX * temporalStereoDepth,
		    tanY * temporalStereoDepth, -temporalStereoDepth, 1.0);
		float3 temporalOtherPosition = mul(targetToOtherMatrix,
		    temporalTargetPosition).xyz;
		float2 temporalOtherUV = float2(
		    (temporalOtherPosition.x / max(-temporalOtherPosition.z, 0.001)
		        - otherFovTanLeft) / (otherFovTanRight - otherFovTanLeft),
		    (temporalOtherPosition.y / max(-temporalOtherPosition.z, 0.001)
		        - otherFovTanUp) / (otherFovTanDown - otherFovTanUp));
		float stereoDisparityPixels = length((otherUV - temporalOtherUV)
		    * resolution);
		bool stereoDepthCandidate = warpConfidence < 0.95
		    || sourceRayOOB || firstProjectionOOB || sourceOOB
		    __STEREO_DEPTH_CONDITIONS__; )";
        std::string resolvedDepthTest = depthTest;
        std::string depthConditions;
        if (options.overrideRuntimeStereoDepthRatio) {
            depthConditions += "|| stereoTemporalDepthRatio > "
                + std::to_string(options.runtimeStereoDepthRatio);
        }
        if (options.overrideRuntimeStereoDisparity) {
            if (!depthConditions.empty())
                depthConditions += "\n\t\t    ";
            depthConditions += "|| stereoDisparityPixels > "
                + std::to_string(options.runtimeStereoDisparity);
        }
        const std::string marker = "__STEREO_DEPTH_CONDITIONS__";
        const size_t markerPosition = resolvedDepthTest.find(marker);
        resolvedDepthTest.replace(markerPosition, marker.size(),
            depthConditions);
        // This name occurs only on the exact final backward-lookup read; the
        // fixed-point loop indexes otherDepthPixel instead.
        const size_t finalRead = shaderSource.find(depthRead);
        if (finalRead == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: final runtime stereo depth read not found\n");
            return 1;
        }
        shaderSource.replace(finalRead, depthRead.size(), resolvedDepthTest);
        const std::string finalGuard =
            "if (otherValid && stereoRawDepth >= stereoNearThreshold";
        if (!replaceShaderAll(finalGuard,
                "if (otherValid && stereoDepthCandidate"
                " && stereoRawDepth >= stereoNearThreshold")) {
            std::fprintf(stderr,
                "ERROR: final runtime stereo guard not found\n");
            return 1;
        }
    }
    if (capturedStereoLayout && options.overrideRuntimeStereoMvDisagreement) {
        const std::string temporalBranch =
            "if (temporalMode > 0.5 && abs(mvScale) > 0.0001) {";
        if (!replaceShaderAll(temporalBranch,
                "float guideHistoryDifference = 0.0;\n    " + temporalBranch)) {
            std::fprintf(stderr,
                "ERROR: temporal MV branch not found for disagreement mask\n");
            return 1;
        }
        const std::string historyFlip = R"(if (sourceFlip.y > 0.5)
					historyMV.y = -historyMV.y;)";
        const std::string historyDifference = historyFlip
            + "\n\t\t\t\tguideHistoryDifference = length(mv - historyMV);";
        if (!replaceShaderAll(historyFlip, historyDifference)) {
            std::fprintf(stderr,
                "ERROR: history MV comparison not found for disagreement mask\n");
            return 1;
        }
        const std::string maskTail =
            "|| sourceRayOOB || firstProjectionOOB || sourceOOB;";
        const std::string disagreementCondition =
            "\n\t    || guideHistoryDifference > "
            + std::to_string(options.runtimeStereoMvDisagreement);
        if (!replaceShaderAll(maskTail,
                maskTail.substr(0, maskTail.size() - 1)
                + disagreementCondition + ";")) {
            // The depth-ratio experiment replaces the original mask first and
            // creates stereoDepthCandidate. Compose the two diagnostics by
            // appending the MV test to that generated expression.
            const std::string candidateAnchor = "bool stereoDepthCandidate =";
            const size_t candidateStart = shaderSource.find(candidateAnchor);
            const size_t candidateEnd = candidateStart == std::string::npos
                ? std::string::npos : shaderSource.find(';', candidateStart);
            if (candidateEnd == std::string::npos) {
                std::fprintf(stderr,
                    "ERROR: runtime stereo mask tail not found for MV disagreement\n");
                return 1;
            }
            shaderSource.insert(candidateEnd, disagreementCondition);
        }
    }
    if (options.stereoFill) {
        float targetPose[7] = {};
        float otherPose[7] = {};
        float otherFovRadians[4] = {};
        float targetToOther[16] = {};
        float otherToTarget[16] = {};
        if (!ReadManifestPose(options.captureFolder / "manifest.json",
                "nativeTargetRenderPose", targetPose)
            || !ReadManifestPose(options.captureFolder / "manifest.json",
                "currentOtherEyeRenderPose", otherPose)
            || !ReadManifestFloat4(options.captureFolder / "manifest.json",
                "currentOtherEyeRenderFovRadians", otherFovRadians)) {
            std::fprintf(stderr,
                "ERROR: current stereo pose/FOV missing for stereo fill\n");
            return 1;
        }
        BuildPoseDeltaMatrix(targetPose, otherPose,
            options.otherEyeTranslationScale, targetToOther);
        BuildPoseDeltaMatrix(otherPose, targetPose,
            options.otherEyeTranslationScale, otherToTarget);
        auto row = [&](int index) {
            return "float4(" + std::to_string(targetToOther[index]) + ","
                + std::to_string(targetToOther[index + 1]) + ","
                + std::to_string(targetToOther[index + 2]) + ","
                + std::to_string(targetToOther[index + 3]) + ")";
        };
        auto inverseRow = [&](int index) {
            return "float4(" + std::to_string(otherToTarget[index]) + ","
                + std::to_string(otherToTarget[index + 1]) + ","
                + std::to_string(otherToTarget[index + 2]) + ","
                + std::to_string(otherToTarget[index + 3]) + ")";
        };
        const float otherTanLeft = std::tan(otherFovRadians[0]);
        const float otherTanRight = std::tan(otherFovRadians[1]);
        const float otherTanUp = std::tan(otherFovRadians[2]);
        const float otherTanDown = std::tan(otherFovRadians[3]);

        const std::string textureAnchor =
            "Texture2D<float2> cameraMotionVectors : register(t5);";
        const std::string textureReplacement = textureAnchor
            + "\nTexture2D<float4> currentOtherEyeColor : register(t6);"
              "\nTexture2D<float> currentOtherEyeDepth : register(t7);";
        size_t position = shaderSource.find(textureAnchor);
        if (position == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: camera MV declaration not found for stereo fill\n");
            return 1;
        }
        shaderSource.replace(position, textureAnchor.size(), textureReplacement);

        const std::string outputAnchor = "    output[tid.xy] = color;";
        std::string fillCode = R"(
    // Current-other-eye reconstruction is reserved for temporal holes. Starting
    // from the matching tangent-space ray, two depth iterations account for
    // stereo translation before sampling the authoritative current image.
    float2 otherUV = float2(
        (tanX - __OTHER_LEFT__) / (__OTHER_RIGHT__ - __OTHER_LEFT__),
        (tanY - __OTHER_UP__) / (__OTHER_DOWN__ - __OTHER_UP__));
    bool otherValid = !any(otherUV < 0.0) && !any(otherUV > 1.0);
    float otherLinearDepth = farZ;
    float otherRawDepth = 1.0;
    [unroll] for (int stereoIteration = 0; stereoIteration < 2; ++stereoIteration) {
        float2 otherTextureUV = lerp(saturate(otherUV),
            1.0 - saturate(otherUV), targetFlip);
        int2 otherDepthPixel = clamp((int2)(otherTextureUV * depthResolution),
            int2(0,0), int2((int)depthResolution.x - 1,
            (int)depthResolution.y - 1));
        otherRawDepth = currentOtherEyeDepth[otherDepthPixel];
        otherLinearDepth = LinearizeDepth(otherRawDepth, nearZ, farZ);
        float stereoDepth = max(otherLinearDepth * depthScale, 0.001);
        float4 targetPosition = float4(tanX * stereoDepth,
            tanY * stereoDepth, -stereoDepth, 1.0);
        float3 otherPosition = float3(dot(__OTHER_ROW0__, targetPosition),
            dot(__OTHER_ROW1__, targetPosition),
            dot(__OTHER_ROW2__, targetPosition));
        otherValid = otherValid && otherPosition.z < -0.001;
        float otherTanX = otherPosition.x / max(-otherPosition.z, 0.001);
        float otherTanY = otherPosition.y / max(-otherPosition.z, 0.001);
        otherUV = float2(
            (otherTanX - __OTHER_LEFT__) / (__OTHER_RIGHT__ - __OTHER_LEFT__),
            (otherTanY - __OTHER_UP__) / (__OTHER_DOWN__ - __OTHER_UP__));
        otherValid = otherValid && !any(otherUV < 0.0) && !any(otherUV > 1.0);
    }
    // The loop's depth belongs to the coordinate *before* its final projection.
    // Re-read at the exact coordinate used for color so near first-person
    // geometry cannot pass the guard because depth and color came from
    // different pixels.
    float2 finalOtherTextureUV = lerp(saturate(otherUV),
        1.0 - saturate(otherUV), targetFlip);
    int2 finalOtherDepthPixel = clamp(
        (int2)(finalOtherTextureUV * depthResolution), int2(0,0),
        int2((int)depthResolution.x - 1, (int)depthResolution.y - 1));
    otherRawDepth = currentOtherEyeDepth[finalOtherDepthPixel];
    bool stereoFillPixel = __FILL_ALL__ || warpConfidence < __FILL_THRESHOLD__
        || sourceRayOOB || firstProjectionOOB || sourceOOB;
    // Backward stereo lookup is ambiguous at a depth discontinuity and may
    // converge to background even though the current eye contains a foreground
    // NPC covering this target pixel. Recreate the small relevant part of a
    // forward z-buffer: project nearby current-eye samples into this target
    // pixel and retain the closest one. With no forward coverage, preserve the
    // same-eye temporal result instead of painting a background hole.
    if (stereoFillPixel && __STEREO_SEARCH_RADIUS__ > 0) {
        bool forwardCoverage = false;
        float closestTargetDepth = farZ * max(depthScale, 1.0);
        float closestRawDepth = otherRawDepth;
        float2 closestTextureUV = finalOtherTextureUV;
        [unroll] for (int gatherY = -1; gatherY <= 1; ++gatherY) {
            [unroll] for (int gatherX = -__STEREO_SEARCH_RADIUS__;
                gatherX <= __STEREO_SEARCH_RADIUS__; ++gatherX) {
                int2 candidatePixel = clamp(finalOtherDepthPixel
                    + int2(gatherX, gatherY), int2(0,0),
                    int2((int)depthResolution.x - 1,
                    (int)depthResolution.y - 1));
                float candidateRawDepth = currentOtherEyeDepth[candidatePixel];
                if (candidateRawDepth < 0.87)
                    continue;
                float candidateDepth = max(LinearizeDepth(candidateRawDepth,
                    nearZ, farZ) * depthScale, 0.001);
                float2 candidateTextureUV = ((float2)candidatePixel + 0.5)
                    / depthResolution;
                float2 candidateOtherUV = lerp(candidateTextureUV,
                    1.0 - candidateTextureUV, targetFlip);
                float candidateTanX = lerp(__OTHER_LEFT__, __OTHER_RIGHT__,
                    candidateOtherUV.x);
                float candidateTanY = lerp(__OTHER_UP__, __OTHER_DOWN__,
                    candidateOtherUV.y);
                float4 candidateOtherPosition = float4(
                    candidateTanX * candidateDepth,
                    candidateTanY * candidateDepth, -candidateDepth, 1.0);
                float3 candidateTargetPosition = float3(
                    dot(__TARGET_ROW0__, candidateOtherPosition),
                    dot(__TARGET_ROW1__, candidateOtherPosition),
                    dot(__TARGET_ROW2__, candidateOtherPosition));
                float candidateTargetDepth = -candidateTargetPosition.z;
                if (candidateTargetDepth <= 0.001)
                    continue;
                float2 candidateTargetUV = float2(
                    (candidateTargetPosition.x / candidateTargetDepth
                        - targetFovTanLeft)
                        / (targetFovTanRight - targetFovTanLeft),
                    (candidateTargetPosition.y / candidateTargetDepth
                        - targetFovTanUp)
                        / (targetFovTanDown - targetFovTanUp));
                int2 projectedPixel = (int2)floor(candidateTargetUV * resolution);
                if (all(projectedPixel == (int2)tid.xy)
                    && candidateTargetDepth < closestTargetDepth) {
                    forwardCoverage = true;
                    closestTargetDepth = candidateTargetDepth;
                    closestRawDepth = candidateRawDepth;
                    closestTextureUV = candidateTextureUV;
                }
            }
        }
        otherValid = forwardCoverage;
        if (forwardCoverage) {
            otherRawDepth = closestRawDepth;
            finalOtherTextureUV = closestTextureUV;
        }
    }
    otherLinearDepth = LinearizeDepth(otherRawDepth, nearZ, farZ);
    // Keep first-person geometry on same-eye history: the several-centimetre
    // eye baseline is too large relative to hands and the VR body.
    if (otherValid && stereoFillPixel && d >= 0.87 && otherRawDepth >= 0.87
        && otherLinearDepth > nearFadeDepth * 2.0) {
        color = currentOtherEyeColor.SampleLevel(linearClamp,
            finalOtherTextureUV, 0);
    }

    output[tid.xy] = color;)";
        auto replaceAll = [&](const std::string& marker, const std::string& value) {
            size_t markerPosition = 0;
            while ((markerPosition = fillCode.find(marker, markerPosition))
                != std::string::npos) {
                fillCode.replace(markerPosition, marker.size(), value);
                markerPosition += value.size();
            }
        };
        replaceAll("__OTHER_LEFT__", std::to_string(otherTanLeft));
        replaceAll("__OTHER_RIGHT__", std::to_string(otherTanRight));
        replaceAll("__OTHER_UP__", std::to_string(otherTanUp));
        replaceAll("__OTHER_DOWN__", std::to_string(otherTanDown));
        replaceAll("__OTHER_ROW0__", row(0));
        replaceAll("__OTHER_ROW1__", row(4));
        replaceAll("__OTHER_ROW2__", row(8));
        replaceAll("__TARGET_ROW0__", inverseRow(0));
        replaceAll("__TARGET_ROW1__", inverseRow(4));
        replaceAll("__TARGET_ROW2__", inverseRow(8));
        replaceAll("__FILL_ALL__", options.stereoFillAll ? "true" : "false");
        replaceAll("__FILL_THRESHOLD__",
            std::to_string(options.stereoFillThreshold));
        replaceAll("__STEREO_SEARCH_RADIUS__",
            std::to_string(options.stereoSearchRadius));
        position = shaderSource.find(outputAnchor);
        if (position == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: output expression not found for stereo fill\n");
            return 1;
        }
        shaderSource.replace(position, outputAnchor.size(), fillCode);
    }
    if (useHistoryMvExperiment) {
        const std::string textureAnchor =
            "Texture2D<float4> targetColor  : register(t3);";
        const std::string textureReplacement = textureAnchor
            + "\nTexture2D<float2> historyMotionVectors : register(t4);";
        size_t position = shaderSource.find(textureAnchor);
        if (position == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: target texture declaration not found for history MV\n");
            return 1;
        }
        shaderSource.replace(position, textureAnchor.size(), textureReplacement);
    }
    if (options.overrideCameraResidualThreshold) {
        const std::string original = "sourceCameraMag2 * 0.0025";
        const std::string replacement = "sourceCameraMag2 * "
            + std::to_string(options.cameraResidualThreshold);
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: camera residual threshold not found\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
    }
    if (options.overrideCameraResidualScale) {
        const std::string original = "parallaxUV += objectResidual * mvScale;";
        const std::string replacement = "parallaxUV += objectResidual * (mvScale * "
            + std::to_string(options.cameraResidualScale) + ");";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: camera residual scale expression not found\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
    }
    if (options.otherEyeFovRemap) {
        float otherFovRadians[4] = {};
        if (!ReadManifestFloat4(options.captureFolder / "manifest.json",
                "currentOtherEyeRenderFovRadians", otherFovRadians)) {
            std::fprintf(stderr,
                "ERROR: currentOtherEyeRenderFovRadians missing from manifest\n");
            return 1;
        }
        const float otherTanLeft = std::tan(otherFovRadians[0]);
        const float otherTanRight = std::tan(otherFovRadians[1]);
        const float otherTanUp = std::tan(otherFovRadians[2]);
        const float otherTanDown = std::tan(otherFovRadians[3]);
        const std::string original =
            "float2 mvCanonicalUV = saturate(parallaxUV);";
        std::string replacement =
            "float2 missingEyeMVUV = saturate(parallaxUV);\n"
            "        float missingEyeMVTanX = lerp(sourceFovTanLeft, "
            "sourceFovTanRight, missingEyeMVUV.x);\n"
            "        float missingEyeMVTanY = lerp(sourceFovTanUp, "
            "sourceFovTanDown, missingEyeMVUV.y);\n";
        if (options.otherEyeDepthRemap) {
            float targetPose[7] = {};
            float otherPose[7] = {};
            float targetToOther[16] = {};
            if (!ReadManifestPose(options.captureFolder / "manifest.json",
                    "nativeTargetRenderPose", targetPose)
                || !ReadManifestPose(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderPose", otherPose)) {
                std::fprintf(stderr,
                    "ERROR: current stereo poses missing from manifest\n");
                return 1;
            }
            BuildPoseDeltaMatrix(targetPose, otherPose,
                options.otherEyeTranslationScale, targetToOther);
            auto row = [&](int index) {
                return "float4(" + std::to_string(targetToOther[index]) + ","
                    + std::to_string(targetToOther[index + 1]) + ","
                    + std::to_string(targetToOther[index + 2]) + ","
                    + std::to_string(targetToOther[index + 3]) + ")";
            };
            replacement +=
                "        float2 missingEyeDepthUV = lerp(missingEyeMVUV, "
                "1.0 - missingEyeMVUV, sourceFlip);\n"
                "        int2 missingEyeDepthMax = int2((int)depthResolution.x - 1, "
                "(int)depthResolution.y - 1);\n"
                "        int2 missingEyeDepthPixel = clamp((int2)(missingEyeDepthUV "
                "* depthResolution), int2(0,0), missingEyeDepthMax);\n"
                "        float missingEyeGuideDepth = LinearizeDepth("
                "depthTex[missingEyeDepthPixel], nearZ, farZ) * depthScale;\n"
                "        float3 missingEyeGuidePos = float3(missingEyeMVTanX * "
                "missingEyeGuideDepth, missingEyeMVTanY * missingEyeGuideDepth, "
                "-missingEyeGuideDepth);\n"
                "        float4 missingEyeGuidePos4 = float4(missingEyeGuidePos, 1.0);\n"
                "        float3 otherEyeGuidePos = float3(dot(" + row(0)
                + ", missingEyeGuidePos4), dot(" + row(4)
                + ", missingEyeGuidePos4), dot(" + row(8)
                + ", missingEyeGuidePos4));\n"
                "        float otherEyeGuideTanX = otherEyeGuidePos.x / "
                "max(-otherEyeGuidePos.z, 0.001);\n"
                "        float otherEyeGuideTanY = otherEyeGuidePos.y / "
                "max(-otherEyeGuidePos.z, 0.001);\n"
                "        float2 mvCanonicalUV = float2((otherEyeGuideTanX - "
                + std::to_string(otherTanLeft) + ") / ("
                + std::to_string(otherTanRight - otherTanLeft)
                + "), (otherEyeGuideTanY - " + std::to_string(otherTanUp)
                + ") / (" + std::to_string(otherTanDown - otherTanUp) + "));";
        } else {
            replacement +=
                "        float2 mvCanonicalUV = float2((missingEyeMVTanX - "
                + std::to_string(otherTanLeft) + ") / ("
                + std::to_string(otherTanRight - otherTanLeft)
                + "), (missingEyeMVTanY - " + std::to_string(otherTanUp)
                + ") / (" + std::to_string(otherTanDown - otherTanUp) + "));";
        }
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: MV coordinate expression not found for other-eye remap\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
        if (options.otherEyeVectorTransform) {
            float targetPose[7] = {};
            float otherPose[7] = {};
            float sourcePose[7] = {};
            if (!ReadManifestPose(options.captureFolder / "manifest.json",
                    "nativeTargetRenderPose", targetPose)
                || !ReadManifestPose(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderPose", otherPose)
                || !ReadManifestPose(options.captureFolder / "manifest.json",
                    "sourcePose", sourcePose)) {
                std::fprintf(stderr,
                    "ERROR: stereo/source poses missing for vector transform\n");
                return 1;
            }

            const float currentEyeDelta[3] = {
                otherPose[4] - targetPose[4],
                otherPose[5] - targetPose[5],
                otherPose[6] - targetPose[6]
            };
            const float inverseTargetOrientation[4] = {
                -targetPose[0], -targetPose[1], -targetPose[2], targetPose[3]
            };
            float localEyeDelta[3] = {};
            float previousEyeDelta[3] = {};
            RotateVector(inverseTargetOrientation, currentEyeDelta, localEyeDelta);
            RotateVector(sourcePose, localEyeDelta, previousEyeDelta);
            float previousOtherPose[7] = {
                sourcePose[0], sourcePose[1], sourcePose[2], sourcePose[3],
                sourcePose[4] + previousEyeDelta[0],
                sourcePose[5] + previousEyeDelta[1],
                sourcePose[6] + previousEyeDelta[2]
            };
            float previousOtherToMissing[16] = {};
            BuildPoseDeltaMatrix(previousOtherPose, sourcePose,
                options.otherEyeTranslationScale, previousOtherToMissing);
            auto previousRow = [&](int index) {
                return "float4(" + std::to_string(previousOtherToMissing[index]) + ","
                    + std::to_string(previousOtherToMissing[index + 1]) + ","
                    + std::to_string(previousOtherToMissing[index + 2]) + ","
                    + std::to_string(previousOtherToMissing[index + 3]) + ")";
            };
            const std::string motionExpression = "parallaxUV += mv * mvScale;";
            const std::string motionReplacement = R"(
        float2 preliminarySourceUV = saturate(missingEyeMVUV + mv);
        float2 preliminaryDepthUV = lerp(preliminarySourceUV,
            1.0 - preliminarySourceUV, sourceFlip);
        int2 preliminaryDepthMax = int2((int)depthResolution.x - 1,
            (int)depthResolution.y - 1);
        int2 preliminaryDepthPixel = clamp((int2)(preliminaryDepthUV * depthResolution),
            int2(0,0), preliminaryDepthMax);
        float previousGuideDepth = LinearizeDepth(depthTex[preliminaryDepthPixel],
            nearZ, farZ) * depthScale;
        float2 previousOtherUV = mvCanonicalUV + mv;
        float previousOtherTanX = lerp(__OTHER_LEFT__, __OTHER_RIGHT__, previousOtherUV.x);
        float previousOtherTanY = lerp(__OTHER_UP__, __OTHER_DOWN__, previousOtherUV.y);
        float4 previousOtherPos = float4(previousOtherTanX * previousGuideDepth,
            previousOtherTanY * previousGuideDepth, -previousGuideDepth, 1.0);
        float3 previousMissingPos = float3(
            dot(__PREVIOUS_ROW0__, previousOtherPos),
            dot(__PREVIOUS_ROW1__, previousOtherPos),
            dot(__PREVIOUS_ROW2__, previousOtherPos));
        float2 convertedSourceUV = float2(
            (previousMissingPos.x / max(-previousMissingPos.z, 0.001)
                - sourceFovTanLeft) / (sourceFovTanRight - sourceFovTanLeft),
            (previousMissingPos.y / max(-previousMissingPos.z, 0.001)
                - sourceFovTanUp) / (sourceFovTanDown - sourceFovTanUp));
        mv = convertedSourceUV - missingEyeMVUV;
        parallaxUV += mv * mvScale;)";
            std::string transformed = motionReplacement;
            auto replaceAll = [&](const std::string& marker, const std::string& value) {
                const size_t markerPosition = transformed.find(marker);
                transformed.replace(markerPosition, marker.size(), value);
            };
            replaceAll("__OTHER_LEFT__", std::to_string(otherTanLeft));
            replaceAll("__OTHER_RIGHT__", std::to_string(otherTanRight));
            replaceAll("__OTHER_UP__", std::to_string(otherTanUp));
            replaceAll("__OTHER_DOWN__", std::to_string(otherTanDown));
            replaceAll("__PREVIOUS_ROW0__", previousRow(0));
            replaceAll("__PREVIOUS_ROW1__", previousRow(4));
            replaceAll("__PREVIOUS_ROW2__", previousRow(8));
            const size_t motionPosition = shaderSource.find(motionExpression);
            if (motionPosition == std::string::npos) {
                std::fprintf(stderr,
                    "ERROR: current MV expression not found for vector transform\n");
                return 1;
            }
            shaderSource.replace(motionPosition, motionExpression.size(), transformed);
        }
    }
    if (useHistoryMvExperiment) {
        const std::string original = "float2 mv = motionVectors[mvPix];";
        const std::string replacement = original + R"(
        float2 historyCanonicalUV = saturate(parallaxUV);
        float2 historyTextureUV = lerp(historyCanonicalUV,
            1.0 - historyCanonicalUV, sourceFlip);
        int2 historyPixel = clamp((int2)(historyTextureUV * resolution),
            int2(0,0), int2((int)resolution.x - 1, (int)resolution.y - 1));
        float2 historyMV = historyMotionVectors[historyPixel];
        if (sourceFlip.y > 0.5)
            historyMV.y = -historyMV.y;
        if (length(mv - historyMV) > __HISTORY_MV_REJECT__)
            mv = historyMV;
        mv = lerp(mv, historyMV, __HISTORY_MV_WEIGHT__);)";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: MV load not found for history blend\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
        const std::string marker = "__HISTORY_MV_WEIGHT__";
        const size_t markerPosition = shaderSource.find(marker);
        shaderSource.replace(markerPosition, marker.size(),
            std::to_string(options.historyMvWeight));
        const std::string rejectMarker = "__HISTORY_MV_REJECT__";
        const size_t rejectPosition = shaderSource.find(rejectMarker);
        shaderSource.replace(rejectPosition, rejectMarker.size(),
            std::to_string(options.historyMvReject));
    }
    if (options.mvIterations > 1
        && (options.overrideMvScaleX || options.overrideMvScaleY)) {
        std::fprintf(stderr,
            "ERROR: --mv-iterations cannot yet be combined with axis MV overrides\n");
        return 1;
    }
    if (options.overrideMvScaleX || options.overrideMvScaleY) {
        const float mvScaleX = options.overrideMvScaleX ? options.mvScaleX : constants[38];
        const float mvScaleY = options.overrideMvScaleY ? options.mvScaleY : constants[38];
        const std::string original = "parallaxUV -= mv * mvScale;";
        const std::string replacement = "parallaxUV -= mv * float2("
            + std::to_string(mvScaleX) + "," + std::to_string(mvScaleY) + ");";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: MV expression not found in captured shader\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
        // The captured build had mvScale=0, which would compile out the entire branch.
        constants[38] = 1.0f;
    }
    if (options.noConfidenceBlend) {
        const std::string currentOriginal =
            "&& (warpConfidence > 0.0 || exactCameraSampleValid))";
        const std::string currentReplacement =
            "&& (!sourceRayOOB && !firstProjectionOOB && !sourceOOB))";
        const size_t currentPosition = shaderSource.find(currentOriginal);
        if (currentPosition != std::string::npos) {
            shaderSource.replace(currentPosition, currentOriginal.size(),
                currentReplacement);
        } else {
            const std::string legacyOriginal =
                "float4 color = lerp(fallbackColor, warpedColor, warpConfidence);";
            const std::string legacyReplacement =
                "float4 color = (temporalMode > 0.5 && warpConfidence > 0.0) "
                "? warpedColor : lerp(fallbackColor, warpedColor, warpConfidence);";
            const size_t legacyPosition = shaderSource.find(legacyOriginal);
            if (legacyPosition == std::string::npos) {
                std::fprintf(stderr,
                    "ERROR: confidence expression not found in captured shader\n");
                return 1;
            }
            shaderSource.replace(legacyPosition, legacyOriginal.size(),
                legacyReplacement);
        }
    }
    if (options.captureFitMv) {
        // Deliberately diagnostic: these coefficients were least-squares fitted
        // from this capture's source and real target vector fields. They establish
        // how much of the remaining image error is predictable by a compact field
        // correction; they are not suitable runtime constants.
        const std::string original =
            "float2 mv = motionVectors[mvPix];";
        const std::string replacement = R"(
        float2 rawCapturedMV = motionVectors[mvPix];
        float2 centeredMVUV = mvCanonicalUV - 0.5;
        float2 mv = float2(
            0.957385208 * rawCapturedMV.x + 0.031802226 * rawCapturedMV.y
                + 0.003039861 * centeredMVUV.x - 0.000053839 * centeredMVUV.y
                + 0.001836044,
            0.054204006 * rawCapturedMV.x + 1.02600216 * rawCapturedMV.y
                + 0.000721476 * centeredMVUV.x + 0.002262800 * centeredMVUV.y
                - 0.000501786);)";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: MV load not found for capture fit\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
    }
    if (options.mvIterations > 1) {
        const std::string original = "parallaxUV -= mv * mvScale;";
        const std::string replacement = R"(
        float2 mvBaseUV = parallaxUV;
        parallaxUV = mvBaseUV - mv * mvScale;
        [loop] for (int mvIteration = 1; mvIteration < __MV_ITERATIONS__; ++mvIteration) {
            float2 advectedCanonicalUV = saturate(lerp(
                mvBaseUV, parallaxUV, __MV_ADVECTION__));
            float2 advectedTextureUV = lerp(advectedCanonicalUV,
                1.0 - advectedCanonicalUV, sourceFlip);
            int2 advectedPixel = clamp((int2)(advectedTextureUV * resolution),
                int2(0,0), int2((int)resolution.x - 1, (int)resolution.y - 1));
            float2 advectedMV = motionVectors[advectedPixel];
            if (sourceFlip.y > 0.5)
                advectedMV.y = -advectedMV.y;
            parallaxUV = mvBaseUV - advectedMV * mvScale;
        })";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: MV expression not found for advection\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
        const std::string marker = "__MV_ITERATIONS__";
        const size_t markerPosition = shaderSource.find(marker);
        shaderSource.replace(markerPosition, marker.size(),
            std::to_string(options.mvIterations));
        const std::string advectionMarker = "__MV_ADVECTION__";
        const size_t advectionPosition = shaderSource.find(advectionMarker);
        shaderSource.replace(advectionPosition, advectionMarker.size(),
            std::to_string(options.mvAdvection));
        if (options.captureFitMv) {
            const std::string advectedOriginal =
                "float2 advectedMV = motionVectors[advectedPixel];";
            const std::string advectedReplacement = R"(
            float2 rawAdvectedMV = motionVectors[advectedPixel];
            float2 centeredAdvectedUV = advectedCanonicalUV - 0.5;
            float2 advectedMV = float2(
                0.957385208 * rawAdvectedMV.x + 0.031802226 * rawAdvectedMV.y
                    + 0.003039861 * centeredAdvectedUV.x
                    - 0.000053839 * centeredAdvectedUV.y + 0.001836044,
                0.054204006 * rawAdvectedMV.x + 1.02600216 * rawAdvectedMV.y
                    + 0.000721476 * centeredAdvectedUV.x
                    + 0.002262800 * centeredAdvectedUV.y - 0.000501786);)";
            const size_t advectedLoadPosition = shaderSource.find(advectedOriginal);
            if (advectedLoadPosition == std::string::npos) {
                std::fprintf(stderr,
                    "ERROR: advected MV load not found for capture fit\n");
                return 1;
            }
            shaderSource.replace(advectedLoadPosition, advectedOriginal.size(),
                advectedReplacement);
        }
    }

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = {};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context);
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERROR: D3D11CreateDevice failed 0x%08X\n", unsigned(hr));
        return 1;
    }

    const UINT compileFlags = D3DCOMPILE_PACK_MATRIX_ROW_MAJOR
        | D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
    auto compileShader = [&](const std::string& source, const char* sourceName,
                             const char* entryPoint) -> ID3D11ComputeShader* {
        ID3DBlob* shaderBlob = nullptr;
        ID3DBlob* errors = nullptr;
        HRESULT compileHr = D3DCompile(source.data(), source.size(), sourceName,
            nullptr, nullptr, entryPoint, "cs_5_0", compileFlags, 0,
            &shaderBlob, &errors);
        if (FAILED(compileHr)) {
            std::fprintf(stderr, "ERROR: compiling %s/%s failed 0x%08X\n",
                sourceName, entryPoint, unsigned(compileHr));
            if (errors)
                std::fprintf(stderr, "%s\n",
                    static_cast<const char*>(errors->GetBufferPointer()));
            Release(errors);
            Release(shaderBlob);
            return nullptr;
        }
        Release(errors);
        ID3D11ComputeShader* result = nullptr;
        compileHr = device->CreateComputeShader(shaderBlob->GetBufferPointer(),
            shaderBlob->GetBufferSize(), nullptr, &result);
        Release(shaderBlob);
        if (FAILED(compileHr)) {
            std::fprintf(stderr, "ERROR: creating %s/%s failed 0x%08X\n",
                sourceName, entryPoint, unsigned(compileHr));
            return nullptr;
        }
        return result;
    };

    ID3D11ComputeShader* shader = compileShader(shaderSource,
        "warp_shader.hlsl", "CSMain");
    ID3D11ComputeShader* forwardClearShader = nullptr;
    ID3D11ComputeShader* forwardDepthShader = nullptr;
    ID3D11ComputeShader* forwardColorShader = nullptr;
    ID3D11ComputeShader* forwardNearGatherShader = nullptr;
    ID3D11ComputeShader* forwardBodyDepthShader = nullptr;
    ID3D11ComputeShader* forwardBodyColorShader = nullptr;
    ID3D11ComputeShader* forwardCurrentBodyDepthShader = nullptr;
    ID3D11ComputeShader* forwardCurrentBodyColorShader = nullptr;
    ID3D11ComputeShader* forwardCurrentBodyResolveShader = nullptr;
    ID3D11ComputeShader* forwardStableBodyRestoreShader = nullptr;
    ID3D11ComputeShader* forwardOldBodyDisocclusionShader = nullptr;
    ID3D11ComputeShader* forwardCrackFillShader = nullptr;
    if (options.forwardSplat) {
        std::string forwardSource = std::string(kForwardScatterHLSL)
            + kForwardScatterTailHLSL + kForwardScatterBodyTailHLSL;
        const std::string marker = "__SPLAT_RADIUS__";
        size_t markerPosition = 0;
        while ((markerPosition = forwardSource.find(marker, markerPosition))
            != std::string::npos) {
            const std::string replacement = std::to_string(options.splatRadius);
            forwardSource.replace(markerPosition, marker.size(), replacement);
            markerPosition += replacement.size();
        }
        const std::string nearMarker = "__SPLAT_NEAR__";
        markerPosition = 0;
        while ((markerPosition = forwardSource.find(nearMarker,
                    markerPosition)) != std::string::npos) {
            const std::string replacement = std::to_string(options.splatNear);
            forwardSource.replace(markerPosition, nearMarker.size(),
                replacement);
            markerPosition += replacement.size();
        }
        forwardClearShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSClearDepth");
        forwardDepthShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSForwardDepth");
        forwardColorShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSForwardColor");
        forwardNearGatherShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSNearGather");
        forwardBodyDepthShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSBodyDepth");
        forwardBodyColorShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSBodyColor");
        forwardCurrentBodyDepthShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSCurrentBodyDepth");
        forwardCurrentBodyColorShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSCurrentBodyColor");
        forwardCurrentBodyResolveShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSCurrentBodyResolve");
        forwardStableBodyRestoreShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSStableBodyRestore");
        forwardOldBodyDisocclusionShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSOldBodyDisocclusion");
        if (options.splatCrackFill)
            forwardCrackFillShader = compileShader(forwardSource,
                "forward_scatter.hlsl", "CSForwardCrackFill");
    }
    if (!shader || (options.forwardSplat
        && (!forwardClearShader || !forwardDepthShader || !forwardColorShader
            || !forwardNearGatherShader
            || !forwardBodyDepthShader || !forwardBodyColorShader
            || !forwardCurrentBodyDepthShader || !forwardCurrentBodyColorShader
            || !forwardCurrentBodyResolveShader
            || !forwardStableBodyRestoreShader
            || !forwardOldBodyDisocclusionShader
            || (options.splatCrackFill && !forwardCrackFillShader)))) {
        Release(forwardCrackFillShader);
        Release(forwardOldBodyDisocclusionShader);
        Release(forwardStableBodyRestoreShader);
        Release(forwardCurrentBodyResolveShader);
        Release(forwardCurrentBodyColorShader);
        Release(forwardCurrentBodyDepthShader);
        Release(forwardBodyColorShader);
        Release(forwardBodyDepthShader);
        Release(forwardNearGatherShader);
        Release(forwardColorShader);
        Release(forwardDepthShader);
        Release(forwardClearShader);
        Release(shader);
        Release(context);
        Release(device);
        return 1;
    }

    ID3D11Texture2D* inputTextures[8] = {};
    ID3D11ShaderResourceView* inputViews[8] = {};
    ID3D11Texture2D* forwardInputTextures[4] = {};
    ID3D11ShaderResourceView* forwardInputViews[4] = {};
    if (!CreateTextureAndSRV(device, sourceColor, &inputTextures[0], &inputViews[0])
        || !CreateTextureAndSRV(device, sourceMv, &inputTextures[1], &inputViews[1])
        || !CreateTextureAndSRV(device, sourceDepth, &inputTextures[2], &inputViews[2])
        || !CreateTextureAndSRV(device, targetColor, &inputTextures[3], &inputViews[3])
        || (bindHistoryMv
            && !CreateTextureAndSRV(device, historyMv,
                &inputTextures[4], &inputViews[4]))
        || !CreateTextureAndSRV(device, sourceCameraMv,
            &inputTextures[5], &inputViews[5])
        || (bindStereoInputs
            && (!CreateTextureAndSRV(device, stereoColor,
                    &inputTextures[6], &inputViews[6])
                || !CreateTextureAndSRV(device, stereoDepth,
                    &inputTextures[7], &inputViews[7])))) {
        std::fprintf(stderr, "ERROR: failed to create one or more input textures\n");
        return 1;
    }
    if (options.forwardSplatOtherEye
        && (!CreateTextureAndSRV(device, forwardColor,
                &forwardInputTextures[0], &forwardInputViews[0])
            || !CreateTextureAndSRV(device, forwardDepth,
                &forwardInputTextures[1], &forwardInputViews[1])
            || !CreateTextureAndSRV(device, forwardTargetDepth,
                &forwardInputTextures[2], &forwardInputViews[2])
            || !CreateTextureAndSRV(device, forwardCameraMv,
                &forwardInputTextures[3], &forwardInputViews[3]))) {
        std::fprintf(stderr,
            "ERROR: failed to create current-other-eye forward inputs\n");
        return 1;
    }

    D3D11_TEXTURE2D_DESC outputDesc = {};
    outputDesc.Width = sourceColor.header.width;
    outputDesc.Height = sourceColor.header.height;
    outputDesc.MipLevels = 1;
    outputDesc.ArraySize = 1;
    outputDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    outputDesc.SampleDesc.Count = 1;
    outputDesc.Usage = D3D11_USAGE_DEFAULT;
    outputDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* outputTexture = nullptr;
    ID3D11UnorderedAccessView* outputView = nullptr;
    hr = device->CreateTexture2D(&outputDesc, nullptr, &outputTexture);
    if (SUCCEEDED(hr))
        hr = device->CreateUnorderedAccessView(outputTexture, nullptr, &outputView);
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERROR: failed to create output texture 0x%08X\n", unsigned(hr));
        return 1;
    }

    ID3D11Texture2D* atomicDepthTexture = nullptr;
    ID3D11UnorderedAccessView* atomicDepthView = nullptr;
    if (options.forwardSplat) {
        D3D11_TEXTURE2D_DESC atomicDesc = outputDesc;
        atomicDesc.Format = DXGI_FORMAT_R32_UINT;
        hr = device->CreateTexture2D(&atomicDesc, nullptr, &atomicDepthTexture);
        if (SUCCEEDED(hr))
            hr = device->CreateUnorderedAccessView(atomicDepthTexture, nullptr,
                &atomicDepthView);
        if (FAILED(hr)) {
            std::fprintf(stderr,
                "ERROR: failed to create forward atomic-depth texture 0x%08X\n",
                unsigned(hr));
            return 1;
        }
    }

    D3D11_BUFFER_DESC bufferDesc = {};
    bufferDesc.ByteWidth = static_cast<UINT>(constantsBytes.size());
    bufferDesc.Usage = D3D11_USAGE_DEFAULT;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA bufferData = {};
    bufferData.pSysMem = constantsBytes.data();
    ID3D11Buffer* constantBuffer = nullptr;
    hr = device->CreateBuffer(&bufferDesc, &bufferData, &constantBuffer);
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERROR: CreateBuffer failed 0x%08X\n", unsigned(hr));
        return 1;
    }

    D3D11_SAMPLER_DESC samplerDesc = {};
    samplerDesc.Filter = options.pointSampling
        ? D3D11_FILTER_MIN_MAG_MIP_POINT
        : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW
        = D3D11_TEXTURE_ADDRESS_CLAMP;
    ID3D11SamplerState* sampler = nullptr;
    hr = device->CreateSamplerState(&samplerDesc, &sampler);
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERROR: CreateSamplerState failed 0x%08X\n", unsigned(hr));
        return 1;
    }

    context->CSSetShader(shader, nullptr, 0);
    context->CSSetShaderResources(0, 8, inputViews);
    context->CSSetUnorderedAccessViews(0, 1, &outputView, nullptr);
    context->CSSetConstantBuffers(0, 1, &constantBuffer);
    context->CSSetSamplers(0, 1, &sampler);
    context->Dispatch((outputDesc.Width + 7) / 8, (outputDesc.Height + 7) / 8, 1);

    if (options.forwardSplat) {
        float targetPose[7] = {};
        float otherPose[7] = {};
        if (options.forwardSplatOtherEye) {
            float targetFov[4] = {};
            float otherFov[4] = {};
            if (!ReadManifestPose(options.captureFolder / "manifest.json",
                    "nativeTargetRenderPose", targetPose)
                || !ReadManifestPose(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderPose", otherPose)
                || !ReadManifestFloat4(options.captureFolder / "manifest.json",
                    "nativeTargetRenderFovRadians", targetFov)
                || !ReadManifestFloat4(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderFovRadians", otherFov)) {
                std::fprintf(stderr,
                    "ERROR: current stereo pose/FOV missing for forward splat\n");
                return 1;
            }
            // Transform current authoritative eye view space into current
            // missing-eye view space. Skyrim depth is in game units while XR
            // eye positions are metres.
            // The near-field gather is target -> current rendered eye.  Run it
            // before switching the same constants over to the source -> target
            // transform used by the forward world-geometry scatter below.
            BuildPoseDeltaMatrix(targetPose, otherPose,
                options.otherEyeTranslationScale, constants);
            for (int i = 0; i < 4; ++i) {
                constants[20 + i] = std::tan(targetFov[i]);
                constants[24 + i] = std::tan(otherFov[i]);
            }
            constants[34] = 0.0f;
            constants[35] = 0.0f;
            constants[38] = 0.0f; // same-time stereo reprojection needs no temporal MV
            constants[39] = 0.0f; // identify the same-time other-eye fill pass
        } else {
            // The captured matrix is target->source for backward gathering.
            // Forward scatter needs its exact inverse.
            DirectX::XMFLOAT4X4 backwardMatrix;
            std::memcpy(&backwardMatrix, constants, sizeof(backwardMatrix));
            DirectX::XMMATRIX forwardMatrix = DirectX::XMMatrixInverse(nullptr,
                DirectX::XMLoadFloat4x4(&backwardMatrix));
            DirectX::XMStoreFloat4x4(&backwardMatrix, forwardMatrix);
            std::memcpy(constants, &backwardMatrix, sizeof(backwardMatrix));
        }
        ID3D11ShaderResourceView* forwardInputs[9] = {
            options.forwardSplatOtherEye ? forwardInputViews[0] : inputViews[0],
            inputViews[1],
            options.forwardSplatOtherEye ? forwardInputViews[1] : inputViews[2],
            options.forwardSplatOtherEye ? forwardInputViews[2] : inputViews[2],
            inputViews[4],
            inputViews[5],
            inputViews[2],
            inputViews[0],
            options.forwardSplatOtherEye ? forwardInputViews[3] : nullptr
        };
        context->CSSetShaderResources(0, 9, forwardInputs);

        if (options.forwardSplatOtherEye) {
            BuildPoseDeltaMatrix(otherPose, targetPose,
                options.otherEyeTranslationScale, constants);
        }
        context->UpdateSubresource(constantBuffer, 0, nullptr,
            constantsBytes.data(), 0, 0);

        ID3D11UnorderedAccessView* forwardViews[2] = {
            outputView, atomicDepthView
        };
        context->CSSetUnorderedAccessViews(0, 2, forwardViews, nullptr);
        context->CSSetShader(forwardClearShader, nullptr, 0);
        context->Dispatch((outputDesc.Width + 7) / 8,
            (outputDesc.Height + 7) / 8, 1);
        context->CSSetShader(forwardDepthShader, nullptr, 0);
        context->Dispatch((outputDesc.Width + 7) / 8,
            (outputDesc.Height + 7) / 8, 1);
        context->CSSetShader(forwardColorShader, nullptr, 0);
        context->Dispatch((outputDesc.Width + 7) / 8,
            (outputDesc.Height + 7) / 8, 1);
        if (options.splatCrackFill) {
            context->CSSetShader(forwardCrackFillShader, nullptr, 0);
            context->Dispatch((outputDesc.Width + 7) / 8,
                (outputDesc.Height + 7) / 8, 1);
        }

        // The local-body identity path is now handled inside the primary warp.
        // Do not layer the old compensated same-eye and opposite-eye body
        // scatters over it; those passes are what produced the displaced copy
        // beside each hand.
        constexpr bool enableLegacyBodyRepair = true;
        if (options.forwardSplatOtherEye && enableLegacyBodyRepair) {
            float sourcePose[7] = {};
            float sourceFov[4] = {};
            float targetFov[4] = {};
            if (!ReadManifestPose(options.captureFolder / "manifest.json",
                    "sourcePose", sourcePose)
                || !ReadManifestFloat4(options.captureFolder / "manifest.json",
                    "sourceFovRadians", sourceFov)
                || !ReadManifestFloat4(options.captureFolder / "manifest.json",
                    "nativeTargetRenderFovRadians", targetFov)) {
                std::fprintf(stderr,
                    "ERROR: source/target pose or FOV missing for body scatter\n");
                return 1;
            }
            BuildPoseDeltaMatrix(sourcePose, targetPose,
                options.otherEyeTranslationScale, constants);
            for (int i = 0; i < 4; ++i) {
                constants[20 + i] = std::tan(targetFov[i]);
                constants[24 + i] = std::tan(sourceFov[i]);
            }
            constants[38] = 1.0f;
            context->UpdateSubresource(constantBuffer, 0, nullptr,
                constantsBytes.data(), 0, 0);
            constexpr bool enableSourceBodyRepair = false;
            if (enableSourceBodyRepair) {
                context->CSSetShader(forwardClearShader, nullptr, 0);
                context->Dispatch((outputDesc.Width + 7) / 8,
                    (outputDesc.Height + 7) / 8, 1);
                context->CSSetShader(forwardBodyDepthShader, nullptr, 0);
                context->Dispatch((outputDesc.Width + 7) / 8,
                    (outputDesc.Height + 7) / 8, 1);
                context->CSSetShader(forwardBodyColorShader, nullptr, 0);
                context->Dispatch((outputDesc.Width + 7) / 8,
                    (outputDesc.Height + 7) / 8, 1);
            }

            float otherFov[4] = {};
            if (!ReadManifestFloat4(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderFovRadians", otherFov)) {
                std::fprintf(stderr,
                    "ERROR: current-other FOV missing for body scatter\n");
                return 1;
            }
            BuildPoseDeltaMatrix(otherPose, targetPose,
                options.overrideBodyTranslationScale
                    ? options.bodyTranslationScale
                    : options.otherEyeTranslationScale,
                constants);
            for (int i = 0; i < 4; ++i) {
                constants[20 + i] = std::tan(targetFov[i]);
                constants[24 + i] = std::tan(otherFov[i]);
            }
            constants[38] = 0.0f;
            context->UpdateSubresource(constantBuffer, 0, nullptr,
                constantsBytes.data(), 0, 0);
            context->CSSetShader(forwardClearShader, nullptr, 0);
            context->Dispatch((outputDesc.Width + 7) / 8,
                (outputDesc.Height + 7) / 8, 1);
            context->CSSetShader(forwardCurrentBodyDepthShader, nullptr, 0);
            context->Dispatch((outputDesc.Width + 7) / 8,
                (outputDesc.Height + 7) / 8, 1);

            BuildPoseDeltaMatrix(targetPose, otherPose,
                options.overrideBodyTranslationScale
                    ? options.bodyTranslationScale
                    : options.otherEyeTranslationScale,
                constants);
            context->UpdateSubresource(constantBuffer, 0, nullptr,
                constantsBytes.data(), 0, 0);
            context->CSSetShader(forwardCurrentBodyResolveShader, nullptr, 0);
            context->Dispatch((outputDesc.Width + 7) / 8,
                (outputDesc.Height + 7) / 8, 1);
        }
    }

    D3D11_TEXTURE2D_DESC stagingDesc = outputDesc;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    hr = device->CreateTexture2D(&stagingDesc, nullptr, &staging);
    if (FAILED(hr))
        return 1;
    context->CopyResource(staging, outputTexture);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr))
        return 1;
    const uint32_t packedStride = outputDesc.Width * 4;
    std::vector<uint8_t> replay(static_cast<size_t>(packedStride) * outputDesc.Height);
    for (uint32_t y = 0; y < outputDesc.Height; ++y) {
        std::memcpy(replay.data() + static_cast<size_t>(y) * packedStride,
            static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
            packedStride);
    }
    context->Unmap(staging, 0);

    const fs::path outputPath = options.captureFolder / (options.tag + ".bmp");
    WriteBitmap(outputPath, replay.data(), outputDesc.Width, outputDesc.Height, packedStride);
    PrintComparison("offline replay vs captured GPU warp", replay, capturedWarp.pixels);

    std::vector<uint8_t> canonicalTarget(targetColor.pixels.size());
    const bool flipX = constants[36] > 0.5f;
    const bool flipY = constants[37] > 0.5f;
    for (uint32_t y = 0; y < outputDesc.Height; ++y) {
        const uint32_t sourceY = flipY ? outputDesc.Height - 1 - y : y;
        for (uint32_t x = 0; x < outputDesc.Width; ++x) {
            const uint32_t sourceX = flipX ? outputDesc.Width - 1 - x : x;
            std::memcpy(canonicalTarget.data() + (static_cast<size_t>(y) * outputDesc.Width + x) * 4,
                targetColor.pixels.data() + (static_cast<size_t>(sourceY) * outputDesc.Width + sourceX) * 4, 4);
        }
    }
    PrintComparison("offline replay vs native target", replay, canonicalTarget);
    PrintRGBRegionComparison("offline replay vs native target", replay,
        canonicalTarget, outputDesc.Width, outputDesc.Height,
        options.roiEnabled ? options.roi[0] : 0,
        options.roiEnabled ? options.roi[1] : 0,
        options.roiEnabled ? options.roi[2] : static_cast<int>(outputDesc.Width),
        options.roiEnabled ? options.roi[3] : static_cast<int>(outputDesc.Height));
    for (float depthLimit : {0.87f, 0.90f, 0.92f}) {
        PrintRGBDepthMaskedComparison("offline replay vs native target ROI",
            replay, canonicalTarget, sourceDepth, outputDesc.Width,
            outputDesc.Height,
            options.roiEnabled ? options.roi[0] : 0,
            options.roiEnabled ? options.roi[1] : 0,
            options.roiEnabled ? options.roi[2] : static_cast<int>(outputDesc.Width),
            options.roiEnabled ? options.roi[3] : static_cast<int>(outputDesc.Height),
            depthLimit);
        PrintRGBDepthMaskedComparison(
            "offline replay vs native target ROI native-depth",
            replay, canonicalTarget, targetDepthNative, outputDesc.Width,
            outputDesc.Height,
            options.roiEnabled ? options.roi[0] : 0,
            options.roiEnabled ? options.roi[1] : 0,
            options.roiEnabled ? options.roi[2] : static_cast<int>(outputDesc.Width),
            options.roiEnabled ? options.roi[3] : static_cast<int>(outputDesc.Height),
            depthLimit);
    }
    if (options.roiEnabled && sourceColor.pixels.size() == replay.size()) {
        auto skinLike = [](const uint8_t* pixel) {
            const int r = pixel[0], g = pixel[1], b = pixel[2];
            return r > 150 && g > 75 && r > g + 20 && g > b;
        };
        uint64_t nativeSkin = 0, missedSkin = 0, sourceSkinAtMiss = 0;
        uint64_t sourceNear87AtMiss = 0, sourceNear92AtMiss = 0;
        for (int y = options.roi[1]; y < options.roi[3]; ++y) {
            for (int x = options.roi[0]; x < options.roi[2]; ++x) {
                const size_t pixel = static_cast<size_t>(y) * outputDesc.Width + x;
                const uint8_t* nativePixel = canonicalTarget.data() + pixel * 4;
                if (!skinLike(nativePixel))
                    continue;
                ++nativeSkin;
                if (skinLike(replay.data() + pixel * 4))
                    continue;
                ++missedSkin;
                sourceSkinAtMiss += skinLike(sourceColor.pixels.data() + pixel * 4);
                float rawDepth = 1.0f;
                std::memcpy(&rawDepth, sourceDepth.pixels.data() + pixel * 4, 4);
                sourceNear87AtMiss += rawDepth < 0.87f;
                sourceNear92AtMiss += rawDepth < 0.92f;
            }
        }
        std::printf("skin diagnostic native=%llu missed=%llu, source-skin=%llu, source-depth<.87=%llu, <.92=%llu\n",
            static_cast<unsigned long long>(nativeSkin),
            static_cast<unsigned long long>(missedSkin),
            static_cast<unsigned long long>(sourceSkinAtMiss),
            static_cast<unsigned long long>(sourceNear87AtMiss),
            static_cast<unsigned long long>(sourceNear92AtMiss));
    }
    if (capturedWarp.pixels.size() == replay.size()) {
        double baselineError = 0.0;
        double filledError = 0.0;
        uint64_t changedPixels = 0;
        uint64_t improvedPixels = 0;
        for (size_t pixel = 0; pixel < replay.size() / 4; ++pixel) {
            bool changed = false;
            int baselinePixelError = 0;
            int filledPixelError = 0;
            for (size_t channel = 0; channel < 3; ++channel) {
                const size_t offset = pixel * 4 + channel;
                changed = changed || replay[offset] != capturedWarp.pixels[offset];
                baselinePixelError += std::abs(
                    static_cast<int>(capturedWarp.pixels[offset])
                    - canonicalTarget[offset]);
                filledPixelError += std::abs(static_cast<int>(replay[offset])
                    - canonicalTarget[offset]);
            }
            if (changed) {
                ++changedPixels;
                baselineError += baselinePixelError / 3.0;
                filledError += filledPixelError / 3.0;
                improvedPixels += filledPixelError < baselinePixelError;
            }
        }
        if (changedPixels) {
            std::printf("candidate changed=%llu pixels, selected RGB MAE %.3f -> %.3f, improved %.1f%%\n",
                static_cast<unsigned long long>(changedPixels),
                baselineError / changedPixels, filledError / changedPixels,
                100.0 * improvedPixels / changedPixels);
        }
    }

    std::vector<uint8_t> difference(replay.size(), 255);
    for (size_t pixel = 0; pixel < replay.size() / 4; ++pixel) {
        for (size_t channel = 0; channel < 3; ++channel) {
            const int delta = std::abs(static_cast<int>(replay[pixel * 4 + channel])
                - canonicalTarget[pixel * 4 + channel]);
            difference[pixel * 4 + channel] = static_cast<uint8_t>(std::min(255, delta * 4));
        }
    }
    WriteBitmap(options.captureFolder / (options.tag + "_error_x4.bmp"), difference.data(),
        outputDesc.Width, outputDesc.Height, packedStride);
    std::printf("Wrote %s and amplified target error image.\n", outputPath.string().c_str());

    Release(staging);
    Release(sampler);
    Release(constantBuffer);
    Release(atomicDepthView);
    Release(atomicDepthTexture);
    Release(outputView);
    Release(outputTexture);
    for (int i = 0; i < 8; ++i) {
        Release(inputViews[i]);
        Release(inputTextures[i]);
    }
    for (int i = 0; i < 4; ++i) {
        Release(forwardInputViews[i]);
        Release(forwardInputTextures[i]);
    }
    Release(forwardCrackFillShader);
    Release(forwardOldBodyDisocclusionShader);
    Release(forwardStableBodyRestoreShader);
    Release(forwardCurrentBodyResolveShader);
    Release(forwardCurrentBodyColorShader);
    Release(forwardCurrentBodyDepthShader);
    Release(forwardBodyColorShader);
    Release(forwardBodyDepthShader);
    Release(forwardNearGatherShader);
    Release(forwardColorShader);
    Release(forwardDepthShader);
    Release(forwardClearShader);
    Release(shader);
    Release(context);
    Release(device);
    return 0;
}
