#include "ASWProvider.h"

#include "../OpenOVR/Misc/xr_ext.h"
#include "../OpenOVR/Misc/Config.h"
#include "../OpenOVR/logging.h"

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

// Global instance — accessed from XrBackend for frame injection
ASWProvider* g_aswProvider = nullptr;

// ============================================================================
// Embedded HLSL compute shader for frame warping
// ============================================================================
static const char* s_warpShaderHLSL = R"(

Texture2D<float4> prevColor    : register(t0);
Texture2D<float2> motionVectors : register(t1);
Texture2D<float>  depthTex     : register(t2);
Texture2D<float4> targetColor  : register(t3);
Texture2D<float2> historyMotionVectors : register(t4);
Texture2D<float2> cameraMotionVectors : register(t5);
RWTexture2D<float4> output     : register(u0);
RWStructuredBuffer<uint> alignmentStats : register(u1);
RWTexture2D<float2> warpMotionOutput : register(u2);
RWTexture2D<float> warpedDepthOutput : register(u3);
SamplerState linearClamp       : register(s0);

cbuffer WarpParams : register(b0) {
    row_major float4x4 poseDeltaMatrix;   // transforms NEW view → OLD view (backward warp)
    float2 resolution;
    float nearZ, farZ;
	float targetFovTanLeft, targetFovTanRight, targetFovTanUp, targetFovTanDown;
	float sourceFovTanLeft, sourceFovTanRight, sourceFovTanUp, sourceFovTanDown;
    float depthScale;           // multiplier on linearized depth (parallax intensity)
    float edgeFadeWidth;        // depth-edge fade threshold (depth ratio units)
    float nearFadeDepth;        // parallax fades to 0 below this depth (game units); 0 = disabled
    float debugMode;            // 1=raw depth, 2=linear depth, 10=red temporal tint, 12=native target
    float2 depthResolution;     // depth grid size — may be smaller than resolution
                                // when an external render-scale mod is active
    float2 sourceFlip;          // x is reserved; y preserves reversed-V OpenVR bounds
    float2 targetFlip;          // target eye orientation for native disocclusion fallback
    float mvScale;              // extrapolate cached native MV by this many frame intervals
    float temporalMode;         // >0.5 when reconstructing previous same-eye history
    float guideFovTanLeft, guideFovTanRight, guideFovTanUp, guideFovTanDown;
    float2 guideFlip;           // current authoritative eye's MV texture orientation
    float guideReject;          // reject cross-eye guide when it differs too much from history
    float guideMode;            // >0.5 when current-other-eye MV guidance is bound
    float yawMvScale;           // steady thumbstick-yaw history extrapolation
    float yawMode;              // >0.5 selects history instead of cross-eye guidance
    float cameraMode;           // >0.5 uses exact RSS clip-to-clip camera motion
    float cameraMvAvailable;    // >0.5 when cameraMotionVectors is bound
    column_major float4x4 currentClipToClip;
    column_major float4x4 sourceClipToClip;
};

// Linearize the sampled depth value; the view-space Z sign is applied below.
float LinearizeDepth(float d, float zNear, float zFar) {
    float denom = zFar - d * (zFar - zNear);
    return (abs(denom) > 0.0001) ? (zNear * zFar / denom) : zFar;
}

float2 ProjectTargetRayToSource(float tanX, float tanY, float linearDepth) {
    float scaledDepth = max(linearDepth * depthScale, 0.001);
    float3 targetViewPos = float3(tanX * scaledDepth, tanY * scaledDepth, -scaledDepth);
    float3 sourceViewPos = mul(poseDeltaMatrix, float4(targetViewPos, 1.0)).xyz;
    if (sourceViewPos.z >= -0.001)
        return float2(-2.0, -2.0);

    float sourceTanX = sourceViewPos.x / -sourceViewPos.z;
    float sourceTanY = sourceViewPos.y / -sourceViewPos.z;
    return float2(
        (sourceTanX - sourceFovTanLeft) / (sourceFovTanRight - sourceFovTanLeft),
        (sourceTanY - sourceFovTanUp) / (sourceFovTanDown - sourceFovTanUp));
}

// This is the same reconstruction used by GenerateCameraMVs for DLSS/FSR.
// The RSS matrix includes Skyrim's virtual camera rotation, which is absent
// from the OpenXR head pose during right-thumbstick turns.
float2 ReprojectClipToClip(float2 currentCanonicalUV, float hardwareDepth,
    float2 currentFlip, float2 previousFlip, float4x4 clipMatrix) {
    float2 currentTextureUV = lerp(currentCanonicalUV,
        1.0 - currentCanonicalUV, currentFlip);
    float2 ndc = float2(currentTextureUV.x * 2.0 - 1.0,
        1.0 - currentTextureUV.y * 2.0);
    float4 previousClip = mul(clipMatrix, float4(ndc, hardwareDepth, 1.0));
    if (abs(previousClip.w) < 0.000001)
        return float2(-2.0, -2.0);
    float2 previousTextureUV = float2(
        previousClip.x / previousClip.w * 0.5 + 0.5,
        0.5 - previousClip.y / previousClip.w * 0.5);
    return lerp(previousTextureUV, 1.0 - previousTextureUV, previousFlip);
}

)"
R"(

[numthreads(8, 8, 1)]
void CSMain(uint3 tid : SV_DispatchThreadID,
    uint groupIndex : SV_GroupIndex, uint3 groupId : SV_GroupID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
	warpMotionOutput[tid.xy] = float2(0.0, 0.0);
	warpedDepthOutput[tid.xy] = 0.0;

    // Output pixel UV in the NEW (warped) view
    float2 uv = ((float2)tid.xy + 0.5) / resolution;

    // Target ray in tangent space. OpenXR's asymmetric eye FOVs can put the two
    // projection centers far apart, so target UV is not source UV even before
    // applying stereo translation.
    float tanX = lerp(targetFovTanLeft, targetFovTanRight, uv.x);
    float tanY = lerp(targetFovTanUp, targetFovTanDown, uv.y);
    float2 sourceRayUV;
    sourceRayUV.x = (tanX - sourceFovTanLeft) / (sourceFovTanRight - sourceFovTanLeft);
    sourceRayUV.y = (tanY - sourceFovTanUp) / (sourceFovTanDown - sourceFovTanUp);
    bool sourceRayOOB = any(sourceRayUV < 0.0) || any(sourceRayUV > 1.0);

    // 1. Read depth from the matching source-eye ray. Previously this sampled
    // target UV directly; on the current headset that was about 0.217 UV (790
    // pixels) away from the matching source ray, so parallax used another
    // object's depth. Depth may use a smaller grid under external render scale.
    float2 canonicalDepthUV = saturate(sourceRayUV);
    float2 depthUV = lerp(canonicalDepthUV, 1.0 - canonicalDepthUV, sourceFlip);
    int2 dmax = int2((int)depthResolution.x - 1, (int)depthResolution.y - 1);
    int2 dpix = clamp((int2)(depthUV * depthResolution), int2(0,0), dmax);
    float d = depthTex[dpix];
    float linearDepth = LinearizeDepth(d, nearZ, farZ);

    // AFW depth diagnostics. Mode 1 is the raw sampled depth with a monotonic
    // contrast curve. Captures from Skyrim's bridge establish that this texture
    // is standard-Z: nearby geometry is dark and distant geometry is bright.
    if (debugMode > 0.5 && debugMode < 1.5) {
        float rawViz = pow(saturate(d), 0.25);
        output[tid.xy] = float4(rawViz, rawViz, rawViz, 1.0);
        return;
    }
    if (debugMode > 1.5 && debugMode < 2.5) {
        float linearViz = log2(1.0 + max(linearDepth, 0.0)) / log2(1.0 + max(farZ, 1.0));
        output[tid.xy] = float4(linearViz, linearViz, linearViz, 1.0);
        return;
    }

    // 2. First projection estimate, then refine once using depth at the actual
    // source coordinate. Backward warping has target pixels but source depth;
    // one fixed-point iteration substantially improves sloped surfaces and
    // lets us reject jumps across foreground/background silhouettes.
    float2 firstParallaxUV = ProjectTargetRayToSource(tanX, tanY, linearDepth);
    bool firstProjectionOOB = any(firstParallaxUV < 0.0) || any(firstParallaxUV > 1.0);
    float2 firstDepthCanonicalUV = saturate(firstParallaxUV);
    float2 firstDepthUV = lerp(firstDepthCanonicalUV, 1.0 - firstDepthCanonicalUV, sourceFlip);
    int2 firstDPix = clamp((int2)(firstDepthUV * depthResolution), int2(0,0), dmax);
    float refinedDepth = LinearizeDepth(depthTex[firstDPix], nearZ, farZ);
    float2 parallaxUV = ProjectTargetRayToSource(tanX, tanY, refinedDepth);

	// Skyrim's kMOTION_VECTOR stores backward motion in UV space
	// (previousUV - currentUV), matching OCU's camera-MV generator. Add the
	// prior frame's vector to extrapolate its motion into the target frame.
	// Pose/depth reprojection remains the stable camera-motion base; the reduced
	// scale avoids applying all of the camera component twice.
    if (temporalMode > 0.5 && abs(mvScale) > 0.0001) {
        if (cameraMode > 0.5) {
            // Thumbstick yaw is an exact render-camera reprojection. The RSS
            // current -> previous matrix is authoritative here; adding a
            // historical game-MV residual can reintroduce the preceding camera
            // position and produce a second image during a continuous turn.
            float2 currentCameraPreviousUV = ReprojectClipToClip(
                uv, d, targetFlip, sourceFlip, currentClipToClip);
            bool currentCameraValid = all(currentCameraPreviousUV > -1.0)
                && all(currentCameraPreviousUV < 2.0);
            if (currentCameraValid) {
                parallaxUV = currentCameraPreviousUV;
            }
        } else {
			float selectedMvScale = mvScale;
            float2 historyCanonicalUV = saturate(parallaxUV);
            float2 mvCanonicalUV = historyCanonicalUV;
            if (guideMode > 0.5) {
                // The two eyes have strongly asymmetric projections. Convert the
                // missing eye's ray to tangent space before looking up the current
                // authoritative eye's vector; sampling at the same UV is incorrect.
                float missingTanX = lerp(sourceFovTanLeft, sourceFovTanRight,
                    historyCanonicalUV.x);
                float missingTanY = lerp(sourceFovTanUp, sourceFovTanDown,
                    historyCanonicalUV.y);
                mvCanonicalUV = float2(
                    (missingTanX - guideFovTanLeft) /
                        (guideFovTanRight - guideFovTanLeft),
                    (missingTanY - guideFovTanUp) /
                        (guideFovTanDown - guideFovTanUp));
            }
            bool guideOOB = any(mvCanonicalUV < 0.0) || any(mvCanonicalUV > 1.0);
            float2 mvTextureUV = lerp(saturate(mvCanonicalUV),
                1.0 - saturate(mvCanonicalUV),
                guideMode > 0.5 ? guideFlip : sourceFlip);
            int2 mvPix = clamp((int2)(mvTextureUV * resolution), int2(0,0),
                int2((int)resolution.x - 1, (int)resolution.y - 1));
            float2 mv = motionVectors[mvPix];
            if ((guideMode > 0.5 ? guideFlip.y : sourceFlip.y) > 0.5)
                mv.y = -mv.y;

			if (guideMode > 0.5 || yawMode > 0.5) {
				float2 historyTextureUV = lerp(historyCanonicalUV,
				    1.0 - historyCanonicalUV, sourceFlip);
				int2 historyPix = clamp((int2)(historyTextureUV * resolution),
				    int2(0,0), int2((int)resolution.x - 1, (int)resolution.y - 1));
				float2 historyMV = historyMotionVectors[historyPix];
				if (sourceFlip.y > 0.5)
					historyMV.y = -historyMV.y;
				if (yawMode > 0.5) {
					// Camera-first yaw: RSS/depth camera MV is authoritative for
					// rigid world geometry. The near first-person region retains
					// Skyrim's raw game MV so body/hands are not rotated as world.
					float2 cameraMV = float2(0.0, 0.0);
					if (cameraMvAvailable > 0.5) {
						cameraMV = cameraMotionVectors[historyPix];
						if (sourceFlip.y > 0.5)
							cameraMV.y = -cameraMV.y;
					}
					bool firstPerson = d < 0.87;
					mv = (cameraMvAvailable > 0.5 && !firstPerson)
					    ? cameraMV : historyMV;
					selectedMvScale *= yawMvScale;
				} else if (guideOOB || length(mv - historyMV) > guideReject) {
					mv = historyMV;
				}
			}
			parallaxUV += mv * selectedMvScale;
		}
    }

    // 3. Evaluate confidence where color will actually be sampled, rather than
    // at the unwarped target coordinate. This catches the torn silhouettes in
    // the previous build and routes them to the native target-eye fallback.
    float2 finalDepthCanonicalUV = saturate(parallaxUV);
    float2 finalDepthUV = lerp(finalDepthCanonicalUV, 1.0 - finalDepthCanonicalUV, sourceFlip);
    int2 finalDPix = clamp((int2)(finalDepthUV * depthResolution), int2(0,0), dmax);
    float finalDepth = LinearizeDepth(depthTex[finalDPix], nearZ, farZ);
    float minD = finalDepth, maxD = finalDepth;
    int2 offsets[4] = { int2(-1,0), int2(1,0), int2(0,-1), int2(0,1) };
    [unroll] for (int i = 0; i < 4; i++) {
        int2 np = clamp(finalDPix + offsets[i], int2(0,0), dmax);
        float nd = LinearizeDepth(depthTex[np], nearZ, farZ);
        minD = min(minD, nd);
        maxD = max(maxD, nd);
    }
    float depthRatio = maxD / max(minD, 0.001);
    float edgeFade = saturate(1.0 - (depthRatio - 1.0) / max(edgeFadeWidth, 0.001));
    float iterationRatio = max(linearDepth, max(refinedDepth, finalDepth)) /
        max(min(linearDepth, min(refinedDepth, finalDepth)), 0.001);
    float iterationConfidence = saturate(
        1.0 - (iterationRatio - 1.0) / max(edgeFadeWidth, 0.001));

    // 6. Near-field fade: zero parallax below nearFadeDepth, full at 2x (hands, close walls)
    float depthFade = (nearFadeDepth > 0.0) ? saturate((refinedDepth - nearFadeDepth) / nearFadeDepth) : 1.0;

    // 7. Warp confident pixels. Temporal AFW must not silently depend on the
    // native missing eye, so uncertain pixels fall back to the previous
    // same-eye image at its unwarped matching ray. Debug mode 12 explicitly
    // exposes the native current target as ground truth.
    float warpConfidence = edgeFade * iterationConfidence * depthFade;
    bool sourceOOB = any(parallaxUV < -0.01) || any(parallaxUV > 1.01);
    float2 sourceUV = saturate(parallaxUV);
    float2 colorUV = lerp(sourceUV, 1.0 - sourceUV, sourceFlip);
    float2 fallbackSourceUV = saturate(sourceRayUV);
    float2 fallbackColorUV = lerp(fallbackSourceUV, 1.0 - fallbackSourceUV, sourceFlip);
    float2 targetUV = lerp(uv, 1.0 - uv, targetFlip);
    float4 warpedColor = prevColor.SampleLevel(linearClamp, colorUV, 0);
    float4 temporalFallback = prevColor.SampleLevel(linearClamp, fallbackColorUV, 0);
    float4 nativeTargetColor = targetColor.SampleLevel(linearClamp, targetUV, 0);

    // Debug mode 15: compare an uninterrupted yaw sequence without copying full
    // frames back to the CPU. One sample from every 4x4 workgroup block is enough
    // to rank camera-warp strengths while keeping atomics and readback negligible.
    // Each error sum is mean absolute RGB, truncated to reject animated outliers;
    // slot 7 is the sample count. C++ reads it several frames later from a ring.
    if (debugMode > 14.5 && debugMode < 15.5 && cameraMode > 0.5
        && groupIndex == 0 && (groupId.x & 3) == 0 && (groupId.y & 3) == 0
        && uv.x > 0.12 && uv.x < 0.88 && uv.y > 0.12 && uv.y < 0.88) {
        const float cameraScales[7] = {
            0.50, 0.75, 0.90, 1.00, 1.10, 1.25, 1.50
        };
        [unroll] for (int scaleIndex = 0; scaleIndex < 7; ++scaleIndex) {
            float2 candidateUV = sourceRayUV
                + (parallaxUV - sourceRayUV) * cameraScales[scaleIndex];
            float2 candidateColorUV = lerp(saturate(candidateUV),
                1.0 - saturate(candidateUV), sourceFlip);
            float3 candidateColor = prevColor.SampleLevel(
                linearClamp, candidateColorUV, 0).rgb;
            float candidateError = min(dot(abs(candidateColor
                - nativeTargetColor.rgb), float3(1.0 / 3.0, 1.0 / 3.0,
                1.0 / 3.0)), 0.25);
            InterlockedAdd(alignmentStats[scaleIndex],
                (uint)round(candidateError * 4096.0));
        }
        InterlockedAdd(alignmentStats[7], 1);
    }
    if (sourceRayOOB || firstProjectionOOB || sourceOOB)
        warpConfidence = 0.0;
	float4 fallbackColor = temporalMode > 0.5 ? temporalFallback : nativeTargetColor;
	// Blending or switching to an unwarped history sample at a depth edge creates
	// a literal double exposure. In particular, the depth-ratio threshold used
	// above reaches zero abruptly when the background behind a silhouette becomes
	// sufficiently distant. Temporal AFW therefore keeps the reprojected sample
	// for every in-bounds pixel, regardless of depth-edge confidence. Confidence
	// remains a soft blend for the legacy/non-temporal path. True out-of-bounds
	// disocclusions retain the history fallback until a dedicated edge-fill pass
	// is added.
	bool temporalSampleValid = temporalMode > 0.5
	    && !sourceRayOOB && !firstProjectionOOB && !sourceOOB;
	float4 color = temporalSampleValid
	    ? warpedColor
	    : lerp(fallbackColor, warpedColor, warpConfidence);

	// The AFW DLSS history is shared with this eye's authoritative render. Its
	// immediately preceding input is therefore the native source frame sampled
	// by this warp. Emit current-output -> source UV motion directly. This carries
	// the same head, stick-turn, locomotion and object corrections as the color
	// warp instead of rebuilding an incomplete head-only field later.
	if (temporalMode > 0.5 && !sourceRayOOB && !firstProjectionOOB && !sourceOOB)
		warpMotionOutput[tid.xy] = parallaxUV - uv;
	warpedDepthOutput[tid.xy] = sourceOOB ? d : depthTex[finalDPix];

    if (debugMode > 11.5 && debugMode < 12.5)
        color = nativeTargetColor;
    if (debugMode > 12.5 && debugMode < 13.5)
        color = float4(saturate(abs(color.rgb - nativeTargetColor.rgb) * 4.0), 1.0);
    if (debugMode > 13.5 && debugMode < 14.5)
        color = uv.x < 0.5 ? color : nativeTargetColor;

    // Debug: tint only the reconstructed temporal eye red.
    if (temporalMode > 0.5 && debugMode > 9.5 && debugMode < 10.5) {
        color.rgb = float3(min(1.0, color.r * 1.5 + 0.1), color.g * 0.6, color.b * 0.6);
    }

    output[tid.xy] = color;
}
)";

// ============================================================================
// One-shot AFW diagnostic capture
// ============================================================================

namespace {

struct AFWTextureDumpHeader {
	char magic[8];             // "AFWTEX1"
	uint32_t version;
	uint32_t headerBytes;
	uint32_t width;
	uint32_t height;
	uint32_t dxgiFormat;
	uint32_t bytesPerPixel;
	uint32_t packedRowBytes;
};
static_assert(sizeof(AFWTextureDumpHeader) == 36);

uint32_t AFWBytesPerPixel(DXGI_FORMAT format)
{
	switch (format) {
	case DXGI_FORMAT_R8G8B8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
	case DXGI_FORMAT_R16G16_FLOAT:
	case DXGI_FORMAT_R32_FLOAT:
		return 4;
	default:
		return 0;
	}
}

bool WriteAFWBitmap(const std::filesystem::path& path, const uint8_t* rgba,
	uint32_t width, uint32_t height, uint32_t sourceStride)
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
	const int32_t topDownHeight = -static_cast<int32_t>(height);
	const uint16_t planes = 1;
	const uint16_t bitsPerPixel = 24;
	memcpy(header + 2, &fileBytes, sizeof(fileBytes));
	memcpy(header + 10, &pixelOffset, sizeof(pixelOffset));
	memcpy(header + 14, &dibBytes, sizeof(dibBytes));
	memcpy(header + 18, &signedWidth, sizeof(signedWidth));
	memcpy(header + 22, &topDownHeight, sizeof(topDownHeight));
	memcpy(header + 26, &planes, sizeof(planes));
	memcpy(header + 28, &bitsPerPixel, sizeof(bitsPerPixel));
	memcpy(header + 34, &imageBytes, sizeof(imageBytes));

	std::ofstream file(path, std::ios::binary);
	if (!file)
		return false;
	file.write(reinterpret_cast<const char*>(header), sizeof(header));
	std::vector<uint8_t> row(paddedRowBytes, 0);
	for (uint32_t y = 0; y < height; ++y) {
		const uint8_t* source = rgba + static_cast<size_t>(y) * sourceStride;
		for (uint32_t x = 0; x < width; ++x) {
			row[x * 3 + 0] = source[x * 4 + 2];
			row[x * 3 + 1] = source[x * 4 + 1];
			row[x * 3 + 2] = source[x * 4 + 0];
		}
		file.write(reinterpret_cast<const char*>(row.data()), paddedRowBytes);
	}
	return file.good();
}

bool SaveAFWTexture(ID3D11Device* device, ID3D11DeviceContext* context,
	ID3D11Texture2D* texture, const std::filesystem::path& folder,
	const char* stem, bool writeBitmap)
{
	if (!device || !context || !texture)
		return false;

	D3D11_TEXTURE2D_DESC sourceDesc = {};
	texture->GetDesc(&sourceDesc);
	const uint32_t bytesPerPixel = AFWBytesPerPixel(sourceDesc.Format);
	if (bytesPerPixel == 0 || sourceDesc.ArraySize != 1 || sourceDesc.MipLevels != 1
	    || sourceDesc.SampleDesc.Count != 1) {
		OOVR_LOGF("AFW CAPTURE: unsupported texture %s format=%u array=%u mips=%u samples=%u",
		    stem, static_cast<unsigned>(sourceDesc.Format), sourceDesc.ArraySize,
		    sourceDesc.MipLevels, sourceDesc.SampleDesc.Count);
		return false;
	}

	D3D11_TEXTURE2D_DESC stagingDesc = sourceDesc;
	stagingDesc.Usage = D3D11_USAGE_STAGING;
	stagingDesc.BindFlags = 0;
	stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	stagingDesc.MiscFlags = 0;
	ID3D11Texture2D* staging = nullptr;
	HRESULT hr = device->CreateTexture2D(&stagingDesc, nullptr, &staging);
	if (FAILED(hr) || !staging) {
		OOVR_LOGF("AFW CAPTURE: staging creation failed for %s hr=0x%08X",
		    stem, static_cast<unsigned>(hr));
		return false;
	}

	context->CopyResource(staging, texture);
	D3D11_MAPPED_SUBRESOURCE mapped = {};
	hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
	if (FAILED(hr)) {
		OOVR_LOGF("AFW CAPTURE: staging map failed for %s hr=0x%08X",
		    stem, static_cast<unsigned>(hr));
		staging->Release();
		return false;
	}

	AFWTextureDumpHeader header = {};
	memcpy(header.magic, "AFWTEX1", 7);
	header.version = 1;
	header.headerBytes = sizeof(header);
	header.width = sourceDesc.Width;
	header.height = sourceDesc.Height;
	header.dxgiFormat = static_cast<uint32_t>(sourceDesc.Format);
	header.bytesPerPixel = bytesPerPixel;
	header.packedRowBytes = sourceDesc.Width * bytesPerPixel;

	bool ok = true;
	std::ofstream raw(folder / (std::string(stem) + ".afwtex"), std::ios::binary);
	if (!raw) {
		ok = false;
	} else {
		raw.write(reinterpret_cast<const char*>(&header), sizeof(header));
		for (uint32_t y = 0; y < sourceDesc.Height; ++y) {
			const char* row = reinterpret_cast<const char*>(mapped.pData)
			    + static_cast<size_t>(y) * mapped.RowPitch;
			raw.write(row, header.packedRowBytes);
		}
		ok = raw.good();
	}

	if (writeBitmap && (sourceDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM
	    || sourceDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)) {
		ok = WriteAFWBitmap(folder / (std::string(stem) + ".bmp"),
		    static_cast<const uint8_t*>(mapped.pData), sourceDesc.Width,
		    sourceDesc.Height, mapped.RowPitch) && ok;
	}

	context->Unmap(staging, 0);
	staging->Release();
	return ok;
}

std::filesystem::path AFWCaptureRoot()
{
	char modulePath[MAX_PATH] = {};
	HMODULE module = nullptr;
	if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
	        | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	        reinterpret_cast<LPCSTR>(&g_aswProvider), &module)
	    && GetModuleFileNameA(module, modulePath, static_cast<DWORD>(std::size(modulePath))) > 0) {
		return std::filesystem::path(modulePath).parent_path() / "AFWCaptures";
	}
	return std::filesystem::current_path() / "AFWCaptures";
}

std::string AFWCaptureTimestamp()
{
	const auto now = std::chrono::system_clock::now();
	const std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
	std::tm local = {};
	localtime_s(&local, &nowTime);
	std::ostringstream value;
	value << std::put_time(&local, "%Y%m%d-%H%M%S");
	return value.str();
}

} // namespace

void ASWProvider::CaptureAFWDiagnostics(int sourceSlot, int sourceEye, int outputEye,
	int nativeTargetSlot, ID3D11DeviceContext* context,
	const XrPosef& targetPose, const XrFovf& targetFov,
	const WarpConstants& constants)
{
	if (m_afwCaptureComplete || !context || !m_device
	    || !oovr_global_configuration.ASWCaptureEnabled()
	    || sourceSlot < 0 || sourceSlot >= static_cast<int>(kCacheSlotCount)
	    || nativeTargetSlot < 0 || nativeTargetSlot >= static_cast<int>(kCacheSlotCount))
		return;

	constexpr uint64_t kCaptureWarmupNs = 10'000'000'000ull;
	constexpr uint64_t kSustainedMotionCaptureDelayNs = 250'000'000ull;
	const uint64_t nowNs = static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::nanoseconds>(
	        std::chrono::steady_clock::now().time_since_epoch()).count());
	if (m_afwCaptureEligibleAtNs == 0) {
		m_afwCaptureEligibleAtNs = nowNs + kCaptureWarmupNs;
		OOVR_LOG("AFW CAPTURE: gameplay resumed; warming up for 10 seconds before motion capture");
		return;
	}
	if (nowNs < m_afwCaptureEligibleAtNs)
		return;

	const float* matrix = constants.poseDeltaMatrix;
	const float rotationMagnitude = fabsf(matrix[1]) + fabsf(matrix[2])
	    + fabsf(matrix[4]) + fabsf(matrix[6]) + fabsf(matrix[8]) + fabsf(matrix[9]);
	const float translationMagnitude = fabsf(matrix[3]) + fabsf(matrix[7]) + fabsf(matrix[11]);
	const XrPosef& sourcePose = m_slotPose[sourceSlot][sourceEye];
	const XrPosef& nativeTargetPose = m_slotPose[nativeTargetSlot][outputEye];
	const float orientationDot = std::clamp(fabsf(
		sourcePose.orientation.x * nativeTargetPose.orientation.x
		+ sourcePose.orientation.y * nativeTargetPose.orientation.y
		+ sourcePose.orientation.z * nativeTargetPose.orientation.z
		+ sourcePose.orientation.w * nativeTargetPose.orientation.w), 0.0f, 1.0f);
	const float headRotationDelta = 2.0f * acosf(orientationDot);
	const float headDx = nativeTargetPose.position.x - sourcePose.position.x;
	const float headDy = nativeTargetPose.position.y - sourcePose.position.y;
	const float headDz = nativeTargetPose.position.z - sourcePose.position.z;
	const float headTranslationDelta = sqrtf(
		headDx * headDx + headDy * headDy + headDz * headDz);

	// Wait for deliberate headset motion rather than controller locomotion/yaw.
	// The same-eye source and native target are two AFW generations apart, so
	// these small thresholds reject normal tracking jitter while accepting a
	// slow lean or head turn. Requiring a short continuous interval avoids
	// consuming the one-shot bundle on the first barely-moving frame.
	const bool headMotion = headRotationDelta >= 0.004f
		|| headTranslationDelta >= 0.002f;
	if (!headMotion) {
		m_afwSustainedMotionEligibleAtNs = 0;
		return;
	}
	if (m_afwSustainedMotionEligibleAtNs == 0) {
		m_afwSustainedMotionEligibleAtNs = nowNs + kSustainedMotionCaptureDelayNs;
		OOVR_LOG("AFW CAPTURE: head motion detected; waiting 0.25 seconds for sustained motion");
		return;
	}
	if (nowNs < m_afwSustainedMotionEligibleAtNs)
		return;

	const std::filesystem::path folder = AFWCaptureRoot()
	    / ("Capture-" + AFWCaptureTimestamp() + "-eye" + std::to_string(outputEye));
	std::error_code error;
	std::filesystem::create_directories(folder, error);
	if (error) {
		OOVR_LOGF("AFW CAPTURE: failed to create %s: %s",
		    folder.string().c_str(), error.message().c_str());
		return;
	}

	// One deliberately synchronous capture per process. Readback can visibly hitch,
	// but it guarantees that every file belongs to the exact same dispatch.
	m_afwCaptureComplete = true;
	OOVR_LOGF("AFW CAPTURE: saving temporal eye %d sourceSlot=%d targetSlot=%d to %s",
	    outputEye, sourceSlot, nativeTargetSlot, folder.string().c_str());

	bool ok = true;
	ok = SaveAFWTexture(m_device, context, m_cachedColor[sourceSlot][sourceEye],
	    folder, "source_color", true) && ok;
	ok = SaveAFWTexture(m_device, context, m_cachedDepth[sourceSlot][sourceEye],
	    folder, "source_depth", false) && ok;
	if (m_slotHasMV[sourceSlot][sourceEye])
		ok = SaveAFWTexture(m_device, context, m_cachedMV[sourceSlot][sourceEye],
		    folder, "source_motion_vectors", false) && ok;

	ok = SaveAFWTexture(m_device, context, m_cachedColor[nativeTargetSlot][outputEye],
	    folder, "native_target_color", true) && ok;
	ok = SaveAFWTexture(m_device, context, m_cachedDepth[nativeTargetSlot][outputEye],
	    folder, "native_target_depth", false) && ok;
	if (m_slotHasMV[nativeTargetSlot][outputEye])
		ok = SaveAFWTexture(m_device, context, m_cachedMV[nativeTargetSlot][outputEye],
		    folder, "native_target_motion_vectors", false) && ok;

	// The real AFW reconstruction cannot use the missing eye's current-frame
	// buffers. It can, however, use the authoritative eye rendered in the same
	// generation. Capture those separately so offline replay can measure how well
	// cross-eye motion/depth guidance predicts the withheld target eye.
	const int currentOtherEye = 1 - outputEye;
	ok = SaveAFWTexture(m_device, context,
	    m_cachedColor[nativeTargetSlot][currentOtherEye],
	    folder, "current_other_eye_color", true) && ok;
	ok = SaveAFWTexture(m_device, context,
	    m_cachedDepth[nativeTargetSlot][currentOtherEye],
	    folder, "current_other_eye_depth", false) && ok;
	if (m_slotHasMV[nativeTargetSlot][currentOtherEye])
		ok = SaveAFWTexture(m_device, context,
		    m_cachedMV[nativeTargetSlot][currentOtherEye],
		    folder, "current_other_eye_motion_vectors", false) && ok;
	ok = SaveAFWTexture(m_device, context, m_warpedOutput[outputEye],
	    folder, "warped_output", true) && ok;

	{
		std::ofstream binary(folder / "warp_constants.bin", std::ios::binary);
		if (binary)
			binary.write(reinterpret_cast<const char*>(&constants), sizeof(constants));
		ok = binary.good() && ok;
	}
	{
		std::ofstream shader(folder / "warp_shader.hlsl", std::ios::binary);
		if (shader)
			shader.write(s_warpShaderHLSL, static_cast<std::streamsize>(strlen(s_warpShaderHLSL)));
		ok = shader.good() && ok;
	}

	std::ofstream manifest(folder / "manifest.json");
	if (manifest) {
		manifest << std::setprecision(10);
		auto pose = [&manifest](const XrPosef& p) {
			manifest << "{\"orientation\":[" << p.orientation.x << ',' << p.orientation.y << ','
			    << p.orientation.z << ',' << p.orientation.w << "],\"position\":["
			    << p.position.x << ',' << p.position.y << ',' << p.position.z << "]}";
		};
		auto fov = [&manifest](const XrFovf& f) {
			manifest << '[' << f.angleLeft << ',' << f.angleRight << ','
			    << f.angleUp << ',' << f.angleDown << ']';
		};
		manifest << "{\n  \"formatVersion\": 4,\n"
		    << "  \"captureWarmupSeconds\": 10,\n"
		    << "  \"captureTrigger\": \"sustainedHeadMotion\",\n"
		    << "  \"sustainedMotionDelaySeconds\": 0.25,\n"
		    << "  \"sourceSlot\": " << sourceSlot << ",\n"
		    << "  \"nativeTargetSlot\": " << nativeTargetSlot << ",\n"
		    << "  \"sourceEye\": " << sourceEye << ",\n"
		    << "  \"outputEye\": " << outputEye << ",\n"
		    << "  \"sourceDisplayTime\": " << m_slotDisplayTime[sourceSlot] << ",\n"
		    << "  \"nativeTargetDisplayTime\": " << m_slotDisplayTime[nativeTargetSlot] << ",\n"
		    << "  \"sourceHasMotionVectors\": "
		    << (m_slotHasMV[sourceSlot][sourceEye] ? "true" : "false") << ",\n"
		    << "  \"nativeTargetHasMotionVectors\": "
		    << (m_slotHasMV[nativeTargetSlot][outputEye] ? "true" : "false") << ",\n"
		    << "  \"currentOtherEye\": " << currentOtherEye << ",\n"
		    << "  \"currentOtherEyeHasMotionVectors\": "
		    << (m_slotHasMV[nativeTargetSlot][currentOtherEye] ? "true" : "false") << ",\n"
		    << "  \"sourceFlipV\": "
		    << (m_slotSourceFlipV[sourceSlot][sourceEye] ? "true" : "false") << ",\n"
		    << "  \"nativeTargetFlipV\": "
		    << (m_slotSourceFlipV[nativeTargetSlot][outputEye] ? "true" : "false") << ",\n"
		    << "  \"sourcePose\": ";
		pose(m_slotPose[sourceSlot][sourceEye]);
		manifest << ",\n  \"sourceFovRadians\": ";
		fov(m_slotFov[sourceSlot][sourceEye]);
		manifest << ",\n  \"nativeTargetRenderPose\": ";
		pose(m_slotPose[nativeTargetSlot][outputEye]);
		manifest << ",\n  \"nativeTargetRenderFovRadians\": ";
		fov(m_slotFov[nativeTargetSlot][outputEye]);
		manifest << ",\n  \"currentOtherEyeRenderPose\": ";
		pose(m_slotPose[nativeTargetSlot][currentOtherEye]);
		manifest << ",\n  \"currentOtherEyeRenderFovRadians\": ";
		fov(m_slotFov[nativeTargetSlot][currentOtherEye]);
		manifest << ",\n  \"warpTargetPose\": ";
		pose(targetPose);
		manifest << ",\n  \"warpTargetFovRadians\": ";
		fov(targetFov);
		manifest << ",\n  \"locomotionDeltaGameUnits\": [" << m_locoX << ',' << m_locoY << ',' << m_locoZ << "],\n"
		    << "  \"locomotionYawRadians\": " << m_locoYaw << ",\n"
		    << "  \"sourceGenerationYawRadians\": " << m_slotLocoYaw[sourceSlot] << ",\n"
		    << "  \"targetGenerationYawRadians\": " << m_slotLocoYaw[nativeTargetSlot] << ",\n"
		    << "  \"exactCameraMode\": " << (constants.cameraMode > 0.5f ? "true" : "false") << ",\n"
		    << "  \"sourceHasClipToClip\": "
		    << ((m_slotClipToClipMask[sourceSlot] & (1u << outputEye)) ? "true" : "false") << ",\n"
		    << "  \"nativeTargetHasClipToClip\": "
		    << ((m_slotClipToClipMask[nativeTargetSlot] & (1u << outputEye)) ? "true" : "false") << ",\n"
		    << "  \"warpSlotFraction\": " << m_slotFraction << ",\n"
		    << "  \"rotationMagnitudeDiagnostic\": " << rotationMagnitude << ",\n"
		    << "  \"translationMagnitudeGameUnits\": " << translationMagnitude << ",\n"
		    << "  \"headRotationDeltaRadians\": " << headRotationDelta << ",\n"
		    << "  \"headTranslationDeltaMeters\": " << headTranslationDelta << ",\n"
		    << "  \"constantsFile\": \"warp_constants.bin\",\n"
		    << "  \"shaderFile\": \"warp_shader.hlsl\"\n}\n";
		ok = manifest.good() && ok;
	} else {
		ok = false;
	}

	OOVR_LOGF("AFW CAPTURE: %s (%s)", ok ? "complete" : "completed with file errors",
	    folder.string().c_str());
}

// ============================================================================
// Quaternion math helpers
// ============================================================================

void ASWProvider::QuatInverse(const XrQuaternionf& q, XrQuaternionf& out)
{
	// For unit quaternions, inverse = conjugate
	out.x = -q.x;
	out.y = -q.y;
	out.z = -q.z;
	out.w = q.w;
}

void ASWProvider::QuatMultiply(const XrQuaternionf& a, const XrQuaternionf& b, XrQuaternionf& out)
{
	out.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
	out.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
	out.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
	out.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
}

void ASWProvider::QuatRotateVec(const XrQuaternionf& q, const XrVector3f& v, XrVector3f& out)
{
	// Rotate vector by quaternion: q * v * q^-1
	// Optimized formula: out = v + 2 * cross(q.xyz, cross(q.xyz, v) + q.w * v)
	float cx = q.y * v.z - q.z * v.y + q.w * v.x;
	float cy = q.z * v.x - q.x * v.z + q.w * v.y;
	float cz = q.x * v.y - q.y * v.x + q.w * v.z;
	out.x = v.x + 2.0f * (q.y * cz - q.z * cy);
	out.y = v.y + 2.0f * (q.z * cx - q.x * cz);
	out.z = v.z + 2.0f * (q.x * cy - q.y * cx);
}

void ASWProvider::BuildPoseDeltaMatrix(const XrPosef& oldPose, const XrPosef& newPose,
    float* m)
{
	// Build the 4x4 matrix that transforms view-space positions from oldPose to newPose.
	// This is: newView * inverse(oldView)
	// Which simplifies to: deltaRot applied to position, then deltaTranslation
	//
	// deltaRotation = inverse(newPose.orientation) * oldPose.orientation
	// (because view matrix inverts the pose: viewRot = inverse(poseRot))
	//
	// Actually: oldView = inverse(oldPose), newView = inverse(newPose)
	// poseDelta = newView * inverse(oldView) = inverse(newPose) * oldPose
	//
	// For the rotation part:
	//   deltaRot = conjugate(newOri) * oldOri
	// For the translation part:
	//   deltaPos in new view space = conjugate(newOri) * (oldPos - newPos)

	XrQuaternionf newOriInv;
	QuatInverse(newPose.orientation, newOriInv);

	// Rotation: conjugate(new) * old
	XrQuaternionf deltaRot;
	QuatMultiply(newOriInv, oldPose.orientation, deltaRot);

	// Translation: conjugate(new) * (oldPos - newPos)
	XrVector3f posDiff = {
		oldPose.position.x - newPose.position.x,
		oldPose.position.y - newPose.position.y,
		oldPose.position.z - newPose.position.z
	};
	XrVector3f deltaTrans;
	QuatRotateVec(newOriInv, posDiff, deltaTrans);

	// Convert quaternion to 3x3 rotation matrix (row-major)
	float qx = deltaRot.x, qy = deltaRot.y, qz = deltaRot.z, qw = deltaRot.w;
	float xx = qx * qx, yy = qy * qy, zz = qz * qz;
	float xy = qx * qy, xz = qx * qz, yz = qy * qz;
	float wx = qw * qx, wy = qw * qy, wz = qw * qz;

	// Row-major 4x4 matrix
	m[0]  = 1.0f - 2.0f * (yy + zz);  m[1]  = 2.0f * (xy - wz);          m[2]  = 2.0f * (xz + wy);          m[3]  = deltaTrans.x;
	m[4]  = 2.0f * (xy + wz);          m[5]  = 1.0f - 2.0f * (xx + zz);   m[6]  = 2.0f * (yz - wx);          m[7]  = deltaTrans.y;
	m[8]  = 2.0f * (xz - wy);          m[9]  = 2.0f * (yz + wx);          m[10] = 1.0f - 2.0f * (xx + yy);   m[11] = deltaTrans.z;
	m[12] = 0.0f;                       m[13] = 0.0f;                       m[14] = 0.0f;                       m[15] = 1.0f;
}

// ============================================================================
// Lifecycle
// ============================================================================

ASWProvider::~ASWProvider()
{
	Shutdown();
}

bool ASWProvider::Initialize(ID3D11Device* device, uint32_t eyeWidth, uint32_t eyeHeight)
{
	return Initialize(device, eyeWidth, eyeHeight, eyeWidth, eyeHeight);
}

bool ASWProvider::Initialize(ID3D11Device* device, uint32_t renderWidth,
    uint32_t renderHeight, uint32_t outputWidth, uint32_t outputHeight)
{
	if (m_ready) return true;
	if (!device || renderWidth == 0 || renderHeight == 0
	    || outputWidth == 0 || outputHeight == 0)
		return false;

	OOVR_LOGF("ASW: Initializing — render %ux%u, output %ux%u per eye",
	    renderWidth, renderHeight, outputWidth, outputHeight);

	m_eyeWidth = renderWidth;
	m_eyeHeight = renderHeight;
	m_outputWidth = outputWidth;
	m_outputHeight = outputHeight;
	m_device = device;
	m_device->AddRef(); // prevent device destruction while ASW holds a reference

	if (!CreateComputeShader(device)) {
		OOVR_LOG("ASW: Failed to create compute shader");
		Shutdown();
		return false;
	}

	if (!CreateStagingTextures(device)) {
		OOVR_LOG("ASW: Failed to create staging textures");
		Shutdown();
		return false;
	}

	if (!CreateOutputSwapchain(m_outputWidth * 2, m_outputHeight)) {
		OOVR_LOG("ASW: Failed to create output swapchain");
		Shutdown();
		return false;
	}

	if (m_eyeWidth == m_outputWidth && m_eyeHeight == m_outputHeight) {
		if (!CreateDepthSwapchain(m_outputWidth * 2, m_outputHeight)) {
			OOVR_LOG("ASW: Failed to create depth swapchain (non-fatal — depth layer disabled)");
			// Non-fatal: ASW works without depth, just no depth attachment for the runtime
		}
	} else {
		m_depthLayerValid = false;
		OOVR_LOG("ASW: Skipping XR depth layer because render and output resolutions differ");
	}

	m_ready = true;
	InvalidateCachedFrame();
	OOVR_LOGF("ASW: Initialized — render %ux%u, output %ux%u per eye, compute shader ready",
	    m_eyeWidth, m_eyeHeight, m_outputWidth, m_outputHeight);
	return true;
}

bool ASWProvider::CreateComputeShader(ID3D11Device* device)
{
	// Compile HLSL
	DWORD flags = D3DCOMPILE_PACK_MATRIX_ROW_MAJOR | D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
	flags |= D3DCOMPILE_SKIP_OPTIMIZATION | D3DCOMPILE_DEBUG;
#else
	flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif

	ID3DBlob* compiled = nullptr;
	ID3DBlob* errors = nullptr;
	HRESULT hr = D3DCompile(s_warpShaderHLSL, strlen(s_warpShaderHLSL),
	    "ASWWarp", nullptr, nullptr, "CSMain", "cs_5_0", flags, 0, &compiled, &errors);
	if (FAILED(hr)) {
		if (errors) {
			OOVR_LOGF("ASW: Shader compile error: %s", (char*)errors->GetBufferPointer());
			errors->Release();
		}
		return false;
	}
	if (errors) errors->Release();

	hr = device->CreateComputeShader(compiled->GetBufferPointer(),
	    compiled->GetBufferSize(), nullptr, &m_warpCS);
	compiled->Release();
	if (FAILED(hr)) {
		OOVR_LOGF("ASW: CreateComputeShader failed hr=0x%08x", (unsigned)hr);
		return false;
	}

	// Constant buffer
	D3D11_BUFFER_DESC cbDesc = {};
	cbDesc.ByteWidth = sizeof(WarpConstants);
	// Pad to 16-byte alignment (WarpConstants is already aligned)
	cbDesc.ByteWidth = (cbDesc.ByteWidth + 15) & ~15;
	cbDesc.Usage = D3D11_USAGE_DYNAMIC;
	cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	hr = device->CreateBuffer(&cbDesc, nullptr, &m_constantBuffer);
	if (FAILED(hr)) {
		OOVR_LOGF("ASW: CreateBuffer (CB) failed hr=0x%08x", (unsigned)hr);
		return false;
	}

	// Linear clamp sampler
	D3D11_SAMPLER_DESC sampDesc = {};
	sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	hr = device->CreateSamplerState(&sampDesc, &m_linearSampler);
	if (FAILED(hr)) {
		OOVR_LOGF("ASW: CreateSamplerState failed hr=0x%08x", (unsigned)hr);
		return false;
	}
	D3D11_BUFFER_DESC statsDesc = {};
	statsDesc.ByteWidth = kAlignmentStatCount * sizeof(uint32_t);
	statsDesc.Usage = D3D11_USAGE_DEFAULT;
	statsDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
	statsDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	statsDesc.StructureByteStride = sizeof(uint32_t);
	hr = device->CreateBuffer(&statsDesc, nullptr, &m_alignmentStats);
	if (FAILED(hr)) {
		OOVR_LOGF("AFW: CreateBuffer (alignment stats) failed hr=0x%08x", (unsigned)hr);
		return false;
	}

	D3D11_UNORDERED_ACCESS_VIEW_DESC statsUavDesc = {};
	statsUavDesc.Format = DXGI_FORMAT_UNKNOWN;
	statsUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	statsUavDesc.Buffer.NumElements = kAlignmentStatCount;
	hr = device->CreateUnorderedAccessView(m_alignmentStats, &statsUavDesc,
	    &m_alignmentStatsUAV);
	if (FAILED(hr)) {
		OOVR_LOGF("AFW: CreateUAV (alignment stats) failed hr=0x%08x", (unsigned)hr);
		return false;
	}

	D3D11_BUFFER_DESC readbackDesc = {};
	readbackDesc.ByteWidth = statsDesc.ByteWidth;
	readbackDesc.Usage = D3D11_USAGE_STAGING;
	readbackDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	for (uint32_t i = 0; i < kAlignmentReadbackCount; ++i) {
		hr = device->CreateBuffer(&readbackDesc, nullptr, &m_alignmentReadback[i]);
		if (FAILED(hr)) {
			OOVR_LOGF("AFW: CreateBuffer (alignment readback %u) failed hr=0x%08x",
			    i, (unsigned)hr);
			return false;
		}
	}

	OOVR_LOG("ASW: Compute shader compiled and ready");
	return true;
}

bool ASWProvider::CreateStagingTextures(ID3D11Device* device)
{
	for (uint32_t slot = 0; slot < kCacheSlotCount; ++slot) {
	for (int eye = 0; eye < 2; eye++) {
		// Cached color (RGBA)
		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = m_eyeWidth;
		desc.Height = m_eyeHeight;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_DEFAULT;

		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		HRESULT hr = device->CreateTexture2D(&desc, nullptr, &m_cachedColor[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("ASW: CreateTexture2D color[%u][%d] failed", slot, eye); return false; }

		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.Format = desc.Format;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels = 1;
		hr = device->CreateShaderResourceView(m_cachedColor[slot][eye], &srvDesc, &m_srvColor[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("ASW: CreateSRV color[%u][%d] failed", slot, eye); return false; }

		// Cached MV (R16G16_FLOAT)
		desc.Format = DXGI_FORMAT_R16G16_FLOAT;
		hr = device->CreateTexture2D(&desc, nullptr, &m_cachedMV[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("ASW: CreateTexture2D MV[%u][%d] failed", slot, eye); return false; }

		srvDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
		hr = device->CreateShaderResourceView(m_cachedMV[slot][eye], &srvDesc, &m_srvMV[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("ASW: CreateSRV MV[%u][%d] failed", slot, eye); return false; }

		// Camera-first MV generated internally from RSS clip-to-clip + depth.
		hr = device->CreateTexture2D(&desc, nullptr, &m_cachedCameraMV[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateTexture2D camera MV[%u][%d] failed", slot, eye); return false; }
		hr = device->CreateShaderResourceView(m_cachedCameraMV[slot][eye], &srvDesc,
		    &m_srvCameraMV[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateSRV camera MV[%u][%d] failed", slot, eye); return false; }

		// Cached depth (R32_FLOAT)
		desc.Format = DXGI_FORMAT_R32_FLOAT;
		hr = device->CreateTexture2D(&desc, nullptr, &m_cachedDepth[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("ASW: CreateTexture2D depth[%u][%d] failed", slot, eye); return false; }

		srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
		hr = device->CreateShaderResourceView(m_cachedDepth[slot][eye], &srvDesc, &m_srvDepth[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("ASW: CreateSRV depth[%u][%d] failed", slot, eye); return false; }

	}
	}

	for (int eye = 0; eye < 2; ++eye) {
		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = m_eyeWidth;
		desc.Height = m_eyeHeight;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
		HRESULT hr = device->CreateTexture2D(&desc, nullptr, &m_warpedOutput[eye]);
		if (FAILED(hr)) { OOVR_LOGF("ASW: CreateTexture2D output[%d] failed", eye); return false; }

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		hr = device->CreateUnorderedAccessView(m_warpedOutput[eye], &uavDesc, &m_uavOutput[eye]);
		if (FAILED(hr)) { OOVR_LOGF("ASW: CreateUAV output[%d] failed", eye); return false; }

		desc.Format = DXGI_FORMAT_R16G16_FLOAT;
		desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
		hr = device->CreateTexture2D(&desc, nullptr, &m_warpMotionOutput[eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateTexture2D warp MV[%d] failed", eye); return false; }
		uavDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
		hr = device->CreateUnorderedAccessView(m_warpMotionOutput[eye], &uavDesc, &m_uavWarpMotion[eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateUAV warp MV[%d] failed", eye); return false; }

		desc.Format = DXGI_FORMAT_R32_FLOAT;
		hr = device->CreateTexture2D(&desc, nullptr, &m_warpDepthOutput[eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateTexture2D warp depth[%d] failed", eye); return false; }
		uavDesc.Format = DXGI_FORMAT_R32_FLOAT;
		hr = device->CreateUnorderedAccessView(m_warpDepthOutput[eye], &uavDesc, &m_uavWarpDepth[eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateUAV warp depth[%d] failed", eye); return false; }
	}

	m_depthWidth = m_eyeWidth;
	m_depthHeight = m_eyeHeight;
	m_depthLayerValid = true;
	OOVR_LOG("ASW: Staging textures created (2 generations x 2 eyes + 2 outputs)");
	return true;
}

void ASWProvider::ReleaseStagingTextures()
{
	for (int i = 0; i < 2; i++) {
		if (m_uavWarpDepth[i]) { m_uavWarpDepth[i]->Release(); m_uavWarpDepth[i] = nullptr; }
		if (m_warpDepthOutput[i]) { m_warpDepthOutput[i]->Release(); m_warpDepthOutput[i] = nullptr; }
		if (m_uavWarpMotion[i]) { m_uavWarpMotion[i]->Release(); m_uavWarpMotion[i] = nullptr; }
		if (m_warpMotionOutput[i]) { m_warpMotionOutput[i]->Release(); m_warpMotionOutput[i] = nullptr; }
		if (m_uavOutput[i]) { m_uavOutput[i]->Release(); m_uavOutput[i] = nullptr; }
		if (m_warpedOutput[i]) { m_warpedOutput[i]->Release(); m_warpedOutput[i] = nullptr; }
	}
	for (uint32_t slot = 0; slot < kCacheSlotCount; ++slot) {
		for (int eye = 0; eye < 2; ++eye) {
			if (m_srvDepth[slot][eye]) { m_srvDepth[slot][eye]->Release(); m_srvDepth[slot][eye] = nullptr; }
			if (m_srvCameraMV[slot][eye]) { m_srvCameraMV[slot][eye]->Release(); m_srvCameraMV[slot][eye] = nullptr; }
			if (m_srvMV[slot][eye]) { m_srvMV[slot][eye]->Release(); m_srvMV[slot][eye] = nullptr; }
			if (m_srvColor[slot][eye]) { m_srvColor[slot][eye]->Release(); m_srvColor[slot][eye] = nullptr; }
			if (m_cachedDepth[slot][eye]) { m_cachedDepth[slot][eye]->Release(); m_cachedDepth[slot][eye] = nullptr; }
			if (m_cachedCameraMV[slot][eye]) { m_cachedCameraMV[slot][eye]->Release(); m_cachedCameraMV[slot][eye] = nullptr; }
			if (m_cachedMV[slot][eye]) { m_cachedMV[slot][eye]->Release(); m_cachedMV[slot][eye] = nullptr; }
			if (m_cachedColor[slot][eye]) { m_cachedColor[slot][eye]->Release(); m_cachedColor[slot][eye] = nullptr; }
		}
	}
}

// Adopt a new submitted-frame size (external render-scale mods upscale the
// game's frame to display res at submit). Recreates the staging textures and
// both XR swapchains at the new size. Depth is re-fitted afterwards by
// ResizeDepthCache if the game's depth target differs.
bool ASWProvider::ResizeColorPath(uint32_t eyeW, uint32_t eyeH)
{
	OOVR_LOGF("ASW: adaptive resize color path %ux%u -> %ux%u",
	    m_eyeWidth, m_eyeHeight, eyeW, eyeH);

	InvalidateCachedFrame();
	ReleaseStagingTextures();

	if (m_outputSwapchain != XR_NULL_HANDLE) {
		xrDestroySwapchain(m_outputSwapchain);
		m_outputSwapchain = {};
	}
	m_outputSwapchainImages.clear();
	if (m_depthSwapchain != XR_NULL_HANDLE) {
		xrDestroySwapchain(m_depthSwapchain);
		m_depthSwapchain = {};
	}
	m_depthSwapchainImages.clear();

	const bool outputFollowedRender = m_outputWidth == m_eyeWidth
	    && m_outputHeight == m_eyeHeight;
	m_eyeWidth = eyeW;
	m_eyeHeight = eyeH;
	if (outputFollowedRender) {
		m_outputWidth = eyeW;
		m_outputHeight = eyeH;
	}

	if (!CreateStagingTextures(m_device)) {
		OOVR_LOG("ASW: adaptive resize FAILED (staging) — disabling");
		m_ready = false;
		return false;
	}
	if (!CreateOutputSwapchain(m_outputWidth * 2, m_outputHeight)) {
		OOVR_LOG("ASW: adaptive resize FAILED (output swapchain) — disabling");
		m_ready = false;
		return false;
	}
	if (m_eyeWidth == m_outputWidth && m_eyeHeight == m_outputHeight) {
		if (!CreateDepthSwapchain(m_outputWidth * 2, m_outputHeight)) {
			// Depth layer is optional — keep going without it
			OOVR_LOG("ASW: adaptive resize: depth swapchain recreation failed (depth layer disabled)");
		}
	} else {
		m_depthLayerValid = false;
	}
	return true;
}

// Re-fit the depth staging cache to the game's depth target size (may be
// smaller than the eye size under external render scale — the warp shader
// samples depth by UV, so mixed sizes are fine).
bool ASWProvider::ResizeDepthCache(uint32_t w, uint32_t h)
{
	OOVR_LOGF("ASW: adaptive resize depth cache %ux%u -> %ux%u",
	    m_depthWidth, m_depthHeight, w, h);

	InvalidateCachedFrame();
	for (uint32_t slot = 0; slot < kCacheSlotCount; ++slot) {
	for (int eye = 0; eye < 2; ++eye) {
		if (m_srvDepth[slot][eye]) { m_srvDepth[slot][eye]->Release(); m_srvDepth[slot][eye] = nullptr; }
		if (m_cachedDepth[slot][eye]) { m_cachedDepth[slot][eye]->Release(); m_cachedDepth[slot][eye] = nullptr; }
	}
	}

	D3D11_TEXTURE2D_DESC desc = {};
	desc.Width = w;
	desc.Height = h;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.Format = DXGI_FORMAT_R32_FLOAT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

	for (uint32_t slot = 0; slot < kCacheSlotCount; ++slot) {
	for (int eye = 0; eye < 2; ++eye) {
		HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &m_cachedDepth[slot][eye]);
		if (FAILED(hr)) {
			OOVR_LOGF("ASW: depth cache resize FAILED (tex %u/%d)", slot, eye);
			return false;
		}
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.Format = desc.Format;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels = 1;
		hr = m_device->CreateShaderResourceView(m_cachedDepth[slot][eye], &srvDesc, &m_srvDepth[slot][eye]);
		if (FAILED(hr)) {
			OOVR_LOGF("ASW: depth cache resize FAILED (srv %u/%d)", slot, eye);
			return false;
		}
	}
	}
	m_depthWidth = w;
	m_depthHeight = h;
	return true;
}

bool ASWProvider::CreateOutputSwapchain(uint32_t width, uint32_t height)
{
	XrSwapchainCreateInfo ci = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
	ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT
	    | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
	ci.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
	ci.sampleCount = 1;
	ci.width = width;
	ci.height = height;
	ci.faceCount = 1;
	ci.arraySize = 1;
	ci.mipCount = 1;

	XrResult res = xrCreateSwapchain(xr_session.get(), &ci, &m_outputSwapchain);
	if (XR_FAILED(res)) {
		OOVR_LOGF("ASW: xrCreateSwapchain failed (%ux%u) result=%d", width, height, (int)res);
		return false;
	}

	// Enumerate images — cache first
	uint32_t imageCount = 0;
	OOVR_FAILED_XR_SOFT_ABORT(xrEnumerateSwapchainImages(m_outputSwapchain, 0, &imageCount, nullptr));
	if (imageCount == 0) {
		OOVR_LOG("ASW: Output swapchain has 0 images");
		xrDestroySwapchain(m_outputSwapchain);
		m_outputSwapchain = {};
		return false;
	}

	std::vector<XrSwapchainImageD3D11KHR> images(imageCount, { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR });
	OOVR_FAILED_XR_SOFT_ABORT(xrEnumerateSwapchainImages(m_outputSwapchain,
	    imageCount, &imageCount, (XrSwapchainImageBaseHeader*)images.data()));

	m_outputSwapchainImages.resize(imageCount);
	for (uint32_t i = 0; i < imageCount; i++)
		m_outputSwapchainImages[i] = images[i].texture;

	OOVR_LOGF("ASW: Output swapchain created %ux%u (%u images)", width, height, imageCount);
	return true;
}

XrRect2Di ASWProvider::GetOutputRect(int eye) const
{
	XrRect2Di rect = {};
	rect.offset.x = eye * (int32_t)m_outputWidth;
	rect.offset.y = 0;
	rect.extent.width = (int32_t)m_outputWidth;
	rect.extent.height = (int32_t)m_outputHeight;
	return rect;
}

bool ASWProvider::CreateDepthSwapchain(uint32_t width, uint32_t height)
{
	XrSwapchainCreateInfo ci = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
	ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
	ci.format = DXGI_FORMAT_R32_FLOAT;
	ci.sampleCount = 1;
	ci.width = width;
	ci.height = height;
	ci.faceCount = 1;
	ci.arraySize = 1;
	ci.mipCount = 1;

	XrResult res = xrCreateSwapchain(xr_session.get(), &ci, &m_depthSwapchain);
	if (XR_FAILED(res)) {
		OOVR_LOGF("ASW: xrCreateSwapchain (depth) failed (%ux%u) result=%d", width, height, (int)res);
		return false;
	}

	uint32_t imageCount = 0;
	OOVR_FAILED_XR_SOFT_ABORT(xrEnumerateSwapchainImages(m_depthSwapchain, 0, &imageCount, nullptr));
	if (imageCount == 0) {
		OOVR_LOG("ASW: Depth swapchain has 0 images");
		xrDestroySwapchain(m_depthSwapchain);
		m_depthSwapchain = {};
		return false;
	}

	std::vector<XrSwapchainImageD3D11KHR> images(imageCount, { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR });
	OOVR_FAILED_XR_SOFT_ABORT(xrEnumerateSwapchainImages(m_depthSwapchain,
	    imageCount, &imageCount, (XrSwapchainImageBaseHeader*)images.data()));

	m_depthSwapchainImages.resize(imageCount);
	for (uint32_t i = 0; i < imageCount; i++)
		m_depthSwapchainImages[i] = images[i].texture;

	OOVR_LOGF("ASW: Depth swapchain created %ux%u (%u images)", width, height, imageCount);
	return true;
}

// ============================================================================
// Per-frame operations
// ============================================================================

// SEH wrapper for CopySubresourceRegion — catches AV from TOCTOU race
// when bridge texture is freed between validation and copy.
// Must be a standalone function: __try/__except can't coexist with C++ destructors.
static bool SafeBridgeCopy(ID3D11DeviceContext* ctx,
    ID3D11Resource* dst, UINT dstSub, UINT dstX, UINT dstY, UINT dstZ,
    ID3D11Resource* src, UINT srcSub, const D3D11_BOX* srcBox) {
	__try {
		ctx->CopySubresourceRegion(dst, dstSub, dstX, dstY, dstZ, src, srcSub, srcBox);
		return true;
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
	    ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		return false;
	}
}

bool ASWProvider::CacheFrame(int eye, ID3D11DeviceContext* ctx,
    ID3D11Texture2D* colorTex, const D3D11_BOX* colorRegion,
    bool sourceFlipV,
    ID3D11Texture2D* mvTex, const D3D11_BOX* mvRegion,
    ID3D11Texture2D* cameraMVTex, const D3D11_BOX* cameraMVRegion,
    ID3D11Texture2D* depthTex, const D3D11_BOX* depthRegion,
    const XrPosef& eyePose, const XrFovf& eyeFov,
    float nearZ, float farZ)
{
	auto failGeneration = [this]() {
		m_cacheBuildEyeMask = 0;
		// The build slot normally contains the older generation. Once a failed
		// write starts, it can no longer be used as coherent temporal history.
		if (m_previousPublishedSlot == m_buildSlot)
			m_previousPublishedSlot = -1;
		return false;
	};

	if (!m_ready || eye < 0 || eye > 1)
		return failGeneration();

	// A left-eye submit begins a new generation in the slot not currently
	// published. The published slot remains readable until the right eye makes
	// the new generation complete.
	if (eye == 0) {
		m_buildSlot = (m_publishedSlot < 0) ? 0 : (1 - m_publishedSlot);
		if (m_previousPublishedSlot == m_buildSlot)
			m_previousPublishedSlot = -1;
		m_cacheBuildEyeMask = 0;
	} else if (m_cacheBuildEyeMask != 0x1) {
		// Never combine a right eye with a left eye from another generation.
		return failGeneration();
	}

	auto validRegion = [](const D3D11_BOX* region) {
		return region
		    && region->right > region->left
		    && region->bottom > region->top
		    && region->back > region->front;
	};
	if (!ctx || !colorTex || !depthTex
	    || !validRegion(colorRegion) || !validRegion(depthRegion)) {
		return failGeneration();
	}

	// ── Adaptive sizing ──
	// External render-scale mods (Community Shaders VR) upscale the submitted
	// frame to display res while the game's depth target stays at render res,
	// and both can change size mid-session ("relatch"). Follow the sources:
	// the color/output path adopts the submitted size, the depth cache adopts
	// the depth target size, and the warp shader samples depth by UV.
	if (colorRegion) {
		uint32_t cw = colorRegion->right - colorRegion->left;
		uint32_t ch = colorRegion->bottom - colorRegion->top;
		if (cw && ch && (cw != m_eyeWidth || ch != m_eyeHeight)) {
			if (eye != 0)
				return failGeneration(); // resize only on eye 0 so the pair stays consistent
			if (!ResizeColorPath(cw, ch))
				return failGeneration();
		}
	}
	if (depthRegion) {
		uint32_t dw = depthRegion->right - depthRegion->left;
		uint32_t dh = depthRegion->bottom - depthRegion->top;
		if (dw && dh && (dw != m_depthWidth || dh != m_depthHeight)) {
			if (eye != 0)
				return failGeneration();
			if (!ResizeDepthCache(dw, dh))
				return failGeneration();
		}
	}
	const int slot = m_buildSlot;
	if (!m_cachedColor[slot][eye] || !m_cachedDepth[slot][eye])
		return failGeneration();

	// The XR depth layer needs depth at the eye size; the parallax warp does not.
	m_depthLayerValid = (m_depthWidth == m_eyeWidth && m_depthHeight == m_eyeHeight
	    && m_eyeWidth == m_outputWidth && m_eyeHeight == m_outputHeight);

	// Copy color (game eye texture → cached)
	if (colorTex && colorRegion) {
		if (!SafeBridgeCopy(ctx, m_cachedColor[slot][eye], 0, 0, 0, 0,
		    colorTex, 0, colorRegion)) {
			OOVR_LOG("ASW: TOCTOU — color texture freed during copy");
			return failGeneration();
		}
	}

	// Cache Skyrim's native per-eye motion vectors when their grid matches the
	// submitted eye. Mixed-resolution MVs are left disabled for this first AFW
	// milestone; depth remains independently UV-scaled.
	m_slotHasMV[slot][eye] = false;
	if (mvTex && validRegion(mvRegion)
	    && (mvRegion->right - mvRegion->left) == m_eyeWidth
	    && (mvRegion->bottom - mvRegion->top) == m_eyeHeight) {
		if (!SafeBridgeCopy(ctx, m_cachedMV[slot][eye], 0, 0, 0, 0,
		        mvTex, 0, mvRegion)) {
			OOVR_LOG("ASW: TOCTOU — MV texture freed during copy");
			return failGeneration();
		}
		m_slotHasMV[slot][eye] = true;
	}

	// Preserve the camera-first field separately. AFW uses it only for yawing
	// world pixels; raw game MVs remain authoritative for first-person geometry
	// and for the already-working non-yaw path.
	m_slotHasCameraMV[slot][eye] = false;
	if (cameraMVTex && validRegion(cameraMVRegion)
	    && (cameraMVRegion->right - cameraMVRegion->left) == m_eyeWidth
	    && (cameraMVRegion->bottom - cameraMVRegion->top) == m_eyeHeight) {
		if (!SafeBridgeCopy(ctx, m_cachedCameraMV[slot][eye], 0, 0, 0, 0,
		        cameraMVTex, 0, cameraMVRegion)) {
			OOVR_LOG("AFW: camera MV texture became invalid during copy");
			return failGeneration();
		}
		m_slotHasCameraMV[slot][eye] = true;
	}

	// Copy depth (bridge depth → cached)
	if (depthTex && depthRegion) {
		if (!SafeBridgeCopy(ctx, m_cachedDepth[slot][eye], 0, 0, 0, 0,
		    depthTex, 0, depthRegion)) {
			OOVR_LOG("ASW: TOCTOU — depth texture freed during copy");
			return failGeneration();
		}
	}

	m_slotPose[slot][eye] = eyePose;
	m_slotFov[slot][eye] = eyeFov;
	m_slotSourceFlipV[slot][eye] = sourceFlipV;
	m_slotNear[slot] = nearZ;
	m_slotFar[slot] = farZ;

	m_cacheBuildEyeMask |= static_cast<uint8_t>(1u << eye);

	// Publish only a complete left+right pair from this generation, retaining
	// the formerly published pair as same-eye temporal history.
	if (eye == 1) {
		if (m_cacheBuildEyeMask != 0x3)
			return failGeneration();
		m_previousPublishedSlot = m_publishedSlot;
		m_publishedSlot = slot;
		m_buildSlot = 1 - slot;
		m_cacheBuildEyeMask = 0;
		static int s = 0;
		if (s++ < 6)
			OOVR_LOGF("AFW: generation published current=%d previous=%d MV=(%d,%d) cameraMV=(%d,%d) near=%.2f far=%.1f",
			    m_publishedSlot, m_previousPublishedSlot,
			    m_slotHasMV[slot][0] ? 1 : 0, m_slotHasMV[slot][1] ? 1 : 0,
			    m_slotHasCameraMV[slot][0] ? 1 : 0,
			    m_slotHasCameraMV[slot][1] ? 1 : 0,
			    nearZ, farZ);
	}
	return true;
}

void ASWProvider::SetClipToClipNoLoco(int eye, const float* matrix)
{
	if (eye < 0 || eye > 1 || m_buildSlot < 0
	    || m_buildSlot >= (int)kCacheSlotCount)
		return;
	const uint8_t eyeBit = static_cast<uint8_t>(1u << eye);
	// The compositor calls this once per eye per generation. Clear first so a
	// temporarily unavailable RSS matrix can never leave an older slot marked
	// valid after the two-entry cache ring wraps.
	m_slotClipToClipMask[m_buildSlot] &= static_cast<uint8_t>(~eyeBit);
	if (!matrix)
		return;
	memcpy(m_slotClipToClip[m_buildSlot][eye], matrix,
	    sizeof(m_slotClipToClip[m_buildSlot][eye]));
	m_slotClipToClipMask[m_buildSlot] |= eyeBit;
}

bool ASWProvider::WarpFrame(int eye, ID3D11DeviceContext* ctx,
    const XrPosef& newPose)
{
	if (eye < 0 || eye > 1 || m_publishedSlot < 0)
		return false;
	if (!WarpFrameFromSource(m_publishedSlot, eye, eye, ctx, newPose,
	        m_slotFov[m_publishedSlot][eye], false, m_publishedSlot))
		return false;
	m_preparedSourceSlot[eye] = m_publishedSlot;
	m_preparedTemporalAFW[eye] = false;
	m_preparedTargetPose[eye] = newPose;
	BuildPoseDeltaMatrix(newPose, m_slotPose[m_publishedSlot][eye],
	    m_preparedPoseDelta[eye]);
	return true;
}

bool ASWProvider::PrepareAlternateFrame(int sourceEye, ID3D11DeviceContext* ctx,
    const XrPosef targetPoses[2], const XrFovf targetFovs[2])
{
	if (!m_ready || m_publishedSlot < 0 || m_previousPublishedSlot < 0
	    || !ctx || !targetPoses || !targetFovs
	    || sourceEye < 0 || sourceEye > 1 || m_paused)
		return false;

	const int partnerEye = 1 - sourceEye;
	// The selected eye is current and authoritative. Run it through the identity
	// path to canonicalize reversed-V OpenVR bounds.
	if (!WarpFrameFromSource(m_publishedSlot, sourceEye, sourceEye, ctx,
	        targetPoses[sourceEye], targetFovs[sourceEye], false,
	        m_publishedSlot))
		return false;

	// Reconstruct the missing partner from its OWN previous frame. The current
	// native partner remains available at t3 for validation debug modes only.
	if (!WarpFrameFromSource(m_previousPublishedSlot, partnerEye, partnerEye, ctx,
	        targetPoses[partnerEye], targetFovs[partnerEye], true,
	        m_publishedSlot))
		return false;

	m_preparedSourceSlot[sourceEye] = m_publishedSlot;
	m_preparedSourceSlot[partnerEye] = m_previousPublishedSlot;
	m_preparedTemporalAFW[sourceEye] = false;
	m_preparedTemporalAFW[partnerEye] = true;
	for (int eye = 0; eye < 2; ++eye) {
		m_preparedTargetPose[eye] = targetPoses[eye];
		BuildPoseDeltaMatrix(targetPoses[eye],
		    m_slotPose[m_preparedSourceSlot[eye]][eye],
		    m_preparedPoseDelta[eye]);
	}

	return true;
}

bool ASWProvider::WarpFrameFromSource(int sourceSlot, int sourceEye, int outputEye,
    ID3D11DeviceContext* ctx, const XrPosef& targetPose,
    const XrFovf& targetFov, bool temporalAFW, int nativeTargetSlot)
{
	if (!m_ready || !ctx || sourceSlot < 0 || sourceSlot >= (int)kCacheSlotCount
	    || sourceEye < 0 || sourceEye > 1 || outputEye < 0 || outputEye > 1)
		return false;

	const bool validTargetSlot = nativeTargetSlot >= 0
	    && nativeTargetSlot < (int)kCacheSlotCount;
	const float sourceYaw = temporalAFW ? m_slotLocoYaw[sourceSlot] : 0.0f;
	const bool yawActive = temporalAFW && validTargetSlot
	    && (m_turnStickActive
	        || m_slotTurnStickActive[nativeTargetSlot]
	        || m_slotTurnStickActive[sourceSlot]
	        || fabsf(m_locoYaw) >= 0.0005f
	        || fabsf(sourceYaw) >= 0.0005f);

	// Build pose delta matrix
	WarpConstants cb = {};
	// Backward warping: matrix transforms NEW view → OLD view
	// so we can find where each output pixel maps to in the cached frame
	BuildPoseDeltaMatrix(targetPose, m_slotPose[sourceSlot][sourceEye], cb.poseDeltaMatrix);

	// AFW motion fields already describe current -> previous motion. Start from
	// identity so camera-first or raw game MVs are the sole temporal displacement.
	if (temporalAFW) {
		for (int r = 0; r < 4; r++)
			for (int c = 0; c < 4; c++)
				cb.poseDeltaMatrix[r * 4 + c] = (r == c) ? 1.0f : 0.0f;
	} else {
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 3; c++)
				cb.poseDeltaMatrix[r * 4 + c] = (r == c) ? 1.0f : 0.0f;
	}

	// Sample the unscaled cross-eye baseline periodically while testing AFW.
	// A correct target-to-source transform stays almost entirely on X in eye
	// space even as the headset turns; a growing Z component identifies a pose
	// convention/rotation error rather than a depth-buffer problem.
	if (temporalAFW) {
		static uint32_t s_afwPoseDiagCounter = 0;
		static uint32_t s_afwPoseDiagLogs = 0;
		if ((s_afwPoseDiagCounter++ % 90) == 0 && s_afwPoseDiagLogs++ < 20) {
			OOVR_LOGF("AFW: temporal eye=%d historySlot=%d currentSlot=%d delta xyz=(%.6f, %.6f, %.6f) m",
			    outputEye, sourceSlot, m_publishedSlot,
			    cb.poseDeltaMatrix[3], cb.poseDeltaMatrix[7], cb.poseDeltaMatrix[11]);
		}
	}

	// Legacy injected ASW retains its actor-yaw matrix. Temporal AFW uses the
	// per-pixel RSS/depth camera MV and must not apply a second global rotation.
	float rotS = !temporalAFW
	    ? oovr_global_configuration.ASWRotationScale()
	    : 0.0f;
	if (rotS != 0.0f && m_locoYaw != 0.0f) {
		float theta = m_locoYaw * rotS;
		float c = cosf(theta), s = sinf(theta);
		cb.poseDeltaMatrix[0] = c;
		cb.poseDeltaMatrix[2] = s;
		cb.poseDeltaMatrix[8] = -s;
		cb.poseDeltaMatrix[10] = c;
	}

	// Scale translation part by master strength × translation scale.
	// HMD pose delta is meters; shader view space is game units → ×72 (matches nearFadeDepth conversion).
	// Negated: field-tested — positive scale displaced the warp further along travel direction.
	if (!oovr_global_configuration.AFWEnabled()) {
		float master = oovr_global_configuration.ASWWarpStrength();
		float transS = master * oovr_global_configuration.ASWTranslationScale() * 72.0f;
		transS = (transS < 0.0f) ? 0.0f : transS;
		cb.poseDeltaMatrix[3] *= -transS;
		cb.poseDeltaMatrix[7] *= -transS;
		cb.poseDeltaMatrix[11] *= -transS;
	} else {
		// AFW pose deltas are in metres while Skyrim depth is in game units.
		float transS = oovr_global_configuration.AFWTranslationScale() * 72.0f;
		transS = (transS < 0.0f) ? 0.0f : transS;
		cb.poseDeltaMatrix[3] *= transS;
		cb.poseDeltaMatrix[7] *= transS;
		cb.poseDeltaMatrix[11] *= transS;
	}

	// Stick locomotion correction: shift by the warp's position within the game frame
	// (slot fraction) × the per-frame view-space camera delta. Game units, matches linearDepth.
	// Negated: field-tested — positive sign doubled the travel-direction displacement.
	float locoS = (!temporalAFW && !oovr_global_configuration.AFWEnabled())
	    ? m_slotFraction * oovr_global_configuration.ASWLocoScale()
	    : 0.0f;
	if (locoS != 0.0f && (m_locoX != 0.0f || m_locoY != 0.0f || m_locoZ != 0.0f)) {
		cb.poseDeltaMatrix[3] -= m_locoX * locoS;
		cb.poseDeltaMatrix[7] -= m_locoY * locoS;
		cb.poseDeltaMatrix[11] -= m_locoZ * locoS;
	}

	cb.resolution[0] = (float)m_eyeWidth;
	cb.resolution[1] = (float)m_eyeHeight;
	cb.nearZ = m_slotNear[sourceSlot];
	cb.farZ = m_slotFar[sourceSlot];
	cb.targetFovTanLeft = tanf(targetFov.angleLeft);
	cb.targetFovTanRight = tanf(targetFov.angleRight);
	cb.targetFovTanUp = tanf(targetFov.angleUp);
	cb.targetFovTanDown = tanf(targetFov.angleDown);
	cb.sourceFovTanLeft = tanf(m_slotFov[sourceSlot][sourceEye].angleLeft);
	cb.sourceFovTanRight = tanf(m_slotFov[sourceSlot][sourceEye].angleRight);
	cb.sourceFovTanUp = tanf(m_slotFov[sourceSlot][sourceEye].angleUp);
	cb.sourceFovTanDown = tanf(m_slotFov[sourceSlot][sourceEye].angleDown);
	float ds = oovr_global_configuration.ASWDepthScale();
	cb.depthScale = (ds < 0.0f) ? 0.0f : ds;
	cb.edgeFadeWidth = oovr_global_configuration.ASWEdgeFadeWidth();
	cb.nearFadeDepth = oovr_global_configuration.ASWNearFadeDepth() * 72.0f; // meters → game units
	cb.debugMode = (float)oovr_global_configuration.ASWDebugMode();
	cb.depthResolution[0] = (float)(m_depthWidth ? m_depthWidth : m_eyeWidth);
	cb.depthResolution[1] = (float)(m_depthHeight ? m_depthHeight : m_eyeHeight);
	cb.sourceFlip[0] = 0.0f;
	cb.sourceFlip[1] = m_slotSourceFlipV[sourceSlot][sourceEye] ? 1.0f : 0.0f;
	cb.targetFlip[0] = 0.0f;
	cb.targetFlip[1] = (nativeTargetSlot >= 0
	    && m_slotSourceFlipV[nativeTargetSlot][outputEye]) ? 1.0f : 0.0f;
	const int guideEye = 1 - outputEye;
	const bool sourceHasMV = temporalAFW
	    && m_slotHasMV[sourceSlot][sourceEye];
	const bool sourceHasCameraMV = temporalAFW
	    && m_slotHasCameraMV[sourceSlot][sourceEye];
	const bool guideAvailable = sourceHasMV
	    && nativeTargetSlot >= 0
	    && nativeTargetSlot < (int)kCacheSlotCount
	    && m_slotHasMV[nativeTargetSlot][guideEye];
	cb.mvScale = (sourceHasMV || sourceHasCameraMV)
	    ? oovr_global_configuration.AFWMotionVectorScale()
	    : 0.0f;
	cb.cameraMvAvailable = sourceHasCameraMV ? 1.0f : 0.0f;
	cb.temporalMode = temporalAFW ? 1.0f : 0.0f;
	if (guideAvailable) {
		const XrFovf& guideFov = m_slotFov[nativeTargetSlot][guideEye];
		cb.guideFovTanLeft = tanf(guideFov.angleLeft);
		cb.guideFovTanRight = tanf(guideFov.angleRight);
		cb.guideFovTanUp = tanf(guideFov.angleUp);
		cb.guideFovTanDown = tanf(guideFov.angleDown);
		cb.guideFlip[1] = m_slotSourceFlipV[nativeTargetSlot][guideEye] ? 1.0f : 0.0f;
		cb.guideReject = oovr_global_configuration.AFWGuideReject();
		cb.guideMode = 1.0f;
	}

	// Thumbstick rotation changes Skyrim's virtual render camera without changing
	// the OpenXR head pose. yawMode selects the cached RSS/depth camera field for
	// world pixels and raw game MVs for the near first-person region.
	if (temporalAFW && validTargetSlot) {
		const bool predictableYaw = fabsf(m_locoYaw) >= 0.0005f
		    && fabsf(sourceYaw) >= 0.0005f
		    && m_locoYaw * sourceYaw > 0.0f;
		float yawRatio = predictableYaw ? fabsf(m_locoYaw / sourceYaw) : 1.0f;
		yawRatio = std::clamp(yawRatio, 0.85f, 1.15f);
		cb.yawMvScale = yawRatio
		    * oovr_global_configuration.AFWYawMotionVectorScale();

		cb.yawMode = yawActive ? 1.0f : 0.0f;
		static uint32_t s_cameraYawLogs = 0;
		if (yawActive && s_cameraYawLogs++ < 16) {
			OOVR_LOGF("AFW: camera-first yaw eye=%d available=%d stick=(%d,%d) currentSlot=%d sourceSlot=%d yaw=(%.6f,%.6f) mvScale=%.3f",
			    outputEye,
			    sourceHasCameraMV ? 1 : 0,
			    m_slotTurnStickActive[nativeTargetSlot] ? 1 : 0,
			    m_slotTurnStickActive[sourceSlot] ? 1 : 0,
			    nativeTargetSlot, sourceSlot, m_locoYaw, sourceYaw,
			    cb.mvScale * cb.yawMvScale);
		}
	}

	// Update constant buffer
	D3D11_MAPPED_SUBRESOURCE mapped;
	HRESULT hr = ctx->Map(m_constantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
	if (FAILED(hr)) return false;
	memcpy(mapped.pData, &cb, sizeof(cb));
	ctx->Unmap(m_constantBuffer, 0);

	const bool collectAlignment = temporalAFW && cb.cameraMode > 0.5f
	    && cb.debugMode > 14.5f && cb.debugMode < 15.5f
	    && m_alignmentStats && m_alignmentStatsUAV
	    && m_alignmentReadback[m_alignmentReadbackIndex];
	bool queueAlignmentReadback = collectAlignment;
	if (collectAlignment
	    && m_alignmentReadbackValid[m_alignmentReadbackIndex]) {
		D3D11_MAPPED_SUBRESOURCE statsMapped = {};
		HRESULT statsHr = ctx->Map(
		    m_alignmentReadback[m_alignmentReadbackIndex], 0,
		    D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &statsMapped);
		if (SUCCEEDED(statsHr)) {
			const uint32_t* stats = static_cast<const uint32_t*>(statsMapped.pData);
			const uint32_t samples = stats[7];
			if (samples > 0) {
				float errors[7] = {};
				int best = 0;
				for (int i = 0; i < 7; ++i) {
					errors[i] = static_cast<float>(stats[i]) * 255.0f
					    / (4096.0f * static_cast<float>(samples));
					if (errors[i] < errors[best])
						best = i;
				}
				static constexpr float kCameraScales[7] = {
					0.50f, 0.75f, 0.90f, 1.00f, 1.10f, 1.25f, 1.50f
				};
				static uint32_t s_alignmentLogs = 0;
				if (s_alignmentLogs++ < 1200) {
					OOVR_LOGF("AFW ALIGN eye=%d yaw=(%.6f,%.6f) samples=%u "
					    "err=[%.3f %.3f %.3f %.3f %.3f %.3f %.3f] best=%.2f",
					    m_alignmentReadbackEye[m_alignmentReadbackIndex],
					    m_alignmentReadbackYaw[m_alignmentReadbackIndex],
					    m_alignmentReadbackSourceYaw[m_alignmentReadbackIndex],
					    samples, errors[0], errors[1], errors[2], errors[3],
					    errors[4], errors[5], errors[6], kCameraScales[best]);
				}
			}
			ctx->Unmap(m_alignmentReadback[m_alignmentReadbackIndex], 0);
			m_alignmentReadbackValid[m_alignmentReadbackIndex] = false;
		} else {
			// Do not wait for the GPU or overwrite an unread result. Missing one
			// diagnostic sample is preferable to perturbing the turn cadence.
			queueAlignmentReadback = false;
		}
	}
	if (collectAlignment) {
		const UINT zeros[4] = {};
		ctx->ClearUnorderedAccessViewUint(m_alignmentStatsUAV, zeros);
	}

	// Dispatch compute shader
	ctx->CSSetShader(m_warpCS, nullptr, 0);
	ID3D11ShaderResourceView* mvSRV = cb.mvScale != 0.0f
	    ? (guideAvailable
	        ? m_srvMV[nativeTargetSlot][guideEye]
	        : m_srvMV[sourceSlot][sourceEye])
	    : nullptr;
	ID3D11ShaderResourceView* historyMvSRV = (guideAvailable || cb.yawMode > 0.5f
	    || cb.cameraMode > 0.5f)
	    ? m_srvMV[sourceSlot][sourceEye] : nullptr;
	ID3D11ShaderResourceView* nativeTargetSRV =
	    (nativeTargetSlot >= 0 && nativeTargetSlot < (int)kCacheSlotCount)
	    ? m_srvColor[nativeTargetSlot][outputEye] : nullptr;
	ID3D11ShaderResourceView* srvs[] = {
		m_srvColor[sourceSlot][sourceEye], mvSRV,
		m_srvDepth[sourceSlot][sourceEye], nativeTargetSRV,
		historyMvSRV,
		sourceHasCameraMV ? m_srvCameraMV[sourceSlot][sourceEye] : nullptr
	};
	ctx->CSSetShaderResources(0, 6, srvs);
	ID3D11UnorderedAccessView* uavs[] = {
		m_uavOutput[outputEye],
		collectAlignment ? m_alignmentStatsUAV : nullptr,
		m_uavWarpMotion[outputEye],
		m_uavWarpDepth[outputEye]
	};
	ctx->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
	ctx->CSSetConstantBuffers(0, 1, &m_constantBuffer);
	ctx->CSSetSamplers(0, 1, &m_linearSampler);

	uint32_t groupsX = (m_eyeWidth + 7) / 8;
	uint32_t groupsY = (m_eyeHeight + 7) / 8;
	ctx->Dispatch(groupsX, groupsY, 1);

	// Unbind to avoid hazards
	ID3D11ShaderResourceView* nullSRVs[6] = {};
	ID3D11UnorderedAccessView* nullUAVs[4] = {};
	ctx->CSSetShaderResources(0, 6, nullSRVs);
	ctx->CSSetUnorderedAccessViews(0, 4, nullUAVs, nullptr);
	ctx->CSSetShader(nullptr, nullptr, 0);

	if (queueAlignmentReadback) {
		ctx->CopyResource(m_alignmentReadback[m_alignmentReadbackIndex],
		    m_alignmentStats);
		m_alignmentReadbackValid[m_alignmentReadbackIndex] = true;
		m_alignmentReadbackEye[m_alignmentReadbackIndex] = outputEye;
		m_alignmentReadbackYaw[m_alignmentReadbackIndex] = m_locoYaw;
		m_alignmentReadbackSourceYaw[m_alignmentReadbackIndex] =
		    m_slotLocoYaw[sourceSlot];
		m_alignmentReadbackIndex =
		    (m_alignmentReadbackIndex + 1) % kAlignmentReadbackCount;
	}

	if (temporalAFW) {
		CaptureAFWDiagnostics(sourceSlot, sourceEye, outputEye, nativeTargetSlot,
		    ctx, targetPose, targetFov, cb);
	}

	return true;
}

bool ASWProvider::SubmitWarpedOutput(ID3D11DeviceContext* ctx, bool submitDepth)
{
	if (!m_ready || m_publishedSlot < 0) return false;

	// Acquire output swapchain
	XrSwapchainImageAcquireInfo acquireInfo = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
	uint32_t idx = 0;
	XrResult res = xrAcquireSwapchainImage(m_outputSwapchain, &acquireInfo, &idx);
	if (XR_FAILED(res)) {
		static int s = 0;
		if (s++ < 5) OOVR_LOGF("ASW: Output acquire failed result=%d", (int)res);
		return false;
	}

	XrSwapchainImageWaitInfo waitInfo = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
	waitInfo.timeout = XR_INFINITE_DURATION; // our own swapchain — runtime always returns images
	res = xrWaitSwapchainImage(m_outputSwapchain, &waitInfo);
	if (XR_FAILED(res)) {
		// Wait failed on our own swapchain — something is seriously wrong.
		// Do NOT release: spec says release after failed wait is XR_ERROR_CALL_ORDER_INVALID.
		// Image stays acquired — swapchain is now stuck. Disable ASW for this session.
		OOVR_LOGF("ASW: Output wait FAILED result=%d — disabling ASW (swapchain stuck)", (int)res);
		m_ready = false;
		return false;
	}

	// Copy both warped eyes into stereo-combined swapchain (use acquired index!)
	if (idx >= m_outputSwapchainImages.size()) {
		static int s = 0;
		if (s++ < 5) OOVR_LOGF("ASW: Acquired idx %u out of range (have %zu)", idx, m_outputSwapchainImages.size());
		XrSwapchainImageReleaseInfo rel = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
		xrReleaseSwapchainImage(m_outputSwapchain, &rel);
		return false;
	}
	ID3D11Texture2D* target = m_outputSwapchainImages[idx];
	if (m_warpUpscaleCallback) {
		ID3D11Texture2D* upscaled[2] = {};
		bool upscaleOk = true;
		for (int eye = 0; eye < 2; ++eye) {
			const int slot = m_preparedSourceSlot[eye] >= 0
			    ? m_preparedSourceSlot[eye] : m_publishedSlot;
			WarpUpscaleParams params = {};
			params.eye = eye;
			params.ctx = ctx;
			params.warpedColor = m_warpedOutput[eye];
			params.cachedDepth = m_preparedTemporalAFW[eye]
			    ? m_warpDepthOutput[eye] : m_cachedDepth[slot][eye];
			params.renderW = m_eyeWidth;
			params.renderH = m_eyeHeight;
			params.outputW = m_outputWidth;
			params.outputH = m_outputHeight;
			params.nearZ = m_slotNear[slot];
			params.farZ = m_slotFar[slot];
			params.cachedPose = m_slotPose[slot][eye];
			params.warpPose = m_preparedTargetPose[eye];
			params.cachedFov = m_slotFov[slot][eye];
			memcpy(params.poseDeltaMatrix, m_preparedPoseDelta[eye],
			    sizeof(params.poseDeltaMatrix));
			params.sourceJitterX = m_slotJitter[slot][eye][0];
			params.sourceJitterY = m_slotJitter[slot][eye][1];
			params.temporalAFW = m_preparedTemporalAFW[eye];
			if (!m_warpUpscaleCallback(params, &upscaled[eye]) || !upscaled[eye]) {
				upscaleOk = false;
				break;
			}
		}
		if (!upscaleOk) {
			static int s_upscaleFailures = 0;
			if (s_upscaleFailures++ < 8)
				OOVR_LOG("AFW: warp upscale callback failed; falling back to native stereo");
			XrSwapchainImageReleaseInfo rel = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
			xrReleaseSwapchainImage(m_outputSwapchain, &rel);
			return false;
		}
		ctx->CopySubresourceRegion(target, 0,
		    0, 0, 0, upscaled[0], 0, nullptr);
		ctx->CopySubresourceRegion(target, 0,
		    m_outputWidth, 0, 0, upscaled[1], 0, nullptr);
	} else {
		// Native-resolution path: copy both render-resolution warp results directly.
		ctx->CopySubresourceRegion(target, 0,
		    0, 0, 0, m_warpedOutput[0], 0, nullptr);
		ctx->CopySubresourceRegion(target, 0,
		    m_outputWidth, 0, 0, m_warpedOutput[1], 0, nullptr);
	}

	// No manual Flush() — xrReleaseSwapchainImage handles GPU synchronization
	XrSwapchainImageReleaseInfo relInfo = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
	xrReleaseSwapchainImage(m_outputSwapchain, &relInfo);

	// Submit depth swapchain (if available). Skipped when the depth cache runs
	// at a different resolution than the eye (external render scale) — the
	// swapchain copy needs matching sizes and stale depth is worse than none.
	if (submitDepth && m_depthSwapchain != XR_NULL_HANDLE && DepthLayerValid()) {
		XrSwapchainImageAcquireInfo depthAcquire = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
		uint32_t depthIdx = 0;
		XrResult depthRes = xrAcquireSwapchainImage(m_depthSwapchain, &depthAcquire, &depthIdx);
		if (XR_SUCCEEDED(depthRes)) {
			XrSwapchainImageWaitInfo depthWait = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
			depthWait.timeout = XR_INFINITE_DURATION;
			depthRes = xrWaitSwapchainImage(m_depthSwapchain, &depthWait);
			if (XR_SUCCEEDED(depthRes)) {
				if (depthIdx < m_depthSwapchainImages.size()) {
					ID3D11Texture2D* depthTarget = m_depthSwapchainImages[depthIdx];
					D3D11_BOX depthBox = {};
					depthBox.right = m_eyeWidth;
					depthBox.bottom = m_eyeHeight;
					depthBox.front = 0;
					depthBox.back = 1;
					ctx->CopySubresourceRegion(depthTarget, 0,
					    0, 0, 0, m_cachedDepth[m_publishedSlot][0], 0, &depthBox);
					ctx->CopySubresourceRegion(depthTarget, 0,
					    m_eyeWidth, 0, 0, m_cachedDepth[m_publishedSlot][1], 0, &depthBox);
				}
				XrSwapchainImageReleaseInfo depthRel = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
				xrReleaseSwapchainImage(m_depthSwapchain, &depthRel);
			} else {
				// Wait failed — don't release (spec violation). Depth swapchain stuck but non-fatal.
				OOVR_LOGF("ASW: Depth wait failed result=%d — depth layer disabled", (int)depthRes);
			}
		}
	}

	static int s = 0;
	if (s++ < 3)
		OOVR_LOG("ASW: Warped output submitted to swapchain");

	return true;
}

// ============================================================================
// Shutdown
// ============================================================================

void ASWProvider::Shutdown()
{
	m_ready = false;
	InvalidateCachedFrame();

	if (m_depthSwapchain != XR_NULL_HANDLE) {
		xrDestroySwapchain(m_depthSwapchain);
		m_depthSwapchain = {};
	}
	m_depthSwapchainImages.clear();

	if (m_outputSwapchain != XR_NULL_HANDLE) {
		xrDestroySwapchain(m_outputSwapchain);
		m_outputSwapchain = {};
	}
	m_outputSwapchainImages.clear();

	ReleaseStagingTextures();

	for (uint32_t i = 0; i < kAlignmentReadbackCount; ++i) {
		if (m_alignmentReadback[i]) {
			m_alignmentReadback[i]->Release();
			m_alignmentReadback[i] = nullptr;
		}
		m_alignmentReadbackValid[i] = false;
	}
	m_alignmentReadbackIndex = 0;
	if (m_alignmentStatsUAV) {
		m_alignmentStatsUAV->Release();
		m_alignmentStatsUAV = nullptr;
	}
	if (m_alignmentStats) {
		m_alignmentStats->Release();
		m_alignmentStats = nullptr;
	}
	if (m_linearSampler) { m_linearSampler->Release(); m_linearSampler = nullptr; }
	if (m_constantBuffer) { m_constantBuffer->Release(); m_constantBuffer = nullptr; }
	if (m_warpCS) { m_warpCS->Release(); m_warpCS = nullptr; }
	if (m_device) { m_device->Release(); m_device = nullptr; }

	m_eyeWidth = 0;
	m_eyeHeight = 0;
	m_outputWidth = 0;
	m_outputHeight = 0;
	m_warpUpscaleCallback = nullptr;
	OOVR_LOG("ASW: Shutdown");
}
