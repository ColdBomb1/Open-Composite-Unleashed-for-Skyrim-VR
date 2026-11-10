#include "ASWProvider.h"
#include "AFWCaptureBudget.h"
#include "AFWHandTrailCapture.h"
#include "AFWProjectionDepth.h"
#include "AFWCurrentEyeCopy.h"
#include "ASWPoseCorrection.h"
#include "../OpenOVR/Compositor/AFWRuntimeProfile.h"
#include "../OpenOVR/Compositor/AFWPerformanceCompare.h"

#include "../OpenOVR/Misc/xr_ext.h"
#include "../OpenOVR/Misc/Config.h"
#include "../OpenOVR/logging.h"

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#ifndef _DEBUG
#include "AFWPrecompiledShaders.h"
#endif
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

// Shared only so an opted-in edge sample can follow the world through UI.
// No marker: no texture allocation/copy or recurring filesystem checks.
static afw_hand_trail::Capture& AFWStageCapture() {
	static afw_hand_trail::Capture capture;
	return capture;
}

bool ASWProvider::CompositeCurrentUI(ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* ui,bool measure)
{
	auto& capture=AFWStageCapture();
	const bool edge=capture.Active()&&capture.FullEye();
	const unsigned eye=capture.Eye();
	if(edge) {
		const D3D11_BOX rect{eye*m_eyeWidth,0,0,(eye+1)*m_eyeWidth,m_eyeHeight,1};
		capture.Texture(ctx,"current-ui",ui,&rect);
		capture.Texture(ctx,"rendered-eye-output",m_pendingIdentityColorEye==int(eye^1)
		    ?ColorTexture(m_publishedSlot,eye^1):m_warpedOutput[eye^1]);
	}
	const auto samples=m_uiComposer.timingSamples;
	ID3D11ShaderResourceView* initial[2]{};
	const int fusedEye=m_pendingIdentityColorEye;
	if(fusedEye>=0){
		if(m_publishedSlot<0 || !m_worldSnapshot[m_publishedSlot][fusedEye])return false;
		initial[fusedEye]=ColorView(m_publishedSlot,fusedEye);
	}
	const bool ok=m_uiComposer.Apply(ctx,ui,m_warpedOutput,m_srvWarpedOutput,m_eyeWidth,m_eyeHeight,measure,true,initial);
	if(ok)m_pendingIdentityColorEye=-1;
	static uint32_t worldUILogs=0,lastWorldPhase=UINT32_MAX;static int lastFused=-2;
	const uint32_t worldPhase=afw_runtime::repairBenchmarkPhase.load();
	if(ok && (++worldUILogs<=4 || worldUILogs%600==0 || lastWorldPhase!=worldPhase || (lastFused>=0)!=(fusedEye>=0)))
		OOVR_LOGF("AFW WorldUI V92 phase=%u fused=%u eye=%d",worldPhase,unsigned(fusedEye>=0),fusedEye);
	lastWorldPhase=worldPhase;lastFused=fusedEye;
	static uint32_t directUILogs=0;
	if(ok && (++directUILogs<=2 || directUILogs%600==0))
		OOVR_LOGF("AFW UI V71 direct=%d scratchCopies=%d",m_uiComposer.LastDirect()?1:0,m_uiComposer.LastDirect()?0:2);
	if(edge) {
		if(ok) {
			capture.Texture(ctx,"after-ui",m_warpedOutput[eye]);
			const uint32_t complete=1;capture.Bytes("ui-complete",&complete,sizeof(complete));
			capture.End(ctx);
		} else capture.Abort("UI composition failed",ctx);
	}
	if(m_uiComposer.timingSamples!=samples && m_uiComposer.timingSamples%20u==0)
		OOVR_LOGF("AFW UI layer v29: GPU composition samples=%u meanMs=%.4f",m_uiComposer.timingSamples,
		    m_uiComposer.compositeMs/m_uiComposer.timingSamples);
	return ok;
}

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
Texture2D<float4> currentOtherEyeColor : register(t6);
Texture2D<float> currentOtherEyeDepth : register(t7);
Texture2D<uint> historyPlayerMask : register(t8);
Texture2D<uint> otherPlayerMask : register(t9);
Texture2D<uint> nativeHandsMask : register(t10);
Texture2D<float> nativeHandsDepth : register(t11);
Texture2D<float2> nativeHandsMotion : register(t12);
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
    float cameraMvAvailable;    // 0: absent; 1: camera only; 2: camera AND game history MV
    column_major float4x4 currentClipToClip;
    column_major float4x4 sourceClipToClip;
    row_major float4x4 targetToOtherMatrix;
    row_major float4x4 otherToTargetMatrix;
    float otherFovTanLeft, otherFovTanRight, otherFovTanUp, otherFovTanDown;
    float2 otherFlip;
    float stereoMode;
    float stereoNearThreshold;
    float historyPlayerMaskAvailable;
    float otherPlayerMaskAvailable;
    float2 playerMaskPadding;
};

bool IsHistoryPlayer(float2 canonicalUV) {
    if (historyPlayerMaskAvailable < 0.5
        || any(canonicalUV < 0.0) || any(canonicalUV >= 1.0))
        return false;
    float2 textureUV = lerp(canonicalUV, 1.0 - canonicalUV, sourceFlip);
    int2 pixel = clamp((int2)(textureUV * depthResolution), int2(0,0),
        int2(depthResolution) - 1);
    return historyPlayerMask[pixel] != 0;
}

// A mask labels its own source texel, not a ray in the other eye. The
// dedicated body pass projects that labeled texel together with its depth.
bool IsOtherPlayer(int2 depthPixel) {
    return otherPlayerMaskAvailable > 0.5 && otherPlayerMask[depthPixel] != 0;
}

// Exact coverage removes original hand texels from BOTH world-history taps
// and the bilinear footprint. It never treats the other eye's UV as this eye.
int NativeHistoryBorder() {
    // Native-history v68 aliases guideFovTanUp to a source-color guard band.
    // The older game-projection mode (-1), legacy paths and depth stay intact.
    float inset=guideMode<-1.5?guideFovTanUp:0;
    return int(clamp(inset,0,min(resolution.x,resolution.y)/4));
}

// V93 guards both reprojected color sources. The native eye, depth and UI
// retain their full extent. Legacy captures/modes keep their original policy.
int NativeCurrentColorBorder() {
    return guideMode<-2.5?NativeHistoryBorder():0;
}
float NativeColorConfidence(float2 textureUV) {
    float2 distance=min(textureUV,1-textureUV)*resolution;
    float edge=min(distance.x,distance.y)-float(NativeHistoryBorder())-.5;
    return smoothstep(0,max(guideFovTanDown,1),edge);
}

bool SampleHandFreeHistory(float2 canonicalUV, out float4 color, float minimumDepth) {
    color=0;
    if(any(canonicalUV<0)||any(canonicalUV>=1))return false;
    float2 p=lerp(canonicalUV,1-canonicalUV,sourceFlip)*resolution-.5;
    int2 base=(int2)floor(p);float2 f=frac(p);float weight=0;
    int inset=NativeHistoryBorder();
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);
        if(any(q<inset)||any(q>=int2(resolution)-inset)||historyPlayerMask[q]!=0)continue;
        // A spatial fill may approximate missing background, but must not
        // resurrect a nearer foreground surface rejected by current depth.
        // Filter individual taps, including a fractional silhouette footprint.
        if(minimumDepth>=0){
            float z=depthTex[q];
            if(!isfinite(z)||z<minimumDepth||z>1||!all(isfinite(prevColor[q])))continue;
        }
        float w=(x?f.x:1-f.x)*(y?f.y:1-f.y);
        color+=prevColor[q]*w;weight+=w;
    }
    if(weight<.0001)return false;color/=weight;color.a=1;return true;
}

// Linearize the sampled depth value; the view-space Z sign is applied below.
float LinearizeDepth(float d, float zNear, float zFar) {
    float denom = zFar - d * (zFar - zNear);
    return (abs(denom) > 0.0001) ? (zNear * zFar / denom) : zFar;
}

// v10: current retained scene depth supplies the target surface. Pull its
// background from the PREVIOUS SAME EYE using the actual current->previous
// render-camera matrix (head + thumbstick + locomotion), not another eye's MV
// at a merely matching ray. Exact native hands are still composed last.
// Alpha is internal ownership: one = validated history, zero = genuine gap.
bool ProjectNativeHistory(float2 uv, float d, out float2 historyUV, out float expectedDepth) {
    historyUV=uv;expectedDepth=2;
    if(!isfinite(d)||d<0||d>1)return false;
    float4 clip=mul(currentClipToClip,float4(uv.x*2-1,1-uv.y*2,d,1));
    if(!all(isfinite(clip))||clip.w<=.000001)return false;
    if(d==1){
        // Clear depth labels sky, not geometry at the finite far plane. The
        // clip-space depth of an infinite ray is A=far/(far-near). This cancels
        // camera translation and preserves rotation even when yaw moves the
        // finite far plane several ulps away from one at the viewport edge.
        // Native history aliases the unused guide fields when guideMode<0.
        // These coefficients come from the actual current/previous game VPs;
        // the XR near/far defaults need not describe the submitted game depth.
        float a=guideMode<-.5?guideFovTanLeft:farZ/(farZ-nearZ);
        float previousA=guideMode<-.5?guideFovTanRight:a;
        float4 ray=mul(currentClipToClip,float4(uv.x*2-1,1-uv.y*2,a,1));
        bool infiniteRay=nearZ>0&&farZ>nearZ&&all(isfinite(ray))&&ray.w>.000001
            && abs(ray.z/ray.w-previousA)<=4*1.1920928955078125e-7*max(1,abs(previousA));
        if(infiniteRay)clip=ray;
        else if(abs(clip.z/clip.w-1)>4*1.1920928955078125e-7)return false;
        expectedDepth=1; // only exact clear-depth history may supply sky
    }else{
        expectedDepth=clip.z/clip.w;
        if(expectedDepth<0||expectedDepth>1)return false;
    }
    historyUV=float2(clip.x/clip.w*.5+.5,.5-clip.y/clip.w*.5);
    return all(isfinite(historyUV));
}

)"
R"(
bool SampleValidatedNativeWorld(uint2 pixel, out float4 color, out float2 historyUV) {
    color=0;
    float2 uv=(float2(pixel)+.5)/resolution;
    historyUV=uv;
    float d=nativeHandsDepth[pixel];
    if(nativeHandsMask[pixel]!=0 || !isfinite(d) || d<0 || d>1)return false;
    float expectedDepth;
    if(!ProjectNativeHistory(uv,d,historyUV,expectedDepth)||any(historyUV<0)||any(historyUV>=1))return false;
    const bool clearDepthSky=d==1;
    float2 p=historyUV*resolution-.5, f=frac(p);
    int2 base=int2(floor(p));float weight=0;
    int inset=NativeHistoryBorder();
    // Standard-Z depth quantization plus 1% relative view-depth tolerance.
    // Never compare linear distances using a fixed raw-depth cutoff.
    const float quantization=1.1920928955078125e-7;
    float tolerance=quantization+.01*max(1-expectedDepth,0);
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);
        if(any(q<inset)||any(q>=int2(resolution)-inset)||historyPlayerMask[q]!=0)continue;
        float z=depthTex[q];float4 c=prevColor[q];
        if(!isfinite(z)||z<0||z>1||(clearDepthSky ? z != 1.0 : abs(z-expectedDepth)>tolerance)||!all(isfinite(c)))continue;
        float w=(x?f.x:1-f.x)*(y?f.y:1-f.y);
        color+=float4(c.rgb,1)*w;weight+=w;
    }
    if(weight<.5){color=0;return false;}
    color/=weight;color.a=1;return true;
}

// Current target depth survives world-color suppression. When temporal depth
// validation fails (e.g. an animated silhouette), pull the CURRENT surface
// from the other eye rather than relying only on sparse forward-projected
// source pixel centers. A magnified surface otherwise leaves scatter holes.
// Also used for depth-consistent animated surfaces: old color can still pass
// depth validation after an actor moves tangentially across the image.
bool SampleCurrentWorldGapWeighted(uint2 pixel, out float4 color, out float confidence) {
    color=0;
    confidence=0;
    if(stereoMode<.5 || otherPlayerMaskAvailable<.5 || nativeHandsMask[pixel]!=0)return false;
    float d=nativeHandsDepth[pixel];
    if(!isfinite(d)||d<0||d>1)return false;
    const bool sky=d==1;
    float z=sky?1:LinearizeDepth(d,nearZ,farZ)*depthScale;
    float2 uv=(float2(pixel)+.5)/resolution;
    float3 p=mul(targetToOtherMatrix,float4(
        lerp(targetFovTanLeft,targetFovTanRight,uv.x)*z,
        lerp(targetFovTanUp,targetFovTanDown,uv.y)*z,-z,sky?0:1)).xyz;
    float expectedZ=-p.z;
    if(!all(isfinite(p))||expectedZ<=.001)return false;
    float2 otherUV=float2(
        (p.x/expectedZ-otherFovTanLeft)/(otherFovTanRight-otherFovTanLeft),
        (p.y/expectedZ-otherFovTanUp)/(otherFovTanDown-otherFovTanUp));
    if(!all(isfinite(otherUV))||any(otherUV<0)||any(otherUV>=1))return false;
    float2 textureUV=lerp(otherUV,1-otherUV,otherFlip);
    float2 samplePixel=textureUV*resolution-.5;
    int2 base=int2(floor(samplePixel));float2 f=frac(samplePixel);float weight=0;
    int inset=NativeCurrentColorBorder();
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);
        if(any(q<inset)||any(q>=int2(resolution)-inset)||otherPlayerMask[q]!=0)continue;
        float raw=currentOtherEyeDepth[q];float4 c=currentOtherEyeColor[q];
        if(!isfinite(raw)||raw<0||raw>1||!all(isfinite(c)))continue;
        // Never blend across an NPC/background or world/hand boundary, or
        // accept a nearest-color fallback from an unrelated depth layer.
        if(sky){if(raw!=1)continue;}
        else{if(raw==1||abs(LinearizeDepth(raw,nearZ,farZ)*depthScale-expectedZ)>.01*expectedZ)continue;}
        float w=(x?f.x:1-f.x)*(y?f.y:1-f.y);
        color+=float4(c.rgb,1)*w;weight+=w;
    }
    if(weight<.5){color=0;return false;}
    color/=weight;color.a=1;
    confidence=guideMode<-2.5?NativeColorConfidence(textureUV):1;
    return true;
}
bool SampleCurrentWorldGap(uint2 pixel, out float4 color) {
    float confidence;
    return SampleCurrentWorldGapWeighted(pixel,color,confidence);
}

bool NativeHistorySurfaceMoved(float2 historyUV) {
    // Both fields describe the SAME cached eye/frame in texture UV units.
    // Subtract camera motion so locomotion/rotation alone does not replace
    // stationary history with stereo color. A missing game field is not zero MV.
    if(temporalMode<.5 || mvScale<=0 || cameraMvAvailable<1.5)return false;
    int2 q=clamp(int2(historyUV*resolution),int2(0,0),int2(resolution)-1);
    float2 game=historyMotionVectors[q], camera=cameraMotionVectors[q];
    if(!all(isfinite(game))||!all(isfinite(camera)))return false;
    float2 motionPixels=(game-camera)*resolution;
    // The bridge and reconstructed camera fields differ slightly under large
    // camera motion. Use the camera-relative noise floor already used by the
    // camera-MV producer, plus the existing half-pixel absolute floor. Otherwise
    // stationary ground selects other-eye post-processing at its viewport edge.
    float2 cameraPixels=camera*resolution;
    return dot(motionPixels,motionPixels)>max(.25,.0025*dot(cameraPixels,cameraPixels));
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

// The local first-person body is camera-relative. During character locomotion
// Skyrim's raw game MV stays near zero on these pixels while the reconstructed
// camera field contains the full world motion. Depth alone cannot distinguish
// an oblique hand or sleeve from nearby ground, so use that disagreement as the
// ownership signal and dilate it slightly to include rasterized edges.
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

)"
R"(

// Shared by the general warp and the specialized native-world entry.
// Keep the accepted reconstruction and all its validation in one place.
bool WriteNativeWorld(uint3 tid, float2 uv) {
    float4 world;float2 historyUV;
    bool valid=SampleValidatedNativeWorld(tid.xy,world,historyUV);
    // A sky shader's game MV need not encode the camera field. Only finite
    // surfaces use the actor-motion preference; sky uses static confidence.
    bool moving=valid && nativeHandsDepth[tid.xy]<1 && NativeHistorySurfaceMoved(historyUV);
    if(moving){
        float4 currentWorld;
        // Current target depth owns the correspondence. Keep validated
        // history if this surface is hidden/offscreen in the current eye;
        // never borrow a hand or unrelated foreground/background color.
        if(SampleCurrentWorldGap(tid.xy,currentWorld))world=currentWorld;
    }
    else if(valid && guideMode<-2.5){
        // Only depth-validated static-world samples can cross-fade. Moving
        // actors retain the current-color preference above without blending.
        // Normalize confidence so the historical cutoff meets current color
        // continuously, including when the current source is near its edge.
        float historyConfidence=NativeColorConfidence(historyUV);
        if(historyConfidence<1){
            float4 currentWorld;float currentConfidence;
            if(SampleCurrentWorldGapWeighted(tid.xy,currentWorld,currentConfidence)){
                float currentWeight=(1-historyConfidence)*currentConfidence;
                float total=historyConfidence+currentWeight;
                if(total>.0001)world=lerp(world,currentWorld,currentWeight/total);
            }
        }
    }
    if(!valid)valid=SampleCurrentWorldGap(tid.xy,world);
    output[tid.xy]=valid?world:float4(0,0,0,0);
    warpMotionOutput[tid.xy]=historyUV-uv;
    warpedDepthOutput[tid.xy]=nativeHandsDepth[tid.xy];
    return valid;
}

RWTexture2D<uint> repairDemandOut : register(u4);
groupshared uint demandBits;
// Keep the accepted scheduling at smaller grids, where the extra target list
// did not consistently repay its overhead in whole-chain benchmarks.
[numthreads(8,16,1)]
void CSNativeWorldLegacyDemand(uint3 tid:SV_DispatchThreadID,uint3 group:SV_GroupID,uint lane:SV_GroupIndex){
    if(lane==0)demandBits=0;
    GroupMemoryBarrierWithGroupSync();
    if(all(tid.xy<uint2(resolution))){
        bool valid=WriteNativeWorld(tid,(float2(tid.xy)+.5)/resolution);
        if(!valid)InterlockedOr(demandBits,1);
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane==0)repairDemandOut[group.xy]=demandBits;
}
bool FinishCurrentNativeHand(uint2 p){
    if(nativeHandsMask[p]!=255)return false;
    float4 c=targetColor[p];float z=nativeHandsDepth[p];float2 mv=nativeHandsMotion[p];
    if(!all(isfinite(c))||!isfinite(z)||!all(isfinite(mv))||z<0||z>=1)return false;
    // This is the exact tuple CSNativeHands would commit last. World repair
    // never uses a neighboring output pixel, so final ownership can be sealed
    // now. Invalid native tuples still take the original world/fill path.
    output[p]=float4(c.rgb,1);warpedDepthOutput[p]=z;warpMotionOutput[p]=mv;
    return true;
}
[numthreads(8,16,1)]
void CSNativeWorldDemand(uint3 tid:SV_DispatchThreadID,uint3 group:SV_GroupID,uint lane:SV_GroupIndex){
    if(lane==0)demandBits=0;
    GroupMemoryBarrierWithGroupSync();
    if(all(tid.xy<uint2(resolution))) {
        bool hand=FinishCurrentNativeHand(tid.xy);
        bool valid=hand;
        if(!hand)valid=WriteNativeWorld(tid,(float2(tid.xy)+.5)/resolution);
        if(!valid)InterlockedOr(demandBits,1);
        if(!hand && nativeHandsMask[tid.xy]==255)InterlockedOr(demandBits,2);
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane==0)repairDemandOut[group.xy]=demandBits;
}

[numthreads(8,16,1)]
void CSNativeWorld(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y) return;
    WriteNativeWorld(tid, ((float2)tid.xy + 0.5) / resolution);
}

[numthreads(8,16,1)]
void CSMain(uint3 tid : SV_DispatchThreadID,
    uint groupIndex : SV_GroupIndex, uint3 groupId : SV_GroupID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
	warpMotionOutput[tid.xy] = float2(0.0, 0.0);
	warpedDepthOutput[tid.xy] = 0.0;

    // Output pixel UV in the NEW (warped) view
    float2 uv = ((float2)tid.xy + 0.5) / resolution;

    if(playerMaskPadding.x>.5 && playerMaskPadding.y>.5 && debugMode<.5){
        WriteNativeWorld(tid, uv);
        return;
    }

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
    bool usedPlayerMotion = false;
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
					bool firstPerson = historyPlayerMaskAvailable > 0.5
					    ? IsHistoryPlayer(historyCanonicalUV) : d < 0.87;
					mv = (cameraMvAvailable > 0.5 && !firstPerson)
					    ? cameraMV : historyMV;
					selectedMvScale *= yawMvScale;
				} else if (guideOOB || length(mv - historyMV) > guideReject) {
					mv = historyMV;
				}
			}
			// Never borrow a different eye's camera/world MV for a confirmed
			// local-player pixel. Raw same-eye motion also covers hand-only
			// animation, independent of the locomotion/turn state.
			if (IsHistoryPlayer(historyCanonicalUV)) {
				float2 playerTextureUV = lerp(historyCanonicalUV,
				    1.0 - historyCanonicalUV, sourceFlip);
				int2 playerPixel = clamp((int2)(playerTextureUV * resolution),
				    int2(0,0), int2(resolution) - 1);
				mv = historyMotionVectors[playerPixel];
				if (sourceFlip.y > 0.5) mv.y = -mv.y;
				selectedMvScale = mvScale;
				usedPlayerMotion = true;
			}
			parallaxUV += mv * selectedMvScale;
		}
    }

)" R"(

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
    bool rejectedDisplacedBody = temporalMode > 0.5
        && (historyPlayerMaskAvailable > 0.5
            ? (!usedPlayerMotion && IsHistoryPlayer(parallaxUV)
                && !IsHistoryPlayer(sourceRayUV))
            : (cameraMvAvailable > 0.5 && IsStableLocalBody(parallaxUV)));
    // A rejected history hand must not survive through the fallback lerp
    // with confidence=1. Keep legacy no-mask replay behavior unchanged.
    if (historyPlayerMaskAvailable > 0.5 && rejectedDisplacedBody)
        warpConfidence = 0.0;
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
	    && !sourceRayOOB && !firstProjectionOOB && !sourceOOB
	    && !rejectedDisplacedBody;
	float4 color = temporalSampleValid
	    ? warpedColor
	    : lerp(fallbackColor, warpedColor, warpConfidence);

	// Alternate-eye hybrid: the eye rendered in this generation contains the
	// newest animation, lighting and newly revealed background. Reproject it into
	// the missing eye for every valid world pixel, retaining previous same-eye
	// history for near first-person geometry and eye-exclusive borders. Two fixed
	// point depth iterations make the current other eye its own target-depth
	// estimate; the final guard deliberately re-reads depth at the exact color UV.
	bool stereoSampleUsed = false;
	float stereoRawDepth = 1.0;
	// Do not replace stable surfaces wholesale: even a geometrically correct
	// opposite-eye sample can have eye-dependent shading/temporal differences
	// that flash as AFW alternates. Reserve it for low-confidence depth edges and
	// genuine source-view holes.
	bool stereoDisocclusion = warpConfidence < 0.95
	    || sourceRayOOB || firstProjectionOOB || sourceOOB
	    || rejectedDisplacedBody;
	if (temporalMode > 0.5 && stereoMode > 0.5 && stereoDisocclusion
	    && d >= stereoNearThreshold) {
		float2 otherUV = float2(
		    (tanX - otherFovTanLeft) / (otherFovTanRight - otherFovTanLeft),
		    (tanY - otherFovTanUp) / (otherFovTanDown - otherFovTanUp));
		bool otherValid = !any(otherUV < 0.0) && !any(otherUV > 1.0);
		[unroll] for (int stereoIteration = 0; stereoIteration < 2; ++stereoIteration) {
			float2 otherTextureUV = lerp(saturate(otherUV),
			    1.0 - saturate(otherUV), otherFlip);
			int2 otherDepthPixel = clamp(
			    (int2)(otherTextureUV * depthResolution), int2(0,0), dmax);
			stereoRawDepth = currentOtherEyeDepth[otherDepthPixel];
			float stereoDepth = max(
			    LinearizeDepth(stereoRawDepth, nearZ, farZ) * depthScale, 0.001);
			float4 targetPosition = float4(
			    tanX * stereoDepth, tanY * stereoDepth, -stereoDepth, 1.0);
			float3 otherPosition = mul(targetToOtherMatrix, targetPosition).xyz;
			otherValid = otherValid && otherPosition.z < -0.001;
			float otherTanX = otherPosition.x / max(-otherPosition.z, 0.001);
			float otherTanY = otherPosition.y / max(-otherPosition.z, 0.001);
			otherUV = float2(
			    (otherTanX - otherFovTanLeft) /
			        (otherFovTanRight - otherFovTanLeft),
			    (otherTanY - otherFovTanUp) /
			        (otherFovTanDown - otherFovTanUp));
			otherValid = otherValid
			    && !any(otherUV < 0.0) && !any(otherUV > 1.0);
		}
		float2 finalOtherTextureUV = lerp(saturate(otherUV),
		    1.0 - saturate(otherUV), otherFlip);
		int2 finalOtherDepthPixel = clamp(
		    (int2)(finalOtherTextureUV * depthResolution), int2(0,0), dmax);
		stereoRawDepth = currentOtherEyeDepth[finalOtherDepthPixel];

		// A backward depth lookup is ambiguous at a silhouette and can settle on
		// the background just past a foreground NPC. Locally gather the current
		// rendered eye as a tiny forward z-buffer: project nearby source pixels
		// into this exact target pixel and keep its nearest visible surface. This
		// preserves foreground ownership and, when there is no current-eye
		// coverage, leaves the same-eye temporal result in place.
		bool forwardCoverage = false;
		float closestTargetDepth = farZ * max(depthScale, 1.0);
		float closestRawDepth = stereoRawDepth;
		float2 closestTextureUV = finalOtherTextureUV;
		static const int stereoSearchRadius = 12;
		[unroll] for (int gatherY = -1; gatherY <= 1; ++gatherY) {
			[unroll] for (int gatherX = -stereoSearchRadius;
			    gatherX <= stereoSearchRadius; ++gatherX) {
				int2 candidatePixel = clamp(finalOtherDepthPixel
				    + int2(gatherX, gatherY), int2(0,0), dmax);
				float candidateRawDepth = currentOtherEyeDepth[candidatePixel];
				if (candidateRawDepth < stereoNearThreshold
				    || IsOtherPlayer(candidatePixel))
					continue;
				float candidateDepth = max(LinearizeDepth(candidateRawDepth,
				    nearZ, farZ) * depthScale, 0.001);
				float2 candidateTextureUV = ((float2)candidatePixel + 0.5)
				    / depthResolution;
				float2 candidateOtherUV = lerp(candidateTextureUV,
				    1.0 - candidateTextureUV, otherFlip);
				float candidateTanX = lerp(otherFovTanLeft,
				    otherFovTanRight, candidateOtherUV.x);
				float candidateTanY = lerp(otherFovTanUp,
				    otherFovTanDown, candidateOtherUV.y);
				float4 candidateOtherPosition = float4(
				    candidateTanX * candidateDepth,
				    candidateTanY * candidateDepth, -candidateDepth, 1.0);
				float3 candidateTargetPosition = mul(otherToTargetMatrix,
				    candidateOtherPosition).xyz;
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
			stereoRawDepth = closestRawDepth;
			finalOtherTextureUV = closestTextureUV;
		}
		float stereoLinearDepth = LinearizeDepth(stereoRawDepth, nearZ, farZ);
		if (otherValid && stereoRawDepth >= stereoNearThreshold
		    && stereoLinearDepth > nearFadeDepth * 2.0) {
			color = currentOtherEyeColor.SampleLevel(
			    linearClamp, finalOtherTextureUV, 0);
			stereoSampleUsed = true;
		}
	}

	// The AFW DLSS history is shared with this eye's authoritative render. Its
	// immediately preceding input is therefore the native source frame sampled
	// by this warp. Emit current-output -> source UV motion directly. This carries
	// the same head, stick-turn, locomotion and object corrections as the color
	// warp instead of rebuilding an incomplete head-only field later.
	if (temporalMode > 0.5 && !sourceRayOOB && !firstProjectionOOB && !sourceOOB
	    && !rejectedDisplacedBody)
		warpMotionOutput[tid.xy] = parallaxUV - uv;
	warpedDepthOutput[tid.xy] = stereoSampleUsed
	    ? stereoRawDepth
	    : ((sourceOOB || rejectedDisplacedBody) ? d : depthTex[finalDPix]);

    if(playerMaskPadding.x>.5){
        // No historical hand, even a stationary hand, is world background.
        // Current-world stereo coverage runs next; alpha=0 marks an unknown
        // only inside this experimental pipeline, not a displayed transparency.
        float4 world;
        bool valid=SampleHandFreeHistory(parallaxUV,world,-1);
        if(!valid)valid=SampleHandFreeHistory(sourceRayUV,world,-1);
        if(!stereoSampleUsed)color=valid?world:float4(0,0,0,0);
        warpMotionOutput[tid.xy]=parallaxUV-uv;
    }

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

)"
R"(// Runs AFTER world reprojection. Replaces the tuple from this very eye/frame;
// no splat, interpolation, mask dilation, reprojection or eye-to-eye copying.
StructuredBuffer<uint> targetWorkQueue : register(t14);
ByteAddressBuffer targetWorkArgs : register(t15);
[numthreads(8,16,1)]void CSNativeHands(uint3 tid:SV_DispatchThreadID,uint3 group:SV_GroupID,uint3 thread:SV_GroupThreadID){
    // The native final pass does not use the legacy cameraMode field. Keep the
    // original early-return body in this entry. A helper-function refactor
    // failed the whole-chain gap-fill comparisons; this inline version passes.
    if(cameraMode<-.5){
        if(targetWorkArgs.Load(16)!=0)tid=uint3(group.xy*uint2(8,16)+thread.xy,0);
        else{
            uint entry=group.x+group.y*65535;
            if(entry>=targetWorkArgs.Load(12))return;
            uint columns=((uint)resolution.x+7)/8,index=targetWorkQueue[entry];
            tid=uint3(uint2(index%columns,index/columns)*uint2(8,16)+thread.xy,0);
        }
    }
    if(any(tid.xy>=uint2(resolution)))return;
    uint2 p=tid.xy; // v9 contract rejects flipped/mixed-resolution input
    if(nativeHandsMask[p]==255){
        float4 c=targetColor[p];float z=nativeHandsDepth[p];float2 mv=nativeHandsMotion[p];
        if(all(isfinite(c))&&isfinite(z)&&all(isfinite(mv))&&z>=0&&z<1){
            output[p]=float4(c.rgb,1);warpedDepthOutput[p]=z;warpMotionOutput[p]=mv;return;
        }
    }
    if(output[p].a>.5)return;
    // Background invisible in both usable views is not recoverable exactly.
    // Use a bounded hand-free history fill ONLY after current-world coverage
    // failed. This is explicitly a spatial approximation, never native truth.
    float2 uv=(float2(p)+.5)/resolution;
    // Excluding only validated history would let the gap filler reintroduce
    // the same post-processed border. Start at the nearest safe color texel;
    // SampleHandFreeHistory excludes the band from every later search tap too.
    int colorBorder=NativeHistoryBorder();
    float2 safeEdge=(float(colorBorder)+.5)/resolution;
    float2 center=saturate(uv+warpMotionOutput[p]);
    bool excludedBorder=colorBorder>0 && (any(center<safeEdge)||any(center>1-safeEdge));
    if(colorBorder>0)center=clamp(center,safeEdge,1-safeEdge);
    float minimumDepth=-1;
    if(playerMaskPadding.y>.5 && nativeHandsMask[p]==0){
        // Compare in the history depth domain, not current raw depth. This
        // matters when strafing translates the camera relative to the NPC.
        float d=nativeHandsDepth[p];
        minimumDepth=2; // invalid correspondence cannot authorize old color
        float expected;float2 projected;
        if(ProjectNativeHistory(uv,d,projected,expected)){
            if(d==1)minimumDepth=1;
            else minimumDepth=max(0,expected-(1.1920928955078125e-7+.01*(1-expected)));
        }
    }
    // Try the closest border texel before the directional search. Starting at
    // radius one skipped a valid edge and shifted rows/columns at the seam.
    // This remains an approximation outside both views, with the same depth
    // and hand exclusions as all later fallback taps.
    float2 nearest=clamp(center,safeEdge,1-safeEdge);float4 border;
    if(SampleHandFreeHistory(nearest,border,minimumDepth)){
        output[p]=border;warpMotionOutput[p]=nearest-uv;
        warpedDepthOutput[p]=depthTex[clamp(int2(nearest*depthResolution),int2(0,0),int2(depthResolution)-1)];return;
    }
    const int2 directions[8]={int2(-1,0),int2(1,0),int2(0,-1),int2(0,1),
        int2(-1,-1),int2(1,-1),int2(-1,1),int2(1,1)};
    // Clear-depth sky may be exposed behind a wide tree at the viewport edge.
    // Their wider search still requires hand-free, exactly clear-depth taps.
    // This is spatial fill, not newly rendered detail.
    // A border exclusion can remove the last small view of background beside
    // a foreground object. Search farther into safe history only for these
    // remaining border gaps; keep the depth/hand filters and interior NPC
    // repair footprint unchanged. This still supplies approximate background.
    float2 repairEdge=(float(colorBorder)+max(guideFovTanDown,0)+.5)/resolution;
    bool peripheralGap=guideMode<-2.5 && (any(uv<repairEdge)||any(uv>1-repairEdge)
        ||any(center<repairEdge)||any(center>1-repairEdge));
    int maximumRadius=(minimumDepth==1||excludedBorder||peripheralGap)?max(128,min(512,int(max(resolution.x,resolution.y)/4))):128;
    [loop]for(int radius=1;radius<=maximumRadius;radius*=2){
        [unroll]for(int i=0;i<8;++i){
            float2 q=center+float2(directions[i]*radius)/resolution;float4 world;
            if(SampleHandFreeHistory(q,world,minimumDepth)){
                output[p]=world;warpMotionOutput[p]=q-uv;
                int2 d=clamp(int2(q*depthResolution),int2(0,0),int2(depthResolution)-1);
                warpedDepthOutput[p]=depthTex[d];return;
            }
        }
    }
    if(guideMode<-2.5 && minimumDepth>=0 && minimumDepth<=1){
        // Sparse probes can miss a narrow safe donor beside a branch or edge.
        // Only still-unresolved pixels get this bounded denser search, with
        // the original depth/hand/border filters and maximum search radius.
        int step=max(1,min(8,int(min(resolution.x,resolution.y)/64)));
        [loop]for(int radius=step;radius<=maximumRadius;radius+=step){
            [unroll]for(int i=0;i<8;++i){
                float2 q=center+float2(directions[i]*radius)/resolution;float4 world;
                if(SampleHandFreeHistory(q,world,minimumDepth)){
                    output[p]=world;warpMotionOutput[p]=q-uv;
                    int2 d=clamp(int2(q*depthResolution),int2(0,0),int2(depthResolution)-1);
                    warpedDepthOutput[p]=depthTex[d];return;
                }
            }
        }
    }
    output[p]=float4(0,0,0,1); // explicitly unknown, never resurrect an old hand
}
)";

// Reproject the freshly rendered eye into the missing eye with forward depth
// ownership. The regular backward temporal warp runs first and remains in any
// pixel not covered here, which gives us a useful background/disocclusion fill
// without guessing across a silhouette. Two passes are required on D3D11: one
// atomically resolves nearest depth, and the second writes the winning color.
static const char* s_stereoScatterShaderHLSL = R"(
Texture2D<float4> sourceColor : register(t0);
Texture2D<float> sourceDepth : register(t1);
Texture2D<float> stableTargetDepth : register(t2);
Texture2D<float2> sourceGameMotion : register(t3);
Texture2D<float2> sourceCameraMotion : register(t4);
Texture2D<float2> targetHistoryGameMotion : register(t5);
Texture2D<float2> targetHistoryCameraMotion : register(t6);
Texture2D<float> targetHistoryDepth : register(t7);
Texture2D<uint> sourceFirstPersonMask : register(t8);
Texture2D<uint> targetHistoryFirstPersonMask : register(t9);
RWTexture2D<float4> output : register(u0);
RWTexture2D<uint> atomicTargetDepth : register(u1);
RWTexture2D<uint> ownershipMask : register(u2);
SamplerState linearClamp : register(s0);

cbuffer WarpParams : register(b0) {
    row_major float4x4 poseDeltaMatrix;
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
    float2 targetHistoryFlip;
    float sourceBodyMvAvailable;
    float targetBodyMvAvailable;
    float currentColorBorder; // V93: guideFovTanLeft alias, color only
};

int StereoColorBorder() {
    return debugMode>.5?int(clamp(currentColorBorder,0,min(resolution.x,resolution.y)/4)):0;
}

float LinearizeDepth(float d) {
    float denom = farZ - d * (farZ - nearZ);
    return (abs(denom) > 0.0001) ? (nearZ * farZ / denom) : farZ;
}

bool IsSourceBodyCore(int2 pixel) {
    int2 limit = int2((int)resolution.x - 1, (int)resolution.y - 1);
    pixel = clamp(pixel, int2(0, 0), limit);
    float2 textureUV = ((float2)pixel + 0.5) / resolution;
    int2 depthPixel = clamp((int2)(textureUV * depthResolution),
        int2(0, 0), int2((int)depthResolution.x - 1,
            (int)depthResolution.y - 1));
    if (sourceBodyMvAvailable > 1.5)
        return sourceFirstPersonMask[depthPixel] != 0;
    return sourceDepth[depthPixel] < 0.95
        && length(sourceGameMotion[pixel] - sourceCameraMotion[pixel]) > 0.01;
}

bool IsSourceBody(int2 pixel) {
    // Semantic ownership is independent of motion. In particular, do NOT
    // dilate it before projection: a neighbouring scenery texel has scenery
    // depth and would project somewhere else, creating a detached hand halo.
    if (sourceBodyMvAvailable > 1.5)
        return IsSourceBodyCore(pixel);
    if (sourceBodyMvAvailable < 0.5 || nearFadeDepth < 0.5)
        return false;
    // Preserve the previous motion-gated classifier only when no semantic
    // coverage was published. It is not a substitute for player identity.
    const int radius = 2;
    [loop] for (int oy = -radius; oy <= radius; ++oy) {
        [loop] for (int ox = -radius; ox <= radius; ++ox) {
            if (IsSourceBodyCore(pixel + int2(ox, oy)))
                return true;
        }
    }
    return false;
}

bool IsStableTargetNear(int2 targetPixel) {
    int2 limit = int2((int)resolution.x - 1, (int)resolution.y - 1);
    [unroll] for (int oy = -2; oy <= 2; ++oy) {
        [unroll] for (int ox = -2; ox <= 2; ++ox) {
            int2 pixel = clamp(targetPixel + int2(ox, oy),
                int2(0, 0), limit);
            if (stableTargetDepth[pixel] < 0.95)
                return true;
        }
    }
    return false;
}

bool IsTargetHistoryBodyCore(float2 canonicalUV) {
    float2 textureUV = lerp(saturate(canonicalUV),
        1.0 - saturate(canonicalUV), targetHistoryFlip);
    int2 pixel = clamp((int2)(textureUV * resolution), int2(0, 0),
        int2((int)resolution.x - 1, (int)resolution.y - 1));
    int2 depthPixel = clamp((int2)(textureUV * depthResolution),
        int2(0, 0), int2((int)depthResolution.x - 1,
            (int)depthResolution.y - 1));
    if (targetBodyMvAvailable > 1.5)
        return targetHistoryFirstPersonMask[depthPixel] != 0;
    return targetHistoryDepth[depthPixel] < 0.95
        && length(targetHistoryGameMotion[pixel]
            - targetHistoryCameraMotion[pixel]) > 0.01;
}

bool IsTargetHistoryBody(int2 targetPixel) {
    if (targetBodyMvAvailable < 0.5)
        return false;
    float2 centerPixel = (float2)targetPixel;
    int radius = targetBodyMvAvailable > 1.5 ? 1 : 2;
    [loop] for (int oy = -radius; oy <= radius; ++oy) {
        [loop] for (int ox = -radius; ox <= radius; ++ox) {
            float2 sampleUV = (centerPixel + float2(ox, oy) + 0.5)
                / resolution;
            if (all(sampleUV >= 0.0) && all(sampleUV <= 1.0)
                && IsTargetHistoryBodyCore(sampleUV))
                return true;
        }
    }
    return false;
}

bool ProjectSource(uint2 sourcePixel, out int2 targetPixel,
    out float targetDepth, out float rawDepth) {
    float2 textureUV = ((float2)sourcePixel + 0.5) / resolution;
    float2 sourceUV = lerp(textureUV, 1.0 - textureUV, sourceFlip);
    int2 depthMax = int2((int)depthResolution.x - 1,
        (int)depthResolution.y - 1);
    int2 depthPixel = clamp((int2)(textureUV * depthResolution),
        int2(0,0), depthMax);
    rawDepth = sourceDepth[depthPixel];
    const bool bodyMotionActive = nearFadeDepth > 0.5;
    // With no locomotion/turn motion, the previous same-eye near field is
    // already stable.  Exclude the current opposite eye's near geometry so
    // classifier noise cannot flash isolated hand fragments into the output.
    if (!bodyMotionActive && rawDepth < 0.95)
        return false;
    // Keep the already validated same-eye history for hands/body and other
    // extreme near-field geometry whose stereo disparity is least reliable.
    if (rawDepth < 0.87)
        return false;
    float linearDepth = max(LinearizeDepth(rawDepth) * depthScale, 0.001);
    float tanX = lerp(sourceFovTanLeft, sourceFovTanRight, sourceUV.x);
    float tanY = lerp(sourceFovTanUp, sourceFovTanDown, sourceUV.y);
    float3 targetPosition = mul(poseDeltaMatrix,
        float4(tanX * linearDepth, tanY * linearDepth,
            -linearDepth, 1.0)).xyz;
    targetDepth = -targetPosition.z;
    if (targetDepth <= 0.001)
        return false;
    float2 targetUV = float2(
        (targetPosition.x / targetDepth - targetFovTanLeft)
            / (targetFovTanRight - targetFovTanLeft),
        (targetPosition.y / targetDepth - targetFovTanUp)
            / (targetFovTanDown - targetFovTanUp));
    if (any(targetUV < 0.0) || any(targetUV >= 1.0))
        return false;
    targetPixel = (int2)floor(targetUV * resolution);
    // At rest the same-eye near field is already stable, so protect it from
    // opposite-eye background and classifier noise. During locomotion retain
    // the validated unrestricted world fill; the body pass then overlays the
    // current hand silhouette and moving NPC disocclusions stay repaired.
    if (!bodyMotionActive && IsStableTargetNear(targetPixel))
        return false;
    return true;
}

bool ProjectBodySource(uint2 sourcePixel, out float2 targetUV,
    out float targetDepth) {
    if (!IsSourceBody(int2(sourcePixel)))
        return false;

    float2 textureUV = ((float2)sourcePixel + 0.5) / resolution;
    float2 sourceUV = lerp(textureUV, 1.0 - textureUV, sourceFlip);
    int2 depthMax = int2((int)depthResolution.x - 1,
        (int)depthResolution.y - 1);
    int2 depthPixel = clamp((int2)(textureUV * depthResolution),
        int2(0,0), depthMax);
    float rawDepth = sourceDepth[depthPixel];
    float linearDepth = max(LinearizeDepth(rawDepth) * depthScale, 0.001);
    float tanX = lerp(sourceFovTanLeft, sourceFovTanRight, sourceUV.x);
    float tanY = lerp(sourceFovTanUp, sourceFovTanDown, sourceUV.y);
    float3 targetPosition = mul(poseDeltaMatrix,
        float4(tanX * linearDepth, tanY * linearDepth,
            -linearDepth, 1.0)).xyz;
    targetDepth = -targetPosition.z;
    if (targetDepth <= 0.001)
        return false;
    targetUV = float2(
        (targetPosition.x / targetDepth - targetFovTanLeft)
            / (targetFovTanRight - targetFovTanLeft),
        (targetPosition.y / targetDepth - targetFovTanUp)
            / (targetFovTanDown - targetFovTanUp));
    return !any(targetUV < 0.0) && !any(targetUV >= 1.0);
}
)" R"(
[numthreads(8,8,1)]
void CSBodyDepth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    if (!ProjectBodySource(tid.xy, targetUV, targetDepth))
        return;
    int2 center = int2(floor(targetUV * resolution));
    uint packedDepth = asuint(max(targetDepth, 0.001));
    if (all(center >= 0) && center.x < (int)resolution.x
        && center.y < (int)resolution.y) {
        InterlockedMin(atomicTargetDepth[center], packedDepth);
        if (edgeFadeWidth > 0.5)
            InterlockedOr(ownershipMask[center], 4u);
    }

    // Join adjacent samples on the same body surface so the stereo expansion
    // does not leave vertical or horizontal cracks through fingers and sleeves.
    const uint2 neighbours[2] = { uint2(1, 0), uint2(0, 1) };
    [unroll] for (int neighbourIndex = 0; neighbourIndex < 2;
            ++neighbourIndex) {
        uint2 neighbourPixel = tid.xy + neighbours[neighbourIndex];
        if (neighbourPixel.x >= (uint)resolution.x
            || neighbourPixel.y >= (uint)resolution.y)
            continue;
        float2 neighbourUV;
        float neighbourDepth;
        if (!ProjectBodySource(neighbourPixel, neighbourUV, neighbourDepth))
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
                InterlockedMin(atomicTargetDepth[pixel], lineDepth);
                if (edgeFadeWidth > 0.5)
                    InterlockedOr(ownershipMask[pixel], 4u);
            }
        }
    }
}

// poseDeltaMatrix is target -> current rendered eye for this pass.  Gather
// current color backward through the forward-rasterized body depth so every
// covered target pixel receives a continuous, current-frame hand/body sample.
[numthreads(8,8,1)]
void CSBodyResolve(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    uint packedDepth = atomicTargetDepth[tid.xy];
    if (packedDepth == 0xffffffffu)
        return;

    float targetDepth = asfloat(packedDepth);
    float2 targetUV = ((float2)tid.xy + 0.5) / resolution;
    float targetTanX = lerp(targetFovTanLeft, targetFovTanRight, targetUV.x);
    float targetTanY = lerp(targetFovTanUp, targetFovTanDown, targetUV.y);
    float3 sourcePosition = mul(poseDeltaMatrix, float4(
        targetTanX * targetDepth, targetTanY * targetDepth,
        -targetDepth, 1.0)).xyz;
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
    if (sourceBodyMvAvailable > 1.5) {
        // Filter color only over actual player samples. Forward coverage
        // alone does not guarantee that all four backward bilinear taps
        // belong to the hand, especially at fingers and sleeve silhouettes.
        float2 samplePosition = sourceTextureUV * resolution - 0.5;
        int2 basePixel = int2(floor(samplePosition));
        float2 fraction = frac(samplePosition);
        float4 colorSum = 0;
        float weightSum = 0;
        [unroll] for (int y = 0; y < 2; ++y) {
            [unroll] for (int x = 0; x < 2; ++x) {
                int2 pixel = basePixel + int2(x,y);
                if (any(pixel < 0) || any(pixel >= int2(resolution))
                    || !IsSourceBodyCore(pixel))
                    continue;
                float weight = (x ? fraction.x : 1.0 - fraction.x)
                    * (y ? fraction.y : 1.0 - fraction.y);
                colorSum += sourceColor[pixel] * weight;
                weightSum += weight;
            }
        }
        if (weightSum <= 0.00001)
            return;
        output[tid.xy] = colorSum / weightSum;
    } else {
        output[tid.xy] = sourceColor.SampleLevel(linearClamp,
            sourceTextureUV, 0);
    }
    if (edgeFadeWidth > 0.5)
        InterlockedOr(ownershipMask[tid.xy], 8u);
}

void OriginalDepth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    int inset=StereoColorBorder();
    if(any(int2(tid.xy)<inset)||any(int2(tid.xy)>=int2(resolution)-inset))return;
    if (edgeFadeWidth > 0.5 && IsTargetHistoryBody(int2(tid.xy)))
        InterlockedOr(ownershipMask[tid.xy], 16u);
    if (edgeFadeWidth > 0.5 && IsStableTargetNear(int2(tid.xy)))
        InterlockedOr(ownershipMask[tid.xy], 32u);
    int2 targetPixel;
    float targetDepth, rawDepth;
    if (!ProjectSource(tid.xy, targetPixel, targetDepth, rawDepth))
        return;
    // v10 native world: do not overwrite known same-eye background. This
    // pass only READS output, so the decision cannot race a color writer.
    // Leaving UINT_MAX prevents CSColor from writing that pixel next pass.
    if (debugMode > .5 && output[targetPixel].a > .5)
        return;
    // Only uncovered destinations need the source hand/body neighbourhood.
    // Both predicates are read-only; all acceptance rules stay unchanged.
    if (IsSourceBody(int2(tid.xy)))
        return;
    if (edgeFadeWidth > 0.5)
        InterlockedOr(ownershipMask[targetPixel], 1u);
    InterlockedMin(atomicTargetDepth[targetPixel],
        asuint(max(targetDepth, 0.001)));
}

[numthreads(8,16,1)]
void CSDepth(uint3 tid : SV_DispatchThreadID) { OriginalDepth(tid); }

// Exact conservative source-frustum culling against unresolved target tiles.
// The retained groups still execute OriginalDepth and its original atomic winners.
Texture2D<uint> repairDemand : register(t10);
bool SourceGroupNeedsRepair(uint2 group){
    float2 first=float2(group*uint2(8,16))+.5;
    float2 last=min(first+float2(7,15),resolution-.5);
    float2 lower=resolution,upper=-1;
    float minimumZ=max(LinearizeDepth(.87)*depthScale,.001);
    float maximumZ=max(LinearizeDepth(1)*depthScale,.001);
    // A perspective projection of this positive-Z truncated source frustum
    // attains its screen-coordinate extrema at the eight corners. If it crosses
    // the target near plane, keep the original work instead of making a bound.
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        float2 textureUV=float2(x?last.x:first.x,y?last.y:first.y)/resolution;
        float2 uv=lerp(textureUV,1-textureUV,sourceFlip);
        [unroll]for(int farEnd=0;farEnd<2;++farEnd){
            float z=farEnd?maximumZ:minimumZ;
            float3 p=mul(poseDeltaMatrix,float4(
                lerp(sourceFovTanLeft,sourceFovTanRight,uv.x)*z,
                lerp(sourceFovTanUp,sourceFovTanDown,uv.y)*z,-z,1)).xyz;
            if(!all(isfinite(p))||p.z>=-.001)return true;
            float2 targetUV=float2(
                (p.x/-p.z-targetFovTanLeft)/(targetFovTanRight-targetFovTanLeft),
                (p.y/-p.z-targetFovTanUp)/(targetFovTanDown-targetFovTanUp));
            if(!all(isfinite(targetUV)))return true;
            lower=min(lower,targetUV*resolution);upper=max(upper,targetUV*resolution);
        }
    }
    // One target-pixel numerical guard plus the containing demand tile.
    lower=max(floor(lower)-1,0);upper=min(floor(upper)+1,resolution-1);
    if(any(lower>upper))return false;
    uint2 begin=uint2(lower)/uint2(8,16),end=uint2(upper)/uint2(8,16);
    // Large/ill-conditioned bounds cannot save useful work; retain the dense source group.
    if((end.x-begin.x+1)*(end.y-begin.y+1)>64)return true;
    [loop]for(uint y=begin.y;y<=end.y;++y)[loop]for(uint x=begin.x;x<=end.x;++x)
        if((repairDemand[uint2(x,y)]&1)!=0)return true;
    return false;
}

AppendStructuredBuffer<uint> repairQueueOut : register(u4);
StructuredBuffer<uint> repairQueue : register(t14);
ByteAddressBuffer workArgs : register(t15);
RWByteAddressBuffer workArgsOut : register(u4);
[numthreads(1,1,1)]
void CSBuildQueueArgs(uint3 tid:SV_DispatchThreadID){
    uint count=workArgsOut.Load(20),total=(((uint)resolution.x+7)/8)*(((uint)resolution.y+15)/16);
    // Dense repair should not pay an indirect lookup for nearly every tile.
    // Selection stays on the GPU and never changes which pixels may be written.
    bool dense=count>total/2;
    if(dense)count=total;
    workArgsOut.Store(0,dense?((uint)resolution.x+7)/8:min(count,65535));
    workArgsOut.Store(4,dense?((uint)resolution.y+15)/16:max(1,(count+65534)/65535));
    workArgsOut.Store(8,1);
    workArgsOut.Store(12,count);
    workArgsOut.Store(16,dense?1:0);
}
[numthreads(64,1,1)]
void CSBuildTargetQueue(uint3 tid:SV_DispatchThreadID){
    uint columns=((uint)resolution.x+7)/8,rows=((uint)resolution.y+15)/16;
    if(tid.x>=columns*rows)return;
    if((repairDemand[uint2(tid.x%columns,tid.x/columns)]&3)!=0)repairQueueOut.Append(tid.x);
}
[numthreads(64,1,1)]
void CSBuildRepairQueue(uint3 tid:SV_DispatchThreadID){
    uint columns=((uint)resolution.x+7)/8,rows=((uint)resolution.y+15)/16;
    if(tid.x>=columns*rows)return;
    uint2 group=uint2(tid.x%columns,tid.x/columns);
    if(SourceGroupNeedsRepair(group))repairQueueOut.Append(tid.x);
}
[numthreads(8,16,1)]
void CSQueuedDepth(uint3 group:SV_GroupID,uint3 thread:SV_GroupThreadID){
    if(workArgs.Load(16)!=0){OriginalDepth(uint3(group.xy*uint2(8,16)+thread.xy,0));return;}
    uint entry=group.x+group.y*65535;
    if(entry>=workArgs.Load(12))return;
    uint columns=((uint)resolution.x+7)/8,index=repairQueue[entry];
    uint2 sourceGroup=uint2(index%columns,index/columns);
    OriginalDepth(uint3(sourceGroup*uint2(8,16)+thread.xy,0));
}
[numthreads(8,16,1)]
void CSQueuedDepthLegacy(uint3 group:SV_GroupID,uint3 thread:SV_GroupThreadID){
    uint columns=((uint)resolution.x+7)/8,index=repairQueue[group.x];
    OriginalDepth(uint3(uint2(index%columns,index/columns)*uint2(8,16)+thread.xy,0));
}

void ResolveStereoColor(uint3 tid) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    uint packedDepth = atomicTargetDepth[tid.xy];
    if (packedDepth == 0xffffffffu)
        return;

    // Resolve once per TARGET pixel. Source-centered point writes quantize
    // texture motion to whole pixels and repeat the costly body classification.
    // The depth pass already selected the frontmost accepted world surface.
    float targetDepth = asfloat(packedDepth);
    float2 targetUV = ((float2)tid.xy + 0.5) / resolution;
    float3 targetPosition = float3(
        lerp(targetFovTanLeft, targetFovTanRight, targetUV.x) * targetDepth,
        lerp(targetFovTanUp, targetFovTanDown, targetUV.y) * targetDepth,
        -targetDepth);
    // poseDeltaMatrix is a rigid source -> target transform; invert its
    // rotation/translation without changing the depth-pass constant buffer.
    float3 translation = float3(poseDeltaMatrix[0][3],
        poseDeltaMatrix[1][3], poseDeltaMatrix[2][3]);
    float3 sourcePosition = mul(transpose((float3x3)poseDeltaMatrix),
        targetPosition - translation);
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
    float2 textureUV = lerp(sourceUV, 1.0 - sourceUV, sourceFlip);
    // Filter within the selected depth layer, not across a silhouette. A
    // regular bilinear lookup would mix the newly revealed background with
    // the foreground that occluded it in the source eye.
    float2 samplePixel = textureUV * resolution - 0.5;
    int2 basePixel = int2(floor(samplePixel));
    float2 fraction = frac(samplePixel);
    float4 colorSum = 0;
    float weightSum = 0;
    float bestError = 1e30;
    float4 bestColor = 0;
    int inset=StereoColorBorder();
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            int2 pixel = clamp(basePixel + int2(x,y), int2(0,0),
                int2(resolution) - 1);
            if(any(pixel<inset)||any(pixel>=int2(resolution)-inset))continue;
            if (nearFadeDepth > 0.5 && sourceBodyMvAvailable > 0.5
                && IsSourceBodyCore(pixel))
                continue;
            int2 depthPixel = clamp(int2(((float2)pixel + 0.5)
                / resolution * depthResolution), int2(0,0),
                int2(depthResolution) - 1);
            float sampleDepth = max(LinearizeDepth(sourceDepth[depthPixel])
                * depthScale, 0.001);
            float error = abs(sampleDepth - sourceLinearDepth)
                / max(sourceLinearDepth, 0.001);
            float4 sampleColor = sourceColor[pixel];
            if (error < bestError) {
                bestError = error;
                bestColor = sampleColor;
            }
            float weight = (x ? fraction.x : 1.0 - fraction.x)
                * (y ? fraction.y : 1.0 - fraction.y);
            // One-percent layer tolerance allows local depth quantization and
            // surface slope. Never blend a materially different depth layer.
            if (error <= 0.01) {
                colorSum += sampleColor * weight;
                weightSum += weight;
            }
        }
    }
    if (bestError == 1e30)
        return;
    float4 color = weightSum > 0.00001 ? colorSum / weightSum : bestColor;
    // Native history-first alpha is internal coverage, not game opacity.
    // Mark a successful stereo fill so CSNativeHands cannot refill it.
    if (debugMode > .5) color.a = 1;
    output[tid.xy] = color;
    if (edgeFadeWidth > 0.5)
        InterlockedOr(ownershipMask[tid.xy], 2u);
}
[numthreads(8,16,1)]void CSColor(uint3 tid:SV_DispatchThreadID){ResolveStereoColor(tid);}
[numthreads(8,16,1)]void CSQueuedColor(uint3 group:SV_GroupID,uint3 thread:SV_GroupThreadID){
    if(workArgs.Load(16)!=0){ResolveStereoColor(uint3(group.xy*uint2(8,16)+thread.xy,0));return;}
    uint entry=group.x+group.y*65535;
    if(entry>=workArgs.Load(12))return;
    uint columns=((uint)resolution.x+7)/8,index=repairQueue[entry];
    ResolveStereoColor(uint3(uint2(index%columns,index/columns)*uint2(8,16)+thread.xy,0));
}
)";

// Compact, low-bandwidth transition recorder. Each output is a 2x2 atlas at
// one-eighth linear resolution: native target, generated warp, current other
// eye, then an ownership diagnostic. The diagnostic RGB channels are world
// winner, current-body winner, and previous-same-eye body respectively; alpha
// records any current-other-eye world coverage.
static const char* s_afwCaptureAtlasShaderHLSL = R"(
Texture2D<float4> nativeTarget : register(t0);
Texture2D<float4> generatedWarp : register(t1);
Texture2D<float4> currentOtherEye : register(t2);
Texture2D<uint> ownershipMask : register(t3);
RWTexture2D<float4> captureAtlas : register(u0);
SamplerState linearClamp : register(s0);

cbuffer CaptureAtlasParams : register(b0) {
    uint2 sourceResolution;
    uint2 tileResolution;
    uint motionActive;
    uint outputEye;
    uint2 padding;
};

[numthreads(8,8,1)]
void CSMain(uint3 tid : SV_DispatchThreadID) {
    uint2 atlasResolution = tileResolution * 2;
    if (any(tid.xy >= atlasResolution))
        return;

    uint2 quadrant = tid.xy / tileResolution;
    uint2 localPixel = tid.xy - quadrant * tileResolution;
    float2 uv = ((float2)localPixel + 0.5) / (float2)tileResolution;
    uint2 sourcePixel = min((uint2)(uv * (float2)sourceResolution),
        sourceResolution - 1);

    float4 value;
    if (quadrant.y == 0 && quadrant.x == 0) {
        value = nativeTarget.SampleLevel(linearClamp, uv, 0);
    } else if (quadrant.y == 0 && quadrant.x == 1) {
        value = generatedWarp.SampleLevel(linearClamp, uv, 0);
    } else if (quadrant.y == 1 && quadrant.x == 0) {
        value = currentOtherEye.SampleLevel(linearClamp, uv, 0);
    } else {
        uint mask = ownershipMask[sourcePixel];
        value = float4(
            (mask & 2u) != 0u ? 1.0 : 0.0,
            (mask & 8u) != 0u ? 1.0 : 0.0,
            (mask & 16u) != 0u ? 1.0 : 0.0,
            (mask & 1u) != 0u ? 1.0 : 0.0);
        // A dim motion-state floor makes accidental stationary/moving atlas
        // mixups visible without obscuring the ownership channels.
        if (motionActive != 0u)
            value.rgb = max(value.rgb, float3(0.08, 0.08, 0.08));
    }
    captureAtlas[tid.xy] = value;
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
	case DXGI_FORMAT_R8_UINT:
	case DXGI_FORMAT_R8_UNORM:
		return 1;
	case DXGI_FORMAT_R16G16B16A16_FLOAT:
		return 8;
	case DXGI_FORMAT_R8G8B8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
	case DXGI_FORMAT_R16G16_FLOAT:
	case DXGI_FORMAT_R32_FLOAT:
	case DXGI_FORMAT_R32_UINT:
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

bool EnsureAFWReadbackTexture(ID3D11Device* device, ID3D11Texture2D* source,
	ID3D11Texture2D** readback)
{
	if (!device || !source || !readback)
		return false;
	D3D11_TEXTURE2D_DESC sourceDesc = {};
	source->GetDesc(&sourceDesc);
	if (sourceDesc.ArraySize != 1 || sourceDesc.MipLevels != 1
	    || sourceDesc.SampleDesc.Count != 1
	    || AFWBytesPerPixel(sourceDesc.Format) == 0)
		return false;

	if (*readback) {
		D3D11_TEXTURE2D_DESC existingDesc = {};
		(*readback)->GetDesc(&existingDesc);
		if (existingDesc.Width == sourceDesc.Width
		    && existingDesc.Height == sourceDesc.Height
		    && existingDesc.Format == sourceDesc.Format)
			return true;
		(*readback)->Release();
		*readback = nullptr;
	}

	D3D11_TEXTURE2D_DESC desc = sourceDesc;
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	desc.MiscFlags = 0;
	return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, readback))
	    && *readback;
}

bool QueueAFWReadbackTexture(ID3D11Device* device,
	ID3D11DeviceContext* context, ID3D11Texture2D* source,
	ID3D11Texture2D** readback)
{
	if (!context || !EnsureAFWReadbackTexture(device, source, readback))
		return false;
	context->CopyResource(*readback, source);
	return true;
}

bool SaveAFWReadbackTexture(ID3D11DeviceContext* context,
	ID3D11Texture2D* readback, const std::filesystem::path& folder,
	const char* stem, bool writeBitmap)
{
	if (!context || !readback)
		return false;
	D3D11_TEXTURE2D_DESC desc = {};
	readback->GetDesc(&desc);
	const uint32_t bytesPerPixel = AFWBytesPerPixel(desc.Format);
	if (bytesPerPixel == 0)
		return false;

	D3D11_MAPPED_SUBRESOURCE mapped = {};
	const HRESULT hr = context->Map(readback, 0, D3D11_MAP_READ, 0, &mapped);
	if (FAILED(hr)) {
		OOVR_LOGF("AFW SEQUENCE: readback map failed for %s hr=0x%08X",
		    stem, static_cast<unsigned>(hr));
		return false;
	}

	AFWTextureDumpHeader header = {};
	memcpy(header.magic, "AFWTEX1", 7);
	header.version = 1;
	header.headerBytes = sizeof(header);
	header.width = desc.Width;
	header.height = desc.Height;
	header.dxgiFormat = static_cast<uint32_t>(desc.Format);
	header.bytesPerPixel = bytesPerPixel;
	header.packedRowBytes = desc.Width * bytesPerPixel;

	bool ok = true;
	std::ofstream raw(folder / (std::string(stem) + ".afwtex"),
	    std::ios::binary);
	if (!raw) {
		ok = false;
	} else {
		raw.write(reinterpret_cast<const char*>(&header), sizeof(header));
		for (uint32_t y = 0; y < desc.Height; ++y) {
			const char* row = reinterpret_cast<const char*>(mapped.pData)
			    + static_cast<size_t>(y) * mapped.RowPitch;
			raw.write(row, header.packedRowBytes);
		}
		ok = raw.good();
	}
	if (writeBitmap && (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM
	    || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)) {
		ok = WriteAFWBitmap(folder / (std::string(stem) + ".bmp"),
		    static_cast<const uint8_t*>(mapped.pData), desc.Width,
		    desc.Height, mapped.RowPitch) && ok;
	}
	context->Unmap(readback, 0);
	return ok;
}

enum AFWFullTextureIndex : uint32_t {
	AFW_SOURCE_COLOR = 0,
	AFW_SOURCE_DEPTH,
	AFW_SOURCE_MOTION,
	AFW_SOURCE_CAMERA_MOTION,
	AFW_SOURCE_FP_MASK,
	AFW_NATIVE_COLOR,
	AFW_NATIVE_DEPTH,
	AFW_NATIVE_MOTION,
	AFW_NATIVE_CAMERA_MOTION,
	AFW_NATIVE_FP_MASK,
	AFW_OTHER_COLOR,
	AFW_OTHER_DEPTH,
	AFW_OTHER_MOTION,
	AFW_OTHER_CAMERA_MOTION,
	AFW_OTHER_FP_MASK,
	AFW_WARP_COLOR,
	AFW_WARP_MOTION,
	AFW_WARP_DEPTH,
	AFW_OWNERSHIP,
	AFW_FULL_TEXTURE_COUNT
};

const char* const kAFWFullTextureNames[AFW_FULL_TEXTURE_COUNT] = {
	"source_color", "source_depth", "source_motion_vectors",
	"source_camera_motion_vectors", "source_first_person_mask",
	"native_target_color",
	"native_target_depth", "native_target_motion_vectors",
	"native_target_camera_motion_vectors", "native_target_first_person_mask",
	"current_other_eye_color",
	"current_other_eye_depth", "current_other_eye_motion_vectors",
	"current_other_eye_camera_motion_vectors", "current_other_eye_first_person_mask",
	"warped_output",
	"warped_output_motion_vectors", "warped_output_depth",
	"stereo_ownership"
};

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

bool ASWProvider::ShouldRenderNativeCaptureFrame(const XrPosef targetPoses[2])
{
	if (m_afwCaptureComplete || !m_ready || m_paused
	    || !oovr_global_configuration.ASWCaptureEnabled()
	    || m_publishedSlot < 0 || !targetPoses)
		return false;
	if (oovr_global_configuration.ASWDebugMode() != 0) {
		OOVR_LOG("AFW CAPTURE v9: disable aswDebugMode before recording an oracle comparison");
		m_afwCaptureComplete = true;
		return false;
	}
	if (!oovr_global_configuration.DlssEnabled() && (oovr_global_configuration.DlaaEnabled()
	    || oovr_global_configuration.FsrEnabled() || oovr_global_configuration.FsrNativeAA())) {
		OOVR_LOG("AFW CAPTURE v9: supported capture modes are AFW-only or AFW+DLSS; not recording this upscaler");
		m_afwCaptureComplete = true; return false;
	}

	constexpr uint64_t kCaptureWarmupNs = 10'000'000'000ull;
	const uint64_t nowNs = static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::nanoseconds>(
	        std::chrono::steady_clock::now().time_since_epoch()).count());
	if (m_afwCaptureNativeFrameArmed) {
		if (nowNs > m_afwCaptureEligibleAtNs + 60'000'000'000ull) {
			OOVR_LOG("AFW CAPTURE v9: timed out without a complete burst; not saved");
			m_afwCaptureComplete = true; m_afwCaptureNativeFrameArmed = false;
			ReleaseAFWCaptureResources(); return false;
		}
		return true;
	}
	if (m_afwCaptureEligibleAtNs == 0) {
		m_afwCaptureEligibleAtNs = nowNs + kCaptureWarmupNs;
		OOVR_LOG("AFW CAPTURE: gameplay resumed; warming up for 10 seconds before motion capture");
		return false;
	}
	if (nowNs < m_afwCaptureEligibleAtNs)
		return false;

	m_afwCaptureNativeFrameArmed = true;
	m_afwSequenceState = 1;
	OOVR_LOG("AFW CAPTURE v9: full temporal recorder armed after ten-second warmup; remain still briefly, then strafe");
	return true;
}

bool ASWProvider::CreateAFWCaptureResources(ID3D11Device* device)
{
	static_assert(kAFWFullTextureCount == AFW_FULL_TEXTURE_COUNT);
	if (!device || !m_stereoOwnership) return false;
	if (m_afwTemporalCapacity) return true;

	ID3D11Texture2D* prototypes[kAFWFullTextureCount] = {
		ColorTexture(0,0), m_cachedDepth[0][0], m_cachedMV[0][0],
		m_cachedCameraMV[0][0], m_cachedFPMask[0][0],
		ColorTexture(0,0),
		m_cachedDepth[0][0], m_cachedMV[0][0], m_cachedCameraMV[0][0],
		m_cachedFPMask[0][0], ColorTexture(0,0), m_cachedDepth[0][0],
		m_cachedMV[0][0], m_cachedCameraMV[0][0], m_cachedFPMask[0][0],
		m_warpedOutput[0],
		m_warpMotionOutput[0], m_warpDepthOutput[0], m_stereoOwnership
	};
	uint64_t bytesPerFrame = 0;
	for (auto* texture : prototypes) {
		D3D11_TEXTURE2D_DESC d = {};
		if (!texture) { ReleaseAFWCaptureResources(); return false; }
		texture->GetDesc(&d);
		bytesPerFrame += uint64_t(d.Width) * d.Height * AFWBytesPerPixel(d.Format);
	}
	// Conservatively include two actual upscaler input/output sets, driver row
	// padding and allocation overhead. Never allocate an unbounded movie in RAM.
	const bool upscalerExpected = oovr_global_configuration.DlssEnabled();
	if (upscalerExpected)
		bytesPerFrame += uint64_t(m_eyeWidth) * m_eyeHeight * 32
		    + uint64_t(m_outputWidth) * m_outputHeight * 16;
	bytesPerFrame = bytesPerFrame * 5 / 4;
	MEMORYSTATUSEX memory = {}; memory.dwLength = sizeof(memory);
	if (!GlobalMemoryStatusEx(&memory)) return false;
	std::error_code spaceError;
	const auto space = std::filesystem::space(AFWCaptureRoot().parent_path(), spaceError);
	const auto plan = afw_capture::PlanBuffers(bytesPerFrame, memory.ullAvailPhys,
	    spaceError ? 0 : space.available, upscalerExpected ? kAFWFullSnapshotCount : 8u);
	m_afwTemporalCapacity = plan.capacity;
	m_afwTemporalPreFrames = plan.preFrames;
	OOVR_LOGF("AFW CAPTURE v9: budget render=%ux%u output=%ux%u frame=%.1f MiB availableRAM=%.2f GiB RAMbudget=%.2f GiB diskBudget=%.2f GiB diskError=%d capacity=%u pre=%u",
	    m_eyeWidth, m_eyeHeight, m_outputWidth, m_outputHeight,
	    double(bytesPerFrame) / (1ull << 20), double(memory.ullAvailPhys) / (1ull << 30),
	    double(plan.memoryBudget) / (1ull << 30), double(plan.diskBudget) / (1ull << 30),
	    spaceError.value(), plan.capacity, plan.preFrames);
	if (!m_afwTemporalCapacity || spaceError) {
		OOVR_LOG("AFW CAPTURE: insufficient memory/disk for 8 full frames (4 stationary + 4 motion); not recording");
		ReleaseAFWCaptureResources(); return false;
	}
	const auto& upPrototype = m_captureUpscaleLatest[0].valid
	    ? m_captureUpscaleLatest[0] : m_captureUpscaleLatest[1];
	for (uint32_t snapshot = 0; snapshot < m_afwTemporalCapacity; ++snapshot) {
		for (uint32_t texture = 0; texture < kAFWFullTextureCount; ++texture) {
			if (!EnsureAFWReadbackTexture(device, prototypes[texture],
			        &m_afwFullSnapshots[snapshot].textures[texture])) {
				OOVR_LOGF("AFW CAPTURE: full readback allocation %u/%u failed",
				    snapshot, texture);
				ReleaseAFWCaptureResources();
				return false;
			}
		}
		for (auto& up : m_afwFullSnapshots[snapshot].upscale)
			for (uint32_t t = 0; t < 5; ++t)
				if (upPrototype.textures[t] && !EnsureAFWReadbackTexture(device,
				        upPrototype.textures[t], &up.textures[t])) {
					ReleaseAFWCaptureResources(); return false;
				}
	}
	OOVR_LOGF("AFW CAPTURE v9: ready, %u consecutive full frames (%u stationary + %u motion), estimated %.2f GiB; strafe after a short stationary pause",
	    m_afwTemporalCapacity, m_afwTemporalPreFrames, m_afwTemporalCapacity - m_afwTemporalPreFrames,
	    double(bytesPerFrame * m_afwTemporalCapacity) / (1ull << 30));
	return true;
}

void ASWProvider::ReleaseAFWCaptureResources()
{
	for (uint32_t i = 0; i < kAFWSequenceFrameCount; ++i) {
		if (m_afwSequenceFrames[i].atlasReadback) {
			m_afwSequenceFrames[i].atlasReadback->Release();
			m_afwSequenceFrames[i].atlasReadback = nullptr;
		}
		m_afwSequenceFrames[i].valid = false;
	}
	for (uint32_t snapshot = 0; snapshot < kAFWFullSnapshotCount; ++snapshot) {
		for (uint32_t texture = 0; texture < kAFWFullTextureCount; ++texture) {
			if (m_afwFullSnapshots[snapshot].textures[texture]) {
				m_afwFullSnapshots[snapshot].textures[texture]->Release();
				m_afwFullSnapshots[snapshot].textures[texture] = nullptr;
			}
		}
		m_afwFullSnapshots[snapshot].valid = false;
		for (auto& up : m_afwFullSnapshots[snapshot].upscale) {
			for (auto*& texture : up.textures) {
				if (texture) texture->Release();
				texture = nullptr;
			}
			up.valid = false;
		}
	}
	for (auto& up : m_captureUpscaleLatest) {
		for (auto*& texture : up.textures) {
			if (texture) texture->Release();
			texture = nullptr;
		}
		up.valid = false;
	}
	m_afwPendingSnapshot = -1;
	m_afwTemporalCapacity = m_afwTemporalWrite = m_afwTemporalCount = 0;
	m_afwTemporalPreFrames = 0;
	m_afwTemporalPost = 0;
	m_afwTemporalTriggered = m_afwTemporalDumpPending = false;
	if (m_uavAFWCaptureAtlas) {
		m_uavAFWCaptureAtlas->Release();
		m_uavAFWCaptureAtlas = nullptr;
	}
	if (m_afwCaptureAtlas) {
		m_afwCaptureAtlas->Release();
		m_afwCaptureAtlas = nullptr;
	}
	m_afwCaptureTileWidth = 0;
	m_afwCaptureTileHeight = 0;
}

bool ASWProvider::QueueAFWSequenceAtlas(uint32_t slot, uint32_t phase,
	int sourceSlot, int sourceEye, int outputEye, int nativeTargetSlot,
	ID3D11DeviceContext* context, bool motionActive)
{
	(void)sourceSlot;
	(void)sourceEye;
	if (!context || slot >= kAFWSequenceFrameCount || outputEye < 0
	    || outputEye > 1 || nativeTargetSlot < 0
	    || nativeTargetSlot >= static_cast<int>(kCacheSlotCount)
	    || !m_afwCaptureAtlas || !m_uavAFWCaptureAtlas
	    || !m_srvWarpedOutput[outputEye] || !m_srvStereoOwnership)
		return false;

	AFWCaptureAtlasConstants cb = {};
	cb.sourceResolution[0] = m_eyeWidth;
	cb.sourceResolution[1] = m_eyeHeight;
	cb.tileResolution[0] = m_afwCaptureTileWidth;
	cb.tileResolution[1] = m_afwCaptureTileHeight;
	cb.motionActive = motionActive ? 1u : 0u;
	cb.outputEye = static_cast<uint32_t>(outputEye);
	D3D11_MAPPED_SUBRESOURCE mapped = {};
	HRESULT hr = context->Map(m_afwCaptureAtlasConstants, 0,
	    D3D11_MAP_WRITE_DISCARD, 0, &mapped);
	if (FAILED(hr))
		return false;
	memcpy(mapped.pData, &cb, sizeof(cb));
	context->Unmap(m_afwCaptureAtlasConstants, 0);

	const int currentOtherEye = 1 - outputEye;
	ID3D11ShaderResourceView* srvs[4] = {
		ColorView(nativeTargetSlot,outputEye), m_srvWarpedOutput[outputEye],
		ColorView(nativeTargetSlot,currentOtherEye), m_srvStereoOwnership
	};
	context->CSSetShader(m_afwCaptureAtlasCS, nullptr, 0);
	context->CSSetShaderResources(0, 4, srvs);
	context->CSSetUnorderedAccessViews(0, 1, &m_uavAFWCaptureAtlas, nullptr);
	context->CSSetConstantBuffers(0, 1, &m_afwCaptureAtlasConstants);
	context->CSSetSamplers(0, 1, &m_linearSampler);
	context->Dispatch((m_afwCaptureTileWidth * 2 + 7) / 8,
	    (m_afwCaptureTileHeight * 2 + 7) / 8, 1);
	ID3D11ShaderResourceView* nullSrvs[4] = {};
	ID3D11UnorderedAccessView* nullUav = nullptr;
	context->CSSetShaderResources(0, 4, nullSrvs);
	context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
	context->CSSetShader(nullptr, nullptr, 0);

	if (!QueueAFWReadbackTexture(m_device, context, m_afwCaptureAtlas,
	        &m_afwSequenceFrames[slot].atlasReadback))
		return false;
	AFWSequenceFrame& frame = m_afwSequenceFrames[slot];
	frame.valid = true;
	frame.phase = phase;
	frame.serial = ++m_afwSequenceSerial;
	frame.outputEye = outputEye;
	frame.locomotionMagnitude = sqrtf(m_locoX * m_locoX
	    + m_locoY * m_locoY + m_locoZ * m_locoZ);
	frame.locomotionYaw = m_locoYaw;
	frame.bodyMotionActive = motionActive;
	return true;
}

bool ASWProvider::QueueAFWFullSnapshot(uint32_t snapshotIndex, uint32_t phase,
	int sourceSlot, int sourceEye, int outputEye, int nativeTargetSlot,
	ID3D11DeviceContext* context, const XrPosef& targetPose,
	const XrFovf& targetFov, const WarpConstants& constants,
	bool motionActive)
{
	if (!context || snapshotIndex >= kAFWFullSnapshotCount
	    || sourceSlot < 0 || sourceSlot >= static_cast<int>(kCacheSlotCount)
	    || nativeTargetSlot < 0
	    || nativeTargetSlot >= static_cast<int>(kCacheSlotCount)
	    || sourceEye < 0 || sourceEye > 1 || outputEye < 0 || outputEye > 1)
		return false;
	const int otherEye = 1 - outputEye;
	ID3D11Texture2D* sources[kAFWFullTextureCount] = {
		ColorTexture(sourceSlot,sourceEye), m_cachedDepth[sourceSlot][sourceEye],
		m_cachedMV[sourceSlot][sourceEye], m_cachedCameraMV[sourceSlot][sourceEye],
		m_cachedFPMask[sourceSlot][sourceEye],
		ColorTexture(nativeTargetSlot,outputEye),
		m_cachedDepth[nativeTargetSlot][outputEye],
		m_cachedMV[nativeTargetSlot][outputEye],
		m_cachedCameraMV[nativeTargetSlot][outputEye],
		m_cachedFPMask[nativeTargetSlot][outputEye],
		ColorTexture(nativeTargetSlot,otherEye),
		m_cachedDepth[nativeTargetSlot][otherEye],
		m_cachedMV[nativeTargetSlot][otherEye],
		m_cachedCameraMV[nativeTargetSlot][otherEye],
		m_cachedFPMask[nativeTargetSlot][otherEye],
		m_warpedOutput[outputEye], m_warpMotionOutput[outputEye],
		m_warpDepthOutput[outputEye], m_stereoOwnership
	};
	AFWFullSnapshot& snapshot = m_afwFullSnapshots[snapshotIndex];
	bool ok = true;
	for (uint32_t i = 0; i < kAFWFullTextureCount; ++i)
		ok = QueueAFWReadbackTexture(m_device, context, sources[i],
		    &snapshot.textures[i]) && ok;

	snapshot.valid = ok;
	snapshot.phase = phase;
	snapshot.serial = ++m_afwSequenceSerial;
	snapshot.sourceEye = sourceEye;
	snapshot.outputEye = outputEye;
	snapshot.currentOtherEye = otherEye;
	snapshot.sourceFlipV = m_slotSourceFlipV[sourceSlot][sourceEye];
	snapshot.nativeTargetFlipV = m_slotSourceFlipV[nativeTargetSlot][outputEye];
	snapshot.currentOtherFlipV = m_slotSourceFlipV[nativeTargetSlot][otherEye];
	snapshot.sourceHasMotionVectors = m_slotHasMV[sourceSlot][sourceEye];
	snapshot.sourceHasCameraMotionVectors =
	    m_slotHasCameraMV[sourceSlot][sourceEye];
	snapshot.nativeTargetHasMotionVectors =
	    m_slotHasMV[nativeTargetSlot][outputEye];
	snapshot.nativeTargetHasCameraMotionVectors =
	    m_slotHasCameraMV[nativeTargetSlot][outputEye];
	snapshot.currentOtherHasMotionVectors =
	    m_slotHasMV[nativeTargetSlot][otherEye];
	snapshot.currentOtherHasCameraMotionVectors =
	    m_slotHasCameraMV[nativeTargetSlot][otherEye];
	snapshot.sourceHasFirstPersonMask =
	    m_slotHasFPMask[sourceSlot][sourceEye];
	snapshot.nativeTargetHasFirstPersonMask =
	    m_slotHasFPMask[nativeTargetSlot][outputEye];
	snapshot.currentOtherHasFirstPersonMask =
	    m_slotHasFPMask[nativeTargetSlot][otherEye];
	// Allocated/stale textures are not evidence that this frame has masks.
	snapshot.valid = snapshot.valid && snapshot.sourceHasFirstPersonMask
	    && snapshot.nativeTargetHasFirstPersonMask && snapshot.currentOtherHasFirstPersonMask;
	snapshot.upscalerExpected = oovr_global_configuration.DlssEnabled();
	snapshot.bodyMotionActive = motionActive;
	snapshot.sourceDisplayTime = m_slotDisplayTime[sourceSlot];
	snapshot.nativeTargetDisplayTime = m_slotDisplayTime[nativeTargetSlot];
	snapshot.sourceGeneration = m_slotGeneration[sourceSlot];
	snapshot.targetGeneration = m_slotGeneration[nativeTargetSlot];
	memcpy(snapshot.jitter[0], m_slotJitter[sourceSlot][sourceEye], sizeof(snapshot.jitter[0]));
	memcpy(snapshot.jitter[1], m_slotJitter[nativeTargetSlot][outputEye], sizeof(snapshot.jitter[1]));
	memcpy(snapshot.jitter[2], m_slotJitter[nativeTargetSlot][otherEye], sizeof(snapshot.jitter[2]));
	snapshot.cameras[0] = m_captureCamera[sourceSlot][sourceEye];
	snapshot.cameras[1] = m_captureCamera[nativeTargetSlot][outputEye];
	snapshot.cameras[2] = m_captureCamera[nativeTargetSlot][otherEye];
	for (auto& up : snapshot.upscale) {
		up.valid = false; up.present = 0; up.params = {}; up.generation = 0;
	}
	const auto& nativeUp = m_captureUpscaleLatest[otherEye];
	if (snapshot.upscalerExpected && nativeUp.valid && nativeUp.generation == snapshot.targetGeneration) {
		auto& up = snapshot.upscale[otherEye];
		up.params = nativeUp.params; up.generation = nativeUp.generation;
		up.present = nativeUp.present; up.valid = true;
		for (uint32_t i = 0; i < 5; ++i)
			if ((up.present & (1u << i)) && !QueueAFWReadbackTexture(m_device,
			        context, nativeUp.textures[i], &up.textures[i])) up.valid = false;
	}
	snapshot.sourcePose = m_slotPose[sourceSlot][sourceEye];
	snapshot.nativeTargetPose = m_slotPose[nativeTargetSlot][outputEye];
	snapshot.currentOtherPose = m_slotPose[nativeTargetSlot][otherEye];
	snapshot.warpTargetPose = targetPose;
	snapshot.sourceFov = m_slotFov[sourceSlot][sourceEye];
	snapshot.nativeTargetFov = m_slotFov[nativeTargetSlot][outputEye];
	snapshot.currentOtherFov = m_slotFov[nativeTargetSlot][otherEye];
	snapshot.warpTargetFov = targetFov;
	snapshot.locomotion[0] = m_locoX;
	snapshot.locomotion[1] = m_locoY;
	snapshot.locomotion[2] = m_locoZ;
	snapshot.locomotionYaw = m_locoYaw;
	snapshot.warpConstants = constants;
	if (m_lastStereoConstantsValid[outputEye]) {
		snapshot.stereoWorldConstants = m_lastStereoWorldConstants[outputEye];
		snapshot.stereoBodyConstants = m_lastStereoBodyConstants[outputEye];
	}
	return ok;
}

bool ASWProvider::DumpAFWFullSnapshot(ID3D11DeviceContext* context, uint32_t index,
    const std::filesystem::path& folder, const std::string& phase, bool writeBitmaps)
{
	if (index >= kAFWFullSnapshotCount || !m_afwFullSnapshots[index].valid) return false;
	auto& snapshot = m_afwFullSnapshots[index];
	std::error_code error;
	std::filesystem::create_directories(folder, error);
	if (error) return false;
	bool ok = true;
	for (uint32_t i = 0; i < kAFWFullTextureCount; ++i) {
		const bool bitmap = writeBitmaps && (i == AFW_SOURCE_COLOR || i == AFW_NATIVE_COLOR
		    || i == AFW_OTHER_COLOR || i == AFW_WARP_COLOR);
		ok = SaveAFWReadbackTexture(context, snapshot.textures[i],
		    folder, kAFWFullTextureNames[i], bitmap) && ok;
	}
	auto writeBinary = [&](const char* name, const WarpConstants& value) {
		std::ofstream file(folder / name, std::ios::binary);
		if (file)
			file.write(reinterpret_cast<const char*>(&value), sizeof(value));
		return file.good();
	};
	ok = writeBinary("warp_constants.bin", snapshot.warpConstants) && ok;
	ok = writeBinary("stereo_world_constants.bin",
	    snapshot.stereoWorldConstants) && ok;
	ok = writeBinary("stereo_body_constants.bin",
	    snapshot.stereoBodyConstants) && ok;

	std::ofstream manifest(folder / "manifest.json");
	if (!manifest) {
		return false;
	}
	manifest << std::setprecision(10);
	auto pose = [&manifest](const XrPosef& p) {
		manifest << "{\"orientation\":[" << p.orientation.x << ','
		    << p.orientation.y << ',' << p.orientation.z << ','
		    << p.orientation.w << "],\"position\":[" << p.position.x
		    << ',' << p.position.y << ',' << p.position.z << "]}";
	};
	auto fov = [&manifest](const XrFovf& f) {
		manifest << '[' << f.angleLeft << ',' << f.angleRight << ','
		    << f.angleUp << ',' << f.angleDown << ']';
	};
	manifest << "{\n  \"formatVersion\": 9,\n"
	    << "  \"playerMaskContract\": \"lighting-player-v1\",\n"
	    << "  \"upscalerExpected\": " << (snapshot.upscalerExpected ? "true" : "false") << ",\n"
	    << "  \"captureTrigger\": \"locomotionTransitionNativeOracle\",\n"
	    << "  \"nativeTargetFreshlyRendered\": true,\n"
	    << "  \"phase\": \"" << phase << "\",\n"
	    << "  \"serial\": " << snapshot.serial << ",\n"
	    << "  \"sourceEye\": " << snapshot.sourceEye << ",\n"
	    << "  \"outputEye\": " << snapshot.outputEye << ",\n"
	    << "  \"currentOtherEye\": " << snapshot.currentOtherEye << ",\n"
	    << "  \"sourceDisplayTime\": " << snapshot.sourceDisplayTime << ",\n"
	    << "  \"nativeTargetDisplayTime\": " << snapshot.nativeTargetDisplayTime << ",\n"
	    << "  \"sourceHasMotionVectors\": " << (snapshot.sourceHasMotionVectors ? "true" : "false") << ",\n"
	    << "  \"sourceHasCameraMotionVectors\": " << (snapshot.sourceHasCameraMotionVectors ? "true" : "false") << ",\n"
	    << "  \"nativeTargetHasMotionVectors\": " << (snapshot.nativeTargetHasMotionVectors ? "true" : "false") << ",\n"
	    << "  \"nativeTargetHasCameraMotionVectors\": " << (snapshot.nativeTargetHasCameraMotionVectors ? "true" : "false") << ",\n"
	    << "  \"currentOtherEyeHasMotionVectors\": " << (snapshot.currentOtherHasMotionVectors ? "true" : "false") << ",\n"
	    << "  \"currentOtherEyeHasCameraMotionVectors\": " << (snapshot.currentOtherHasCameraMotionVectors ? "true" : "false") << ",\n"
	    << "  \"sourceHasFirstPersonMask\": " << (snapshot.sourceHasFirstPersonMask ? "true" : "false") << ",\n"
	    << "  \"nativeTargetHasFirstPersonMask\": " << (snapshot.nativeTargetHasFirstPersonMask ? "true" : "false") << ",\n"
	    << "  \"currentOtherEyeHasFirstPersonMask\": " << (snapshot.currentOtherHasFirstPersonMask ? "true" : "false") << ",\n"
	    << "  \"sourceFlipV\": " << (snapshot.sourceFlipV ? "true" : "false") << ",\n"
	    << "  \"nativeTargetFlipV\": " << (snapshot.nativeTargetFlipV ? "true" : "false") << ",\n"
	    << "  \"currentOtherEyeFlipV\": " << (snapshot.currentOtherFlipV ? "true" : "false") << ",\n"
	    << "  \"bodyMotionActive\": " << (snapshot.bodyMotionActive ? "true" : "false") << ",\n"
	    << "  \"sourcePose\": ";
	pose(snapshot.sourcePose);
	manifest << ",\n  \"sourceFovRadians\": ";
	fov(snapshot.sourceFov);
	manifest << ",\n  \"nativeTargetRenderPose\": ";
	pose(snapshot.nativeTargetPose);
	manifest << ",\n  \"nativeTargetRenderFovRadians\": ";
	fov(snapshot.nativeTargetFov);
	manifest << ",\n  \"currentOtherEyeRenderPose\": ";
	pose(snapshot.currentOtherPose);
	manifest << ",\n  \"currentOtherEyeRenderFovRadians\": ";
	fov(snapshot.currentOtherFov);
	manifest << ",\n  \"warpTargetPose\": ";
	pose(snapshot.warpTargetPose);
	manifest << ",\n  \"warpTargetFovRadians\": ";
	fov(snapshot.warpTargetFov);

	auto array = [&manifest](const float* values, uint32_t count) {
		manifest << '[';
		for (uint32_t i = 0; i < count; ++i) { if (i) manifest << ','; manifest << values[i]; }
		manifest << ']';
	};
	manifest << ",\n  \"sourceGeneration\": " << snapshot.sourceGeneration
	    << ",\n  \"targetGeneration\": " << snapshot.targetGeneration
	    << ",\n  \"sourceJitterPixels\": "; array(snapshot.jitter[0], 2);
	manifest << ",\n  \"nativeTargetJitterPixels\": "; array(snapshot.jitter[1], 2);
	manifest << ",\n  \"currentOtherEyeJitterPixels\": "; array(snapshot.jitter[2], 2);
	manifest << ",\n  \"rendererCameras\": [";
	for (uint32_t i = 0; i < 3; ++i) {
		if (i) manifest << ',';
		const auto& c = snapshot.cameras[i];
		manifest << "{\"validBits\":" << c.valid << ",\"currentVP\":";
		array(c.currentVP, 16);
		manifest << ",\"previousVP\":"; array(c.previousVP, 16);
		manifest << ",\"cameraClipToClip\":"; array(c.cameraClipToClip, 16);
		manifest << ",\"geometryValidBits\":" << c.geometryValid << ",\"view\":";
		array(c.view, 16);
		manifest << ",\"actorPosition\":"; array(c.actorPosition, 3);
		manifest << ",\"cameraPosition\":"; array(c.cameraPosition, 3);
		manifest << ",\"originDelta\":"; array(c.originDelta, 3);
		manifest << '}';
	}
	manifest << ']';
	manifest << ",\n  \"upscalerDispatches\": [";
	const char* upNames[5] = { "color", "motion", "depth", "bias", "output" };
	for (uint32_t eye = 0; eye < 2; ++eye) {
		if (eye) manifest << ',';
		const auto& up = snapshot.upscale[eye]; const auto& p = up.params;
		manifest << "{\"eye\":" << eye << ",\"valid\":" << (up.valid ? "true" : "false")
		    << ",\"generation\":" << up.generation << ",\"presentBits\":" << up.present
		    << ",\"kind\":" << p.kind << ",\"temporalAFW\":" << p.temporalAFW
		    << ",\"featureFlags\":" << p.featureFlags << ",\"handleIndex\":" << p.handleIndex
		    << ",\"preset\":" << p.preset << ",\"model\":" << p.model
		    << ",\"dispatchOK\":" << p.dispatchOK << ",\"reset\":" << p.reset
		    << ",\"jitterPixels\":"; array(p.jitter, 2);
		manifest << ",\"mvScale\":"; array(p.mvScale, 2);
		manifest << ",\"deltaTimeMs\":" << p.deltaTimeMs
		    << ",\"renderSize\":[" << p.renderW << ',' << p.renderH << ']'
		    << ",\"outputSize\":[" << p.outputW << ',' << p.outputH << ']'
		    << ",\"nearZ\":" << p.nearZ << ",\"farZ\":" << p.farZ
		    << ",\"sharpness\":" << p.sharpness << '}';
		for (uint32_t t = 0; t < 5; ++t) {
			if (!(up.present & (1u << t))) continue;
			const std::string name = "upscale_eye" + std::to_string(eye) + "_" + upNames[t];
			ok = SaveAFWReadbackTexture(context, up.textures[t], folder, name.c_str(),
			    writeBitmaps && (t == 0 || t == 4)) && ok;
		}
	}
	manifest << ']';

	manifest << ",\n  \"locomotionDeltaGameUnits\": ["
	    << snapshot.locomotion[0] << ',' << snapshot.locomotion[1] << ','
	    << snapshot.locomotion[2] << "],\n"
	    << "  \"locomotionYawRadians\": " << snapshot.locomotionYaw << ",\n"
	    << "  \"warpSlotFraction\": " << m_slotFraction << ",\n"
	    << "  \"constantsFile\": \"warp_constants.bin\",\n"
	    << "  \"shaderFile\": \"../warp_shader.hlsl\"\n}\n";
	ok = manifest.good() && ok;
	return ok;
}

bool ASWProvider::DumpAFWSequenceCapture(ID3D11DeviceContext* context)
{
	if (!context)
		return false;
	const std::filesystem::path folder = AFWCaptureRoot()
	    / ("Transition-" + AFWCaptureTimestamp());
	std::error_code error;
	std::filesystem::create_directories(folder, error);
	if (error) {
		OOVR_LOGF("AFW CAPTURE: failed to create %s: %s",
		    folder.string().c_str(), error.message().c_str());
		return false;
	}
	OOVR_LOGF("AFW CAPTURE: transition complete; saving to %s",
	    folder.string().c_str());

	std::vector<uint32_t> order;
	for (uint32_t i = 0; i < kAFWSequencePreFrames; ++i)
		order.push_back((m_afwSequencePreWrite + i) % kAFWSequencePreFrames);
	for (uint32_t i = 0; i < kAFWSequenceOnsetFrames; ++i)
		order.push_back(kAFWSequencePreFrames + i);
	for (uint32_t i = 0; i < kAFWSequenceTailFrames; ++i)
		order.push_back(kAFWSequencePreFrames + kAFWSequenceOnsetFrames
		    + ((m_afwSequenceTailWrite + i) % kAFWSequenceTailFrames));
	for (uint32_t i = 0; i < kAFWSequencePostFrames; ++i)
		order.push_back(kAFWSequencePreFrames + kAFWSequenceOnsetFrames
		    + kAFWSequenceTailFrames + i);
	const char* phaseNames[4] = { "pre", "onset", "motion-tail", "post" };
	bool ok = true;
	std::vector<std::string> atlasNames;
	for (uint32_t i = 0; i < order.size(); ++i) {
		const AFWSequenceFrame& frame = m_afwSequenceFrames[order[i]];
		std::ostringstream name;
		name << "frame-" << std::setw(2) << std::setfill('0') << i << '-'
		    << phaseNames[std::min(frame.phase, 3u)] << "-eye"
		    << frame.outputEye << "-atlas";
		atlasNames.push_back(name.str());
		ok = frame.valid && SaveAFWReadbackTexture(context,
		    frame.atlasReadback, folder, name.str().c_str(), true) && ok;
	}

	const char* snapshotFolders[2] = { "motion-onset", "motion-stop" };
	for (uint32_t s = 0; s < 2; ++s)
		ok = DumpAFWFullSnapshot(context, s, folder / snapshotFolders[s], snapshotFolders[s], true) && ok;


	auto writeShader = [&](const char* name, const char* source) {
		std::ofstream file(folder / name, std::ios::binary);
		if (file)
			file.write(source, static_cast<std::streamsize>(strlen(source)));
		return file.good();
	};
	ok = writeShader("warp_shader.hlsl", s_warpShaderHLSL) && ok;
	ok = writeShader("stereo_shader.hlsl", s_stereoScatterShaderHLSL) && ok;
	ok = writeShader("capture_atlas_shader.hlsl", s_afwCaptureAtlasShaderHLSL) && ok;

	std::ofstream sequence(folder / "sequence_manifest.json");
	if (sequence) {
		sequence << std::setprecision(10)
		    << "{\n  \"formatVersion\": 1,\n"
		    << "  \"captureWarmupSeconds\": 10,\n"
		    << "  \"trigger\": \"stationaryToLocomotionToStationary\",\n"
		    << "  \"tileWidth\": " << m_afwCaptureTileWidth << ",\n"
		    << "  \"tileHeight\": " << m_afwCaptureTileHeight << ",\n"
		    << "  \"atlasLayout\": [\"nativeTarget\",\"generatedWarp\",\"currentOtherEye\",\"ownership\"],\n"
		    << "  \"ownershipChannels\": {\"r\":\"currentWorldWinner\",\"g\":\"currentBodyWinner\",\"b\":\"previousSameEyeBody\",\"a\":\"currentWorldCoverage\"},\n"
		    << "  \"fullSnapshots\": [\"motion-onset\",\"motion-stop\"],\n"
		    << "  \"frames\": [\n";
		for (uint32_t i = 0; i < order.size(); ++i) {
			const AFWSequenceFrame& frame = m_afwSequenceFrames[order[i]];
			sequence << "    {\"file\":\"" << atlasNames[i]
			    << ".afwtex\",\"phase\":\""
			    << phaseNames[std::min(frame.phase, 3u)] << "\",\"serial\":"
			    << frame.serial << ",\"outputEye\":" << frame.outputEye
			    << ",\"locomotionMagnitude\":" << frame.locomotionMagnitude
			    << ",\"locomotionYaw\":" << frame.locomotionYaw
			    << ",\"bodyMotionActive\":"
			    << (frame.bodyMotionActive ? "true" : "false") << '}';
			sequence << (i + 1 == order.size() ? "\n" : ",\n");
		}
		sequence << "  ]\n}\n";
		ok = sequence.good() && ok;
	} else {
		ok = false;
	}

	OOVR_LOGF("AFW CAPTURE: %s (%s)",
	    ok ? "transition bundle complete" : "transition bundle saved with errors",
	    folder.string().c_str());
	return ok;
}

void ASWProvider::CaptureAFWDiagnostics(int sourceSlot, int sourceEye, int outputEye,
    int nativeTargetSlot, ID3D11DeviceContext* context,
    const XrPosef& targetPose, const XrFovf& targetFov, const WarpConstants& constants)
{
	if (m_afwCaptureComplete || !m_afwCaptureNativeFrameArmed || !context
	    || m_afwTemporalDumpPending) return;
	if (!CreateAFWCaptureResources(m_device)) {
		OOVR_LOG("AFW CAPTURE v9: resources unavailable; capture disabled");
		m_afwCaptureComplete = true; m_afwCaptureNativeFrameArmed = false; return;
	}
	const float magnitude = sqrtf(m_locoX * m_locoX + m_locoY * m_locoY + m_locoZ * m_locoZ);
	const bool moving = magnitude >= 0.05f;
	const bool bodyActive = m_lastStereoConstantsValid[outputEye]
	    && m_lastStereoWorldConstants[outputEye].nearFadeDepth > 0.5f;
	if (!m_afwTemporalTriggered && moving) {
		if (m_afwTemporalCount < m_afwTemporalPreFrames) {
			m_afwTemporalCount = m_afwTemporalWrite = 0; // discard interrupted pre-roll
			return;
		}
		m_afwTemporalTriggered = true;
		OOVR_LOG("AFW CAPTURE v9: locomotion onset; recording consecutive full frames");
	}
	const uint32_t index = m_afwTemporalTriggered
	    ? m_afwTemporalPreFrames + m_afwTemporalPost : m_afwTemporalWrite;
	if (!QueueAFWFullSnapshot(index, m_afwTemporalTriggered ? 1 : 0,
	        sourceSlot, sourceEye, outputEye, nativeTargetSlot, context,
	        targetPose, targetFov, constants, bodyActive)) {
		OOVR_LOG("AFW CAPTURE v9: input copy failed; burst rejected");
		m_afwCaptureComplete = true; m_afwCaptureNativeFrameArmed = false;
		ReleaseAFWCaptureResources(); return;
	}
	m_afwPendingSnapshot = static_cast<int>(index);
	if (m_afwTemporalTriggered) {
		++m_afwTemporalPost; ++m_afwTemporalCount;
		m_afwTemporalDumpPending = m_afwTemporalCount == m_afwTemporalCapacity;
	} else {
		m_afwTemporalWrite = (m_afwTemporalWrite + 1) % m_afwTemporalPreFrames;
		m_afwTemporalCount = std::min(m_afwTemporalCount + 1, m_afwTemporalPreFrames);
	}
}

void ASWProvider::SetCaptureCamera(int eye, const float* currentVP,
    const float* previousVP, const float* cameraClipToClip)
{
	if (eye < 0 || eye > 1) return;
	auto& c = m_captureCamera[m_buildSlot][eye];
	if (!currentVP && !previousVP && !cameraClipToClip) { c = {}; return; }
	if (currentVP) { memcpy(c.currentVP, currentVP, sizeof(c.currentVP)); c.valid |= 1; }
	if (previousVP) { memcpy(c.previousVP, previousVP, sizeof(c.previousVP)); c.valid |= 2; }
	if (cameraClipToClip) { memcpy(c.cameraClipToClip, cameraClipToClip, sizeof(c.cameraClipToClip)); c.valid |= 4; }
}

void ASWProvider::SetCaptureGeometry(int eye, const float* view, const float* actorPosition,
    const float* cameraPosition, const float* originDelta)
{
	if (eye < 0 || eye > 1) return;
	auto& c = m_captureCamera[m_buildSlot][eye];
	if (view) { memcpy(c.view, view, sizeof(c.view)); c.geometryValid |= 1; }
	if (actorPosition) { memcpy(c.actorPosition, actorPosition, sizeof(c.actorPosition)); c.geometryValid |= 2; }
	if (cameraPosition) { memcpy(c.cameraPosition, cameraPosition, sizeof(c.cameraPosition)); c.geometryValid |= 4; }
	if (originDelta) { memcpy(c.originDelta, originDelta, sizeof(c.originDelta)); c.geometryValid |= 8; }
}

void ASWProvider::CaptureUpscalerDispatch(int eye, ID3D11DeviceContext* context,
    const CaptureUpscaleParams& params, ID3D11Texture2D* const textures[5])
{
	if (!m_afwCaptureNativeFrameArmed || !context || eye < 0 || eye > 1) return;
	CaptureUpscaleFrame* dest = &m_captureUpscaleLatest[eye];
	uint64_t generation = m_captureGeneration + 1; // native evaluation precedes CacheFrame
	if (params.temporalAFW) {
		if (m_afwPendingSnapshot < 0) return;
		auto& snapshot = m_afwFullSnapshots[m_afwPendingSnapshot];
		if (snapshot.outputEye != eye || snapshot.targetGeneration != m_captureGeneration) return;
		dest = &snapshot.upscale[eye]; generation = m_captureGeneration;
	}
	dest->params = params; dest->generation = generation; dest->present = 0;
	dest->valid = params.dispatchOK != 0 && params.handleIndex == static_cast<uint32_t>(eye);
	for (uint32_t t = 0; t < 5; ++t) {
		if (!textures[t]) continue;
		dest->present |= 1u << t;
		if (!QueueAFWReadbackTexture(m_device, context, textures[t], &dest->textures[t]))
			dest->valid = false;
	}
	dest->valid = dest->valid && (dest->present & 23u) == 23u; // bias optional
}

void ASWProvider::FinishAFWTemporalCapture(ID3D11DeviceContext* context)
{
	if (m_afwPendingSnapshot < 0) return;
	auto& last = m_afwFullSnapshots[m_afwPendingSnapshot];
	if (last.upscalerExpected) {
		for (int eye = 0; eye < 2; ++eye)
			last.valid = last.valid && last.upscale[eye].valid
			    && last.upscale[eye].generation == last.targetGeneration
			    && last.upscale[eye].params.temporalAFW == uint32_t(eye == last.outputEye);
	}
	m_afwPendingSnapshot = -1;
	if (!m_afwTemporalDumpPending) return;
	m_afwCaptureComplete = true; m_afwCaptureNativeFrameArmed = false;
	const auto folder = AFWCaptureRoot() / ("Temporal-" + AFWCaptureTimestamp());
	std::error_code error; std::filesystem::create_directories(folder, error);
	if (error) { OOVR_LOG("AFW CAPTURE v9: cannot create output folder"); ReleaseAFWCaptureResources(); return; }
	OOVR_LOGF("AFW CAPTURE v9: GPU burst complete; saving %u frames to %s",
	    m_afwTemporalCount, folder.string().c_str());
	bool ok = true;
	for (const auto& shader : { std::make_pair("warp_shader.hlsl", s_warpShaderHLSL),
	         std::make_pair("stereo_shader.hlsl", s_stereoScatterShaderHLSL) }) {
		std::ofstream file(folder / shader.first, std::ios::binary);
		file << shader.second; ok = file.good() && ok;
	}
	std::ofstream manifest(folder / "sequence_manifest.json");
	manifest << "{\n  \"formatVersion\":9,\n  \"captureWarmupSeconds\":10,\n"
	    << "  \"recorderRevision\":3,\n"
	    << "  \"preMotionFrames\":" << m_afwTemporalPreFrames << ",\n"
	    << "  \"plannedFrameCount\":" << m_afwTemporalCapacity << ",\n"
	    << "  \"trigger\":\"stationaryToLocomotion\",\n"
	    << "  \"opaqueUpscalerInitialHistoryCaptured\":false,\n"
	    << "  \"performanceRepresentative\":false,\n"
	    << "  \"nativeTargetUsage\":\"withheld reference only\",\n"
	    << "  \"frames\":[\n";
	uint64_t previousGeneration = 0;
	for (uint32_t i = 0; i < m_afwTemporalCount; ++i) {
		const uint32_t index = i < m_afwTemporalPreFrames
		    ? (m_afwTemporalWrite + i) % m_afwTemporalPreFrames : i;
		const auto& frame = m_afwFullSnapshots[index];
		std::ostringstream name; name << "frame-" << std::setw(3) << std::setfill('0') << i;
		const char* phase = i < m_afwTemporalPreFrames ? "pre" : "motion";
		const bool contiguous = (!i || frame.targetGeneration == previousGeneration + 1)
		    && frame.sourceGeneration + 1 == frame.targetGeneration;
		previousGeneration = frame.targetGeneration;
		const bool saved = DumpAFWFullSnapshot(context, index, folder / name.str(), phase, false);
		ok = saved && contiguous && ok;
		manifest << "    {\"folder\":\"" << name.str() << "\",\"phase\":\"" << phase
		    << "\",\"generation\":" << frame.targetGeneration << ",\"outputEye\":" << frame.outputEye
		    << ",\"valid\":" << (saved && contiguous ? "true" : "false") << '}';
		manifest << (i + 1 == m_afwTemporalCount ? "\n" : ",\n");
	}
	manifest << "  ],\n  \"complete\":" << (ok ? "true" : "false") << "\n}\n";
	ok = manifest.good() && ok;
	OOVR_LOGF("AFW CAPTURE v9: %s (%s)", ok ? "COMPLETE" : "INCOMPLETE - validation failed", folder.string().c_str());
	ReleaseAFWCaptureResources();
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
#ifdef _DEBUG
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

	compiled=nullptr;errors=nullptr;
	hr=D3DCompile(s_warpShaderHLSL,strlen(s_warpShaderHLSL),"AFWNativeWorld",nullptr,nullptr,
	    "CSNativeWorld","cs_5_0",flags,0,&compiled,&errors);
	if(errors){OOVR_LOGF("AFW native world shader: %s",(char*)errors->GetBufferPointer());errors->Release();}
	if(FAILED(hr))return false;
	hr=device->CreateComputeShader(compiled->GetBufferPointer(),compiled->GetBufferSize(),nullptr,&m_nativeWorldCS);
	compiled->Release();if(FAILED(hr))return false;

	// Optional acceleration: any shader/resource failure leaves dense repair available.
    compiled=nullptr;errors=nullptr;
    hr=D3DCompile(s_warpShaderHLSL,strlen(s_warpShaderHLSL),"AFWRepairDemand",nullptr,nullptr,
        "CSNativeWorldDemand","cs_5_0",flags,0,&compiled,&errors);
    if(errors)errors->Release();
    if(SUCCEEDED(hr)){device->CreateComputeShader(compiled->GetBufferPointer(),compiled->GetBufferSize(),nullptr,&m_nativeWorldDemandCS);compiled->Release();}
    compiled=nullptr;errors=nullptr;
    hr=D3DCompile(s_warpShaderHLSL,strlen(s_warpShaderHLSL),"AFWLegacyDemand",nullptr,nullptr,
        "CSNativeWorldLegacyDemand","cs_5_0",flags,0,&compiled,&errors);
    if(errors)errors->Release();
    if(SUCCEEDED(hr)){device->CreateComputeShader(compiled->GetBufferPointer(),compiled->GetBufferSize(),nullptr,&m_legacyWorldDemandCS);compiled->Release();}

	compiled=nullptr;errors=nullptr;
	hr=D3DCompile(s_warpShaderHLSL,strlen(s_warpShaderHLSL),"AFWNativeHands",nullptr,nullptr,
	    "CSNativeHands","cs_5_0",flags,0,&compiled,&errors);
	if(errors){OOVR_LOGF("AFW native hands shader: %s",(char*)errors->GetBufferPointer());errors->Release();}
	if(FAILED(hr))return false;
	hr=device->CreateComputeShader(compiled->GetBufferPointer(),compiled->GetBufferSize(),nullptr,&m_nativeHandsCS);
	compiled->Release();if(FAILED(hr))return false;

	auto compileStereoEntry = [&](const char* entry,
	    ID3D11ComputeShader** shader) -> bool {
		ID3DBlob* bytecode = nullptr;
		ID3DBlob* diagnostics = nullptr;
		HRESULT compileHr = D3DCompile(s_stereoScatterShaderHLSL,
		    strlen(s_stereoScatterShaderHLSL), "AFWStereoScatter", nullptr,
		    nullptr, entry, "cs_5_0", flags, 0, &bytecode, &diagnostics);
		if (FAILED(compileHr)) {
			if (diagnostics) {
				OOVR_LOGF("AFW: stereo scatter shader %s compile error: %s",
				    entry, (char*)diagnostics->GetBufferPointer());
				diagnostics->Release();
			}
			if (bytecode) bytecode->Release();
			return false;
		}
		if (diagnostics) diagnostics->Release();
		compileHr = device->CreateComputeShader(bytecode->GetBufferPointer(),
		    bytecode->GetBufferSize(), nullptr, shader);
		bytecode->Release();
		if (FAILED(compileHr)) {
			OOVR_LOGF("AFW: stereo scatter shader %s creation failed hr=0x%08x",
			    entry, (unsigned)compileHr);
			return false;
		}
		return true;
	};
	if (!compileStereoEntry("CSDepth", &m_stereoScatterDepthCS)
	    || !compileStereoEntry("CSColor", &m_stereoScatterColorCS)
	    || !compileStereoEntry("CSBodyDepth", &m_stereoBodyDepthCS)
	    || !compileStereoEntry("CSBodyResolve", &m_stereoBodyResolveCS))
		return false;

    compileStereoEntry("CSBuildRepairQueue", &m_buildRepairQueueCS);
    compileStereoEntry("CSQueuedDepth", &m_queuedDepthCS);
    compileStereoEntry("CSQueuedDepthLegacy", &m_legacyQueuedDepthCS);
    compileStereoEntry("CSBuildQueueArgs", &m_buildQueueArgsCS);
    compileStereoEntry("CSBuildTargetQueue", &m_buildTargetQueueCS);
    compileStereoEntry("CSQueuedColor", &m_queuedColorCS);
	compiled = nullptr;
	errors = nullptr;
	hr = D3DCompile(s_afwCaptureAtlasShaderHLSL,
	    strlen(s_afwCaptureAtlasShaderHLSL), "AFWCaptureAtlas", nullptr,
	    nullptr, "CSMain", "cs_5_0", flags, 0, &compiled, &errors);
	if (FAILED(hr)) {
		if (errors) {
			OOVR_LOGF("AFW: capture atlas shader compile error: %s",
			    (char*)errors->GetBufferPointer());
			errors->Release();
		}
		if (compiled) compiled->Release();
		return false;
	}
	if (errors) errors->Release();
	hr = device->CreateComputeShader(compiled->GetBufferPointer(),
	    compiled->GetBufferSize(), nullptr, &m_afwCaptureAtlasCS);
	compiled->Release();
	if (FAILED(hr)) {
		OOVR_LOGF("AFW: capture atlas shader creation failed hr=0x%08x",
		    (unsigned)hr);
		return false;
	}

#else
	HRESULT hr = S_OK;
	auto create = [&](const auto& bytecode, ID3D11ComputeShader** shader, const char* name) {
		const HRESULT result = device->CreateComputeShader(bytecode, sizeof(bytecode), nullptr, shader);
		if (FAILED(result)) OOVR_LOGF("AFW: precompiled %s creation failed hr=0x%08x", name, (unsigned)result);
		return SUCCEEDED(result);
	};
	if (!create(afw_precompiled::warp, &m_warpCS, "warp")
	    || !create(afw_precompiled::native_world, &m_nativeWorldCS, "native world")
	    || !create(afw_precompiled::hands, &m_nativeHandsCS, "native hands")
	    || !create(afw_precompiled::stereo_depth, &m_stereoScatterDepthCS, "stereo depth")
	    || !create(afw_precompiled::stereo_color, &m_stereoScatterColorCS, "stereo color")
	    || !create(afw_precompiled::body_depth, &m_stereoBodyDepthCS, "body depth")
	    || !create(afw_precompiled::body_color, &m_stereoBodyResolveCS, "body color")
	    || !create(afw_precompiled::atlas, &m_afwCaptureAtlasCS, "capture atlas")) return false;
    create(afw_precompiled::repair_demand, &m_nativeWorldDemandCS, "repair demand");
    create(afw_precompiled::repair_queue, &m_buildRepairQueueCS, "repair queue");
    create(afw_precompiled::queued_depth, &m_queuedDepthCS, "queued depth");
    create(afw_precompiled::legacy_demand, &m_legacyWorldDemandCS, "legacy demand");
    create(afw_precompiled::legacy_queued_depth, &m_legacyQueuedDepthCS, "legacy queued depth");
    create(afw_precompiled::queue_args, &m_buildQueueArgsCS, "queue arguments");
    create(afw_precompiled::target_queue, &m_buildTargetQueueCS, "target queue");
    create(afw_precompiled::queued_color, &m_queuedColorCS, "queued color");
    OOVR_LOGF("AFW work queues: highResolution=%u targetResolve=%u; build-precompiled shaders, no runtime compilation",
        unsigned(m_nativeWorldDemandCS && m_buildRepairQueueCS && m_queuedDepthCS && m_buildQueueArgsCS),
        unsigned(m_buildTargetQueueCS && m_queuedColorCS && m_nativeHandsCS));
#endif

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
	cbDesc.ByteWidth = sizeof(AFWCaptureAtlasConstants);
	hr = device->CreateBuffer(&cbDesc, nullptr, &m_afwCaptureAtlasConstants);
	if (FAILED(hr)) {
		OOVR_LOGF("AFW: CreateBuffer (capture atlas CB) failed hr=0x%08x",
		    (unsigned)hr);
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

		// Explicit first-person geometry identity from OpenCompositeInput. The
		// bridge mask follows the depth grid, not the submitted/upscaled color.
		desc.Format = DXGI_FORMAT_R8_UINT;
		hr = device->CreateTexture2D(&desc, nullptr, &m_cachedFPMask[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateTexture2D FP mask[%u][%d] failed", slot, eye); return false; }
		srvDesc.Format = DXGI_FORMAT_R8_UINT;
		hr = device->CreateShaderResourceView(m_cachedFPMask[slot][eye], &srvDesc,
		    &m_srvFPMask[slot][eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateSRV FP mask[%u][%d] failed", slot, eye); return false; }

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
		D3D11_SHADER_RESOURCE_VIEW_DESC outputSrvDesc = {};
		outputSrvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		outputSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		outputSrvDesc.Texture2D.MipLevels = 1;
		hr = device->CreateShaderResourceView(m_warpedOutput[eye],
		    &outputSrvDesc, &m_srvWarpedOutput[eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateSRV output[%d] failed", eye); return false; }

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
		D3D11_SHADER_RESOURCE_VIEW_DESC warpDepthSrvDesc = {};
		warpDepthSrvDesc.Format = DXGI_FORMAT_R32_FLOAT;
		warpDepthSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		warpDepthSrvDesc.Texture2D.MipLevels = 1;
		hr = device->CreateShaderResourceView(m_warpDepthOutput[eye],
		    &warpDepthSrvDesc, &m_srvWarpDepth[eye]);
		if (FAILED(hr)) { OOVR_LOGF("AFW: CreateSRV warp depth[%d] failed", eye); return false; }
	}

	D3D11_TEXTURE2D_DESC scatterDesc = {};
	scatterDesc.Width = m_eyeWidth;
	scatterDesc.Height = m_eyeHeight;
	scatterDesc.MipLevels = 1;
	scatterDesc.ArraySize = 1;
	scatterDesc.Format = DXGI_FORMAT_R32_UINT;
	scatterDesc.SampleDesc.Count = 1;
	scatterDesc.Usage = D3D11_USAGE_DEFAULT;
	scatterDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
	HRESULT scatterHr = device->CreateTexture2D(&scatterDesc, nullptr,
	    &m_stereoScatterDepth);
	if (SUCCEEDED(scatterHr)) {
		D3D11_UNORDERED_ACCESS_VIEW_DESC scatterUavDesc = {};
		scatterUavDesc.Format = DXGI_FORMAT_R32_UINT;
		scatterUavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		scatterHr = device->CreateUnorderedAccessView(m_stereoScatterDepth,
		    &scatterUavDesc, &m_uavStereoScatterDepth);
	}
	if (FAILED(scatterHr)) {
		OOVR_LOGF("AFW: Create stereo scatter depth resources failed hr=0x%08x",
		    (unsigned)scatterHr);
		return false;
	}

	scatterDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS
	    | D3D11_BIND_SHADER_RESOURCE;
	scatterHr = device->CreateTexture2D(&scatterDesc, nullptr,
	    &m_stereoOwnership);
	if (SUCCEEDED(scatterHr)) {
		D3D11_UNORDERED_ACCESS_VIEW_DESC ownershipUavDesc = {};
		ownershipUavDesc.Format = DXGI_FORMAT_R32_UINT;
		ownershipUavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		scatterHr = device->CreateUnorderedAccessView(m_stereoOwnership,
		    &ownershipUavDesc, &m_uavStereoOwnership);
	}
	if (SUCCEEDED(scatterHr)) {
		D3D11_SHADER_RESOURCE_VIEW_DESC ownershipSrvDesc = {};
		ownershipSrvDesc.Format = DXGI_FORMAT_R32_UINT;
		ownershipSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		ownershipSrvDesc.Texture2D.MipLevels = 1;
		scatterHr = device->CreateShaderResourceView(m_stereoOwnership,
		    &ownershipSrvDesc, &m_srvStereoOwnership);
	}
	if (FAILED(scatterHr)) {
		OOVR_LOGF("AFW: Create stereo ownership resources failed hr=0x%08x",
		    (unsigned)scatterHr);
		return false;
	}

	m_depthWidth = m_eyeWidth;
	m_depthHeight = m_eyeHeight;
	m_depthLayerValid = true;
	OOVR_LOG("ASW: Staging textures created (2 generations x 2 eyes + 2 outputs)");
	return true;
}

void ASWProvider::ReleaseStagingTextures()
{
    m_repairQueue.Reset();
    m_targetQueue.Reset();
	ReleaseAFWCaptureResources();
	if (m_srvStereoOwnership) {
		m_srvStereoOwnership->Release();
		m_srvStereoOwnership = nullptr;
	}
	if (m_uavStereoOwnership) {
		m_uavStereoOwnership->Release();
		m_uavStereoOwnership = nullptr;
	}
	if (m_stereoOwnership) {
		m_stereoOwnership->Release();
		m_stereoOwnership = nullptr;
	}
	if (m_uavStereoScatterDepth) {
		m_uavStereoScatterDepth->Release();
		m_uavStereoScatterDepth = nullptr;
	}
	if (m_stereoScatterDepth) {
		m_stereoScatterDepth->Release();
		m_stereoScatterDepth = nullptr;
	}
	for (int i = 0; i < 2; i++) {
		if (m_srvWarpedOutput[i]) { m_srvWarpedOutput[i]->Release(); m_srvWarpedOutput[i] = nullptr; }
		if (m_srvWarpDepth[i]) { m_srvWarpDepth[i]->Release(); m_srvWarpDepth[i] = nullptr; }
		if (m_uavWarpDepth[i]) { m_uavWarpDepth[i]->Release(); m_uavWarpDepth[i] = nullptr; }
		if (m_warpDepthOutput[i]) { m_warpDepthOutput[i]->Release(); m_warpDepthOutput[i] = nullptr; }
		if (m_uavWarpMotion[i]) { m_uavWarpMotion[i]->Release(); m_uavWarpMotion[i] = nullptr; }
		if (m_warpMotionOutput[i]) { m_warpMotionOutput[i]->Release(); m_warpMotionOutput[i] = nullptr; }
		if (m_uavOutput[i]) { m_uavOutput[i]->Release(); m_uavOutput[i] = nullptr; }
		if (m_warpedOutput[i]) { m_warpedOutput[i]->Release(); m_warpedOutput[i] = nullptr; }
	}
	for (uint32_t slot = 0; slot < kCacheSlotCount; ++slot) {
		for (int eye = 0; eye < 2; ++eye) {
			m_worldSnapshot[slot][eye].reset();
			if (m_srvFPMask[slot][eye]) { m_srvFPMask[slot][eye]->Release(); m_srvFPMask[slot][eye] = nullptr; }
			if (m_srvDepth[slot][eye]) { m_srvDepth[slot][eye]->Release(); m_srvDepth[slot][eye] = nullptr; }
			if (m_srvCameraMV[slot][eye]) { m_srvCameraMV[slot][eye]->Release(); m_srvCameraMV[slot][eye] = nullptr; }
			if (m_srvMV[slot][eye]) { m_srvMV[slot][eye]->Release(); m_srvMV[slot][eye] = nullptr; }
			if (m_srvColor[slot][eye]) { m_srvColor[slot][eye]->Release(); m_srvColor[slot][eye] = nullptr; }
			if (m_cachedFPMask[slot][eye]) { m_cachedFPMask[slot][eye]->Release(); m_cachedFPMask[slot][eye] = nullptr; }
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
		if (m_srvFPMask[slot][eye]) { m_srvFPMask[slot][eye]->Release(); m_srvFPMask[slot][eye] = nullptr; }
		if (m_cachedFPMask[slot][eye]) { m_cachedFPMask[slot][eye]->Release(); m_cachedFPMask[slot][eye] = nullptr; }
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

		desc.Format = DXGI_FORMAT_R8_UINT;
		hr = m_device->CreateTexture2D(&desc, nullptr, &m_cachedFPMask[slot][eye]);
		if (FAILED(hr)) {
			OOVR_LOGF("AFW: FP-mask cache resize FAILED (tex %u/%d)", slot, eye);
			return false;
		}
		srvDesc.Format = DXGI_FORMAT_R8_UINT;
		hr = m_device->CreateShaderResourceView(m_cachedFPMask[slot][eye],
		    &srvDesc, &m_srvFPMask[slot][eye]);
		if (FAILED(hr)) {
			OOVR_LOGF("AFW: FP-mask cache resize FAILED (srv %u/%d)", slot, eye);
			return false;
		}
		desc.Format = DXGI_FORMAT_R32_FLOAT;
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

void ASWProvider::CachePreFPDepth(int eye, ID3D11DeviceContext* ctx,
    ID3D11Texture2D* tex, const D3D11_BOX* region)
{
	if (eye < 0 || eye > 1)
		return;
	// Called immediately after CacheFrame. Eye 0 is still in the build slot;
	// eye 1 has just atomically published that same generation.
	const int slot = eye == 1 ? m_publishedSlot : m_buildSlot;
	if (slot < 0 || slot >= static_cast<int>(kCacheSlotCount))
		return;
	m_slotHasFPMask[slot][eye] = false;
	if (!ctx || !tex || !region || !m_cachedFPMask[slot][eye]
	    || region->right <= region->left || region->bottom <= region->top
	    || region->back <= region->front)
		return;

	D3D11_TEXTURE2D_DESC desc = {};
	tex->GetDesc(&desc);
	const uint32_t width = region->right - region->left;
	const uint32_t height = region->bottom - region->top;
	if (desc.Format != DXGI_FORMAT_R8_UINT || desc.ArraySize != 1
	    || desc.MipLevels != 1 || desc.SampleDesc.Count != 1
	    || region->right > desc.Width || region->bottom > desc.Height
	    || width != m_depthWidth || height != m_depthHeight) {
		static uint32_t s_badMaskLogs = 0;
		if (s_badMaskLogs++ < 8) {
			OOVR_LOGF("AFW: rejected FP mask eye=%d format=%u region=%ux%u cache=%ux%u texture=%ux%u",
			    eye, static_cast<unsigned>(desc.Format), width, height,
			    m_depthWidth, m_depthHeight, desc.Width, desc.Height);
		}
		return;
	}
	if (!SafeBridgeCopy(ctx, m_cachedFPMask[slot][eye], 0, 0, 0, 0,
	        tex, 0, region)) {
		OOVR_LOG("AFW: first-person mask texture became invalid during copy");
		return;
	}
	m_slotHasFPMask[slot][eye] = true;
	static uint32_t s_maskLogs = 0;
	if (s_maskLogs++ < 8)
		OOVR_LOGF("AFW: cached explicit FP mask slot=%d eye=%d %ux%u",
		    slot, eye, width, height);
}

bool ASWProvider::CacheNativeHands(int eye,ID3D11DeviceContext* ctx,
    ID3D11Texture2D* mask,const D3D11_BOX* region)
{
	if(eye<0||eye>1)return false;
	const int slot=eye==1?m_publishedSlot:m_buildSlot;
	if(slot<0||slot>=int(kCacheSlotCount))return false;
	m_slotNativeHands[slot][eye]=false;
	// Narrow v9 domain: no resampling/reversed bounds, no temporal upscaler.
	if(m_warpUpscaleCallback||m_slotSourceFlipV[slot][eye]||!m_slotHasMV[slot][eye]||
	   m_eyeWidth!=m_depthWidth||m_eyeHeight!=m_depthHeight)return false;
	CachePreFPDepth(eye,ctx,mask,region);
	m_slotNativeHands[slot][eye]=m_slotHasFPMask[slot][eye];
	return m_slotNativeHands[slot][eye];
}

bool ASWProvider::CacheFrame(int eye, ID3D11DeviceContext* ctx,
    ID3D11Texture2D* colorTex, const D3D11_BOX* colorRegion,
    bool sourceFlipV,
    ID3D11Texture2D* mvTex, const D3D11_BOX* mvRegion,
    ID3D11Texture2D* cameraMVTex, const D3D11_BOX* cameraMVRegion,
    ID3D11Texture2D* depthTex, const D3D11_BOX* depthRegion,
    const XrPosef& eyePose, const XrFovf& eyeFov,
    float nearZ, float farZ,const afw_world::Lease& worldSnapshot,uint32_t worldSequence)
{
	auto failGeneration = [this]() {
		m_cacheBuildEyeMask = 0;
		// An aborted left-only adoption must not pin a third generation and
		// exhaust the bounded producer pool on the following frame.
		if(m_buildSlot>=0 && m_buildSlot<int(kCacheSlotCount))
			for(auto& lease:m_worldSnapshot[m_buildSlot])lease.reset();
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
		for(auto& lease:m_worldSnapshot[m_buildSlot])lease.reset();
		m_slotHasFPMask[m_buildSlot][0] = false;
		m_slotHasFPMask[m_buildSlot][1] = false;
		m_slotNativeHands[m_buildSlot][0] = false;
		m_slotNativeHands[m_buildSlot][1] = false;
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
	if (!m_cachedDepth[slot][eye])
		return failGeneration();

	// The XR depth layer needs depth at the eye size; the parallax warp does not.
	m_depthLayerValid = (m_depthWidth == m_eyeWidth && m_depthHeight == m_eyeHeight
	    && m_eyeWidth == m_outputWidth && m_eyeHeight == m_outputHeight);

	// Qualified UI-free producer snapshots already own immutable per-eye color.
	// Keep their lifetime lease instead of copying the same image a second time.
	if(worldSnapshot){
		if(!worldSnapshot->Matches(ctx,worldSequence,eye,m_eyeWidth,m_eyeHeight,sourceFlipV) ||
		    colorTex!=worldSnapshot->Color(eye) || colorRegion->left || colorRegion->top || colorRegion->front || colorRegion->back!=1 ||
		    (eye==1 && m_worldSnapshot[slot][0]!=worldSnapshot))return failGeneration();
		m_worldSnapshot[slot][eye]=worldSnapshot;
		if(m_srvColor[slot][eye]){m_srvColor[slot][eye]->Release();m_srvColor[slot][eye]=nullptr;}
		if(m_cachedColor[slot][eye]){m_cachedColor[slot][eye]->Release();m_cachedColor[slot][eye]=nullptr;}
	}else {
		if(eye==1 && m_worldSnapshot[slot][0])return failGeneration();
		m_worldSnapshot[slot][eye].reset();
		if(!m_cachedColor[slot][eye] || !m_srvColor[slot][eye]){
			afw_world::Ptr<ID3D11Texture2D> color;afw_world::Ptr<ID3D11ShaderResourceView> view;
			D3D11_TEXTURE2D_DESC desc{};desc.Width=m_eyeWidth;desc.Height=m_eyeHeight;
			desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
			if(FAILED(m_device->CreateTexture2D(&desc,nullptr,&color)) || FAILED(m_device->CreateShaderResourceView(color.Get(),nullptr,&view)))return failGeneration();
			if(m_srvColor[slot][eye])m_srvColor[slot][eye]->Release();
			if(m_cachedColor[slot][eye])m_cachedColor[slot][eye]->Release();
			m_cachedColor[slot][eye]=color.Detach();m_srvColor[slot][eye]=view.Detach();
		}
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
		m_slotGeneration[slot] = ++m_captureGeneration;
		m_buildSlot = 1 - slot;
		m_cacheBuildEyeMask = 0;
		static uint32_t worldLogs=0,lastPhase=UINT32_MAX;static int lastShared=-1;
		const uint32_t phase=afw_runtime::repairBenchmarkPhase.load();const int shared=worldSnapshot?1:0;
		if(++worldLogs<=4 || worldLogs%600==0 || lastPhase!=phase || lastShared!=shared)
			OOVR_LOGF("AFW WorldCache V92 sequence=%u phase=%u shared=%d bothEyesComplete=1",worldSequence,phase,shared);
		lastPhase=phase;lastShared=shared;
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
	m_pendingIdentityColorEye=-1;m_deferIdentityColor=false;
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
	m_pendingIdentityColorEye=-1;m_deferIdentityColor=false;
	if (!m_ready || m_publishedSlot < 0 || m_previousPublishedSlot < 0
	    || !ctx || !targetPoses || !targetFovs
	    || sourceEye < 0 || sourceEye > 1 || m_paused)
		return false;

	const int partnerEye = 1 - sourceEye;
	// Only snapshot caches come from the qualified current UI boundary. Submit
	// is prohibited until composition fills this deferred authoritative color.
	m_deferIdentityColor=bool(m_worldSnapshot[m_publishedSlot][sourceEye]) &&
	    m_worldSnapshot[m_publishedSlot][sourceEye]==m_worldSnapshot[m_publishedSlot][partnerEye];
	// The selected eye is current and authoritative. The exact identity case
	// copies its tuple; other layouts still use the general shader path.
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

bool ASWProvider::ApplyStereoForwardReprojection(int currentSlot,
    int currentEye, int historySlot, int historyEye, int outputEye,
    ID3D11DeviceContext* ctx,
    const XrPosef& targetPose, const XrFovf& targetFov,
    const WarpConstants& warpConstants, bool repairDemandReady, bool legacyQueue, bool& targetQueueReady)
{
    targetQueueReady=false;
	if (!ctx || currentSlot < 0
	    || currentSlot >= static_cast<int>(kCacheSlotCount)
	    || historySlot < 0
	    || historySlot >= static_cast<int>(kCacheSlotCount)
	    || currentEye < 0 || currentEye > 1
	    || historyEye < 0 || historyEye > 1
	    || outputEye < 0 || outputEye > 1
	    || !m_stereoScatterDepthCS || !m_stereoScatterColorCS
	    || !m_stereoBodyDepthCS || !m_stereoBodyResolveCS
	    || !m_uavStereoScatterDepth || !m_uavStereoOwnership
	    || !m_uavOutput[outputEye]
	    || !m_srvWarpDepth[outputEye]
	    || !ColorView(currentSlot,currentEye)
	    || !m_srvDepth[currentSlot][currentEye]
	    || !m_srvDepth[historySlot][historyEye])
		return false;

	WarpConstants stereo = {};
	BuildPoseDeltaMatrix(m_slotPose[currentSlot][currentEye], targetPose,
	    stereo.poseDeltaMatrix);
	// Skyrim's submitted depth and XR eye translation meet at this fitted unit
	// conversion. The withheld native target has a sharp optimum at 27; adjacent
	// values move foreground silhouettes several pixels in opposite directions.
	constexpr float kStereoTranslationScale = 27.0f;
	stereo.poseDeltaMatrix[3] *= kStereoTranslationScale;
	stereo.poseDeltaMatrix[7] *= kStereoTranslationScale;
	stereo.poseDeltaMatrix[11] *= kStereoTranslationScale;
	stereo.resolution[0] = static_cast<float>(m_eyeWidth);
	stereo.resolution[1] = static_cast<float>(m_eyeHeight);
	stereo.nearZ = m_slotNear[currentSlot];
	stereo.farZ = m_slotFar[currentSlot];
	stereo.targetFovTanLeft = tanf(targetFov.angleLeft);
	stereo.targetFovTanRight = tanf(targetFov.angleRight);
	stereo.targetFovTanUp = tanf(targetFov.angleUp);
	stereo.targetFovTanDown = tanf(targetFov.angleDown);
	const XrFovf& sourceFov = m_slotFov[currentSlot][currentEye];
	stereo.sourceFovTanLeft = tanf(sourceFov.angleLeft);
	stereo.sourceFovTanRight = tanf(sourceFov.angleRight);
	stereo.sourceFovTanUp = tanf(sourceFov.angleUp);
	stereo.sourceFovTanDown = tanf(sourceFov.angleDown);
	stereo.depthScale = warpConstants.depthScale;
	// edgeFadeWidth is unused by the compact stereo shader. Reuse it as a
	// diagnostic-write gate so normal AFW pays no ownership-atomic cost.
	const bool recordOwnership =
	    oovr_global_configuration.ASWCaptureEnabled();
	stereo.edgeFadeWidth = recordOwnership ? 1.0f : 0.0f;
	// Compact shader alias: protect validated native-world history in CSDepth.
	stereo.debugMode = warpConstants.playerMaskPadding[1];
	stereo.guideFovTanLeft = warpConstants.guideMode < -2.5f
	    ? warpConstants.guideFovTanUp : 0.0f;
	stereo.depthResolution[0] = static_cast<float>(
	    m_depthWidth ? m_depthWidth : m_eyeWidth);
	stereo.depthResolution[1] = static_cast<float>(
	    m_depthHeight ? m_depthHeight : m_eyeHeight);
	stereo.sourceFlip[1] = m_slotSourceFlipV[currentSlot][currentEye]
	    ? 1.0f : 0.0f;
	stereo.targetFlip[1] = m_slotSourceFlipV[historySlot][historyEye]
	    ? 1.0f : 0.0f;
	const bool sourceBodyMvAvailable = m_slotHasMV[currentSlot][currentEye]
	    && m_slotHasCameraMV[currentSlot][currentEye];
	const bool targetBodyMvAvailable = m_slotHasMV[historySlot][historyEye]
	    && m_slotHasCameraMV[historySlot][historyEye];
	const bool sourceBodyMaskAvailable = m_slotHasFPMask[currentSlot][currentEye]
	    && m_srvFPMask[currentSlot][currentEye];
	const bool targetBodyMaskAvailable = m_slotHasFPMask[historySlot][historyEye]
	    && m_srvFPMask[historySlot][historyEye];
	const bool sourceBodyDataAvailable = sourceBodyMaskAvailable
	    || sourceBodyMvAvailable;
	const float locomotionMagnitude = sqrtf(m_locoX * m_locoX
	    + m_locoY * m_locoY + m_locoZ * m_locoZ);
	// A valid semantic mask permits current body reconstruction even while
	// standing still; hand movement does not require joystick input. The old
	// motion gate is retained only for the unreliable MV-residual fallback.
	const bool bodyMotionActive = sourceBodyMaskAvailable
	    || (sourceBodyDataAvailable && (locomotionMagnitude >= 0.05f
	        || m_turnStickActive
	        || m_slotTurnStickActive[currentSlot]
	        || m_slotTurnStickActive[historySlot]
	        || fabsf(m_locoYaw) >= 0.0005f
	        || fabsf(m_slotLocoYaw[historySlot]) >= 0.0005f));
	// The compact stereo shader aliases these ordinary WarpConstants fields:
	// mode 2 = explicit renderer mask, mode 1 = MV residual fallback, mode 0 =
	// unavailable. nearFadeDepth activates current-body reconstruction.
	stereo.mvScale = sourceBodyMaskAvailable ? 2.0f
	    : (sourceBodyMvAvailable ? 1.0f : 0.0f);
	stereo.temporalMode = targetBodyMaskAvailable ? 2.0f
	    : (targetBodyMvAvailable ? 1.0f : 0.0f);
	stereo.nearFadeDepth = bodyMotionActive ? 1.0f : 0.0f;
	static uint32_t s_playerRouteLogs = 0;
	if (s_playerRouteLogs++ < 8
	    || (m_slotGeneration[currentSlot] % 300u) == 0) {
		OOVR_LOGF("AFW PlayerRoute v2: generation=%llu eye=%d masks=(history=%d,current=%d) bodyResolve=%d loco=%.4f turn=%d",
		    static_cast<unsigned long long>(m_slotGeneration[currentSlot]),
		    outputEye, targetBodyMaskAvailable ? 1 : 0,
		    sourceBodyMaskAvailable ? 1 : 0, bodyMotionActive ? 1 : 0,
		    locomotionMagnitude, m_turnStickActive ? 1 : 0);
	}
	m_lastStereoWorldConstants[outputEye] = stereo;
	m_lastStereoBodyConstants[outputEye] = stereo;
	m_lastStereoConstantsValid[outputEye] = true;

	D3D11_MAPPED_SUBRESOURCE mapped = {};
	HRESULT hr = ctx->Map(m_constantBuffer, 0, D3D11_MAP_WRITE_DISCARD,
	    0, &mapped);
	if (FAILED(hr))
		return false;
	memcpy(mapped.pData, &stereo, sizeof(stereo));
	ctx->Unmap(m_constantBuffer, 0);

	const UINT emptyDepth[4] = { 0xffffffffu, 0xffffffffu,
	    0xffffffffu, 0xffffffffu };
	const UINT emptyOwnership[4] = {};
	ctx->ClearUnorderedAccessViewUint(m_uavStereoScatterDepth, emptyDepth);
	if (recordOwnership)
		ctx->ClearUnorderedAccessViewUint(m_uavStereoOwnership, emptyOwnership);
	ID3D11ShaderResourceView* srvs[10] = {
		ColorView(currentSlot,currentEye),
		m_srvDepth[currentSlot][currentEye],
		m_srvWarpDepth[outputEye],
		sourceBodyMvAvailable ? m_srvMV[currentSlot][currentEye] : nullptr,
		sourceBodyMvAvailable ? m_srvCameraMV[currentSlot][currentEye] : nullptr,
		targetBodyMvAvailable ? m_srvMV[historySlot][historyEye] : nullptr,
		targetBodyMvAvailable ? m_srvCameraMV[historySlot][historyEye] : nullptr,
		m_srvDepth[historySlot][historyEye],
		sourceBodyMaskAvailable ? m_srvFPMask[currentSlot][currentEye] : nullptr,
		targetBodyMaskAvailable ? m_srvFPMask[historySlot][historyEye] : nullptr
	};
	ID3D11UnorderedAccessView* uavs[3] = {
		m_uavOutput[outputEye], m_uavStereoScatterDepth,
		m_uavStereoOwnership
	};
	ctx->CSSetShaderResources(0, 10, srvs);
	ctx->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);
	ctx->CSSetConstantBuffers(0, 1, &m_constantBuffer);
	ctx->CSSetSamplers(0, 1, &m_linearSampler);
	// V73 changes scheduling only; the legacy body kernels remain 8x8 below.
	const uint32_t groupsX = (m_eyeWidth + 7) / 8;
	const uint32_t groupsY = (m_eyeHeight + 15) / 16;
    // The queue is valid only for this frame's fused native-world output and
    // standard depth domain. Diagnostics preserve the complete ownership map.
    bool queued=repairDemandReady && !recordOwnership && stereo.debugMode>.5f
        && stereo.nearZ>=.001f && stereo.farZ>stereo.nearZ
        && std::isfinite(stereo.farZ) && stereo.depthScale>0 && std::isfinite(stereo.depthScale);
    for(float v:stereo.poseDeltaMatrix)queued=queued && std::isfinite(v);
    const float fovs[]{stereo.sourceFovTanLeft,stereo.sourceFovTanRight,stereo.sourceFovTanUp,stereo.sourceFovTanDown,
        stereo.targetFovTanLeft,stereo.targetFovTanRight,stereo.targetFovTanUp,stereo.targetFovTanDown};
    for(float v:fovs)queued=queued && std::isfinite(v);
    queued=queued && fabsf(stereo.targetFovTanRight-stereo.targetFovTanLeft)>.001f
        && fabsf(stereo.targetFovTanDown-stereo.targetFovTanUp)>.001f;
    {afw_runtime::Scope timing(afw_runtime::StereoDepth);
        if(queued)m_repairQueue.Dispatch(ctx,m_buildRepairQueueCS,
            legacyQueue?nullptr:m_buildQueueArgsCS,legacyQueue?m_legacyQueuedDepthCS:m_queuedDepthCS);
        else {ctx->CSSetShader(m_stereoScatterDepthCS,nullptr,0);ctx->Dispatch(groupsX,groupsY,1);}}
    static uint32_t queueLogs=0,lastQueuePhase=UINT32_MAX;static int lastQueued=-1;
    const auto queuePhase=afw_runtime::repairBenchmarkPhase.load();
    if(++queueLogs<=4 || queueLogs%600==0 || lastQueued!=int(queued) || lastQueuePhase!=queuePhase)
        OOVR_LOGF("AFW RepairQueue eye=%d active=%u legacy1D=%u phase=%u groups=%u; exact conservative repair",outputEye,unsigned(queued),unsigned(legacyQueue),queuePhase,groupsX*groupsY);
    lastQueued=int(queued);lastQueuePhase=queuePhase;
    // The initial world pass finished valid native hands and marked ALL
    // unresolved pixels, including native-hand tuples that could not be used.
    // Stereo repair can only make a hole valid; it cannot create a new hole.
    // Reuse that conservative target list for both color and final hand/fill
    // work, including stale silhouettes and gaps outside the current hands.
    targetQueueReady=queued && !legacyQueue && m_buildTargetQueueCS && m_queuedColorCS && m_nativeHandsCS
        && m_targetQueue.Prepare(m_device,m_eyeWidth,m_eyeHeight);
    {afw_runtime::Scope timing(afw_runtime::StereoColor);
        if(targetQueueReady){
            m_targetQueue.Build(ctx,m_buildTargetQueueCS,m_buildQueueArgsCS,m_repairQueue.DemandSRV());
            m_targetQueue.Run(ctx,m_queuedColorCS);
        }else{ctx->CSSetShader(m_stereoScatterColorCS,nullptr,0);ctx->Dispatch(groupsX,groupsY,1);}}

	if (bodyMotionActive && warpConstants.playerMaskPadding[0] < .5f) {
		// The moving world pass deliberately clears the stale previous-eye body
		// silhouette. Rasterize the current rendered eye's body into the missing
		// eye, then gather current color backward into that new silhouette.
		ctx->ClearUnorderedAccessViewUint(m_uavStereoScatterDepth, emptyDepth);
		ctx->CSSetShader(m_stereoBodyDepthCS, nullptr, 0);
		{afw_runtime::Scope timing(afw_runtime::BodyDepth);ctx->Dispatch(groupsX, (m_eyeHeight + 7) / 8, 1);}

		BuildPoseDeltaMatrix(targetPose, m_slotPose[currentSlot][currentEye],
		    stereo.poseDeltaMatrix);
		stereo.poseDeltaMatrix[3] *= kStereoTranslationScale;
		stereo.poseDeltaMatrix[7] *= kStereoTranslationScale;
		stereo.poseDeltaMatrix[11] *= kStereoTranslationScale;
		m_lastStereoBodyConstants[outputEye] = stereo;
		hr = ctx->Map(m_constantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
		if (FAILED(hr)) {
			ID3D11ShaderResourceView* nullSrvs[10] = {};
			ID3D11UnorderedAccessView* nullUavs[3] = {};
			ctx->CSSetShaderResources(0, 10, nullSrvs);
			ctx->CSSetUnorderedAccessViews(0, 3, nullUavs, nullptr);
			ctx->CSSetShader(nullptr, nullptr, 0);
			return false;
		}
		memcpy(mapped.pData, &stereo, sizeof(stereo));
		ctx->Unmap(m_constantBuffer, 0);
		ctx->CSSetShader(m_stereoBodyResolveCS, nullptr, 0);
		{afw_runtime::Scope timing(afw_runtime::BodyResolve);ctx->Dispatch(groupsX, (m_eyeHeight + 7) / 8, 1);}
	}

	ID3D11ShaderResourceView* nullSrvs[10] = {};
	ID3D11UnorderedAccessView* nullUavs[3] = {};
	ctx->CSSetShaderResources(0, 10, nullSrvs);
	ctx->CSSetUnorderedAccessViews(0, 3, nullUavs, nullptr);
	ctx->CSSetShader(nullptr, nullptr, 0);
	return true;
}

bool ASWProvider::WarpFrameFromSource(int sourceSlot, int sourceEye, int outputEye,
    ID3D11DeviceContext* ctx, const XrPosef& targetPose,
    const XrFovf& targetFov, bool temporalAFW, int nativeTargetSlot)
{
	afw_runtime::Scope timing(temporalAFW?afw_runtime::TemporalEye:afw_runtime::CurrentEye);
	if (!m_ready || !ctx || sourceSlot < 0 || sourceSlot >= (int)kCacheSlotCount
	    || sourceEye < 0 || sourceEye > 1 || outputEye < 0 || outputEye > 1)
		return false;

	const bool validTargetSlot = nativeTargetSlot >= 0
	    && nativeTargetSlot < (int)kCacheSlotCount;
	// Independent, opt-in provenance recorder. One process-local object keeps
	// pending copies alive through the automatic return to baseline. No marker
	// means no resource allocation/readback; this never requests native world color.
	auto& handTrail=AFWStageCapture();
	static const auto handTrailRoot = AFWCaptureRoot().parent_path();
	if (temporalAFW) {
		// A previous sample must reach UI in its own frame, never borrow a later one.
		if(handTrail.Active())handTrail.Abort("frame ended without UI composition",ctx);
		handTrail.Poll(ctx); // at most one plane per game generation
	}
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

	// BOTH AFW eyes must exclude legacy synthetic yaw: temporalAFW is false
	// for the freshly rendered authoritative eye as well as for legacy ASW.
	asw_pose::ApplySyntheticYaw(cb.poseDeltaMatrix,
	    oovr_global_configuration.AFWEnabled(), temporalAFW,
	    oovr_global_configuration.ASWRotationScale(), m_locoYaw);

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
	if (oovr_global_configuration.AFWEnabled() && !temporalAFW
	    && sourceSlot==m_publishedSlot && nativeTargetSlot==sourceSlot
	    && sourceEye==outputEye
	    && afw_current_eye::Identity(cb.poseDeltaMatrix,
	        {cb.sourceFovTanLeft,cb.sourceFovTanRight,cb.sourceFovTanUp,cb.sourceFovTanDown},
	        {cb.targetFovTanLeft,cb.targetFovTanRight,cb.targetFovTanUp,cb.targetFovTanDown},
	        cb.sourceFlip[1]!=0 || cb.targetFlip[1]!=0, m_warpUpscaleCallback!=nullptr,
	        cb.debugMode,m_eyeWidth,m_eyeHeight,m_depthWidth,m_depthHeight)) {
		afw_runtime::Scope copyTiming(afw_runtime::CurrentCopy);
		const bool deferColor=m_deferIdentityColor && !AFWStageCapture().Active() && !oovr_global_configuration.ASWCaptureEnabled();
		afw_current_eye::Copy(ctx,ColorTexture(sourceSlot,sourceEye),
		    m_cachedDepth[sourceSlot][sourceEye],m_warpedOutput[outputEye],
		    m_warpDepthOutput[outputEye],m_uavWarpMotion[outputEye],!deferColor);
		if(deferColor)m_pendingIdentityColorEye=outputEye;
		static unsigned logs[2]={};
		if(logs[outputEye]++<2) OOVR_LOGF("AFW CurrentEye V70 eye=%d identityCopy=1 separateHistory=1",outputEye);
		return true;
	}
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
	cb.cameraMvAvailable = sourceHasCameraMV ? (sourceHasMV ? 2.0f : 1.0f) : 0.0f;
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

	// The current rendered eye is a stronger source for world disocclusions than
	// two-generation-old same-eye history. Skyrim's effective stereo baseline in
	// the captured render/depth space is 27 depth units per metre; this was fitted
	// against a withheld native target (82.5% of replaced pixels improved).
	const bool stereoAvailable = temporalAFW && validTargetSlot
	    && ColorView(nativeTargetSlot,guideEye)
	    && m_srvDepth[nativeTargetSlot][guideEye];
	if (stereoAvailable) {
		BuildPoseDeltaMatrix(targetPose,
		    m_slotPose[nativeTargetSlot][guideEye], cb.targetToOtherMatrix);
		BuildPoseDeltaMatrix(m_slotPose[nativeTargetSlot][guideEye],
		    targetPose, cb.otherToTargetMatrix);
		constexpr float kStereoTranslationScale = 27.0f;
		cb.targetToOtherMatrix[3] *= kStereoTranslationScale;
		cb.targetToOtherMatrix[7] *= kStereoTranslationScale;
		cb.targetToOtherMatrix[11] *= kStereoTranslationScale;
		cb.otherToTargetMatrix[3] *= kStereoTranslationScale;
		cb.otherToTargetMatrix[7] *= kStereoTranslationScale;
		cb.otherToTargetMatrix[11] *= kStereoTranslationScale;
		const XrFovf& otherFov = m_slotFov[nativeTargetSlot][guideEye];
		cb.otherFovTanLeft = tanf(otherFov.angleLeft);
		cb.otherFovTanRight = tanf(otherFov.angleRight);
		cb.otherFovTanUp = tanf(otherFov.angleUp);
		cb.otherFovTanDown = tanf(otherFov.angleDown);
		cb.otherFlip[1] = m_slotSourceFlipV[nativeTargetSlot][guideEye]
		    ? 1.0f : 0.0f;
		cb.stereoMode = 1.0f;
		cb.stereoNearThreshold = 0.87f;
	}
	cb.historyPlayerMaskAvailable = temporalAFW
	    && m_slotHasFPMask[sourceSlot][sourceEye]
	    && m_srvFPMask[sourceSlot][sourceEye] ? 1.0f : 0.0f;
	cb.otherPlayerMaskAvailable = stereoAvailable
	    && m_slotHasFPMask[nativeTargetSlot][guideEye]
	    && m_srvFPMask[nativeTargetSlot][guideEye] ? 1.0f : 0.0f;
	const bool nativeHands = temporalAFW && validTargetSlot && m_nativeHandsCS && !m_warpUpscaleCallback
	    && m_slotNativeHands[nativeTargetSlot][0] && m_slotNativeHands[nativeTargetSlot][1]
	    && m_slotNativeHands[sourceSlot][sourceEye]
	    && cb.historyPlayerMaskAvailable>.5f && cb.otherPlayerMaskAvailable>.5f;
	cb.playerMaskPadding[0]=nativeHands?1.0f:0.0f;
	if(nativeHands)cb.stereoNearThreshold=0; // exact masks, not a near-distance guess
	// Reuse metadata already produced every AFW Submit. A clip-to-clip matrix
	// spans ONE generation; never apply it to stale or nonadjacent history.
	if(nativeHands && sourceEye==outputEye
	    && m_slotGeneration[nativeTargetSlot]==m_slotGeneration[sourceSlot]+1
	    && !m_slotSourceFlipV[sourceSlot][sourceEye]
	    && !m_slotSourceFlipV[nativeTargetSlot][outputEye]){
		const auto& camera=m_captureCamera[nativeTargetSlot][outputEye];
		const auto& historyCamera=m_captureCamera[sourceSlot][sourceEye];
		bool finite=(camera.valid&7u)==7u && (historyCamera.valid&1u)!=0
		    && memcmp(camera.previousVP,historyCamera.currentVP,sizeof(camera.previousVP))==0;
		for(float v:camera.cameraClipToClip)finite=finite&&std::isfinite(v);
		if(finite){
			memcpy(cb.currentClipToClip,camera.cameraClipToClip,sizeof(cb.currentClipToClip));
			cb.playerMaskPadding[1]=1.0f;
			float currentSkyDepth,historySkyDepth;
			if(afw_projection::InfiniteDepth(camera.currentVP,currentSkyDepth)
			    && afw_projection::InfiniteDepth(historyCamera.currentVP,historySkyDepth)){
				// Legacy guide fields are unused in the native-history branch.
				cb.guideFovTanLeft=currentSkyDepth;cb.guideFovTanRight=historySkyDepth;
				// Exclude two percent of both source color borders; feather
				// historical preference over the next one percent where a
				// depth-validated current sample exists. No output crop/pass.
				cb.guideFovTanUp=ceilf(float(std::min(m_eyeWidth,m_eyeHeight))*.02f);
				cb.guideFovTanDown=ceilf(float(std::min(m_eyeWidth,m_eyeHeight))*.01f);
				cb.guideMode=-3.0f;
			}
		}
	}

	if(cb.playerMaskPadding[1]>.5f){
		static uint32_t s_viewQualityLogs[2]={};
		if(s_viewQualityLogs[outputEye]++<2){
			OOVR_LOGF("AFW ViewQuality V93 eye=%d gameProjection=%u skyDepth=(%.9f,%.9f) historyColorBorderPx=%.0f currentColorBorderPx=%.0f featherPx=%.0f cameraRelativeMotion=0.05; world skipping unchanged",
			    outputEye,unsigned(cb.guideMode<-.5f),cb.guideFovTanLeft,cb.guideFovTanRight,
			    cb.guideMode<-1.5f?cb.guideFovTanUp:0.0f,
			    cb.guideMode<-2.5f?cb.guideFovTanUp:0.0f,
			    cb.guideMode<-2.5f?cb.guideFovTanDown:0.0f);
		}
		static uint32_t s_movingHistoryLogs[2]={};
		if(s_movingHistoryLogs[outputEye]<2){
			++s_movingHistoryLogs[outputEye];
			OOVR_LOGF("AFW MovingHistory V61 eye=%d generation=%llu historyFirst=1 gameMV=%u cameraMV=%u motionEnabled=%u currentEye=%u",
			    outputEye,static_cast<unsigned long long>(m_slotGeneration[nativeTargetSlot]),
			    unsigned(sourceHasMV),unsigned(sourceHasCameraMV),unsigned(cb.mvScale>0),unsigned(stereoAvailable));
		}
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
	// Match the HLSL native-world predicate exactly. Debug/legacy modes keep
	// the general kernel; specialization changes neither inputs nor dispatches.
	const bool nativeWorld = cb.playerMaskPadding[0]>.5f && cb.playerMaskPadding[1]>.5f && cb.debugMode<.5f;
    const bool repairDemandReady=nativeWorld && stereoAvailable && nativeHands
        && !afw_runtime::denseRepairBenchmarkOverride.load()
        && !oovr_global_configuration.ASWCaptureEnabled()
        && m_depthWidth==m_eyeWidth && m_depthHeight==m_eyeHeight
        && m_nativeWorldDemandCS && m_buildRepairQueueCS && m_queuedDepthCS && m_buildQueueArgsCS
        && m_repairQueue.Prepare(m_device,m_eyeWidth,m_eyeHeight);
    const bool legacyQueue=repairDemandReady && afw_repair::Queue::GroupCount(m_eyeWidth,m_eyeHeight)<=65535
        && m_legacyWorldDemandCS && m_legacyQueuedDepthCS;
    ctx->CSSetShader(repairDemandReady?(legacyQueue?m_legacyWorldDemandCS:m_nativeWorldDemandCS):nativeWorld?m_nativeWorldCS:m_warpCS,nullptr,0);
	if (nativeWorld && !(m_nativeWorldLoggedEyes & (1u << outputEye))) {
		m_nativeWorldLoggedEyes |= 1u << outputEye;
		OOVR_LOGF("AFW native world V75 eye=%d specialized=1", outputEye);
	}
	ID3D11ShaderResourceView* mvSRV = cb.mvScale != 0.0f
	    ? (guideAvailable
	        ? m_srvMV[nativeTargetSlot][guideEye]
	        : m_srvMV[sourceSlot][sourceEye])
	    : nullptr;
	ID3D11ShaderResourceView* historyMvSRV = (sourceHasMV
	    || guideAvailable || cb.yawMode > 0.5f || cb.cameraMode > 0.5f)
	    ? m_srvMV[sourceSlot][sourceEye] : nullptr;
	ID3D11ShaderResourceView* nativeTargetSRV =
	    (!m_afwCaptureNativeFrameArmed && nativeTargetSlot >= 0
	        && nativeTargetSlot < (int)kCacheSlotCount)
	    ? ColorView(nativeTargetSlot,outputEye) : nullptr;
	ID3D11ShaderResourceView* srvs[] = {
		ColorView(sourceSlot,sourceEye), mvSRV,
		m_srvDepth[sourceSlot][sourceEye], nativeTargetSRV,
		historyMvSRV,
		sourceHasCameraMV ? m_srvCameraMV[sourceSlot][sourceEye] : nullptr,
		stereoAvailable ? ColorView(nativeTargetSlot,guideEye) : nullptr,
		stereoAvailable ? m_srvDepth[nativeTargetSlot][guideEye] : nullptr,
		cb.historyPlayerMaskAvailable > 0.5f ? m_srvFPMask[sourceSlot][sourceEye] : nullptr,
		cb.otherPlayerMaskAvailable > 0.5f ? m_srvFPMask[nativeTargetSlot][guideEye] : nullptr,
		nativeHands ? m_srvFPMask[nativeTargetSlot][outputEye] : nullptr,
		nativeHands ? m_srvDepth[nativeTargetSlot][outputEye] : nullptr,
		nativeHands ? m_srvMV[nativeTargetSlot][outputEye] : nullptr
	};
	ctx->CSSetShaderResources(0, static_cast<UINT>(sizeof(srvs)/sizeof(srvs[0])), srvs);
	ID3D11UnorderedAccessView* uavs[] = {
		m_uavOutput[outputEye],
		collectAlignment ? m_alignmentStatsUAV : nullptr,
		m_uavWarpMotion[outputEye],
		m_uavWarpDepth[outputEye]
	};
	ctx->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
	ctx->CSSetConstantBuffers(0, 1, &m_constantBuffer);
	ctx->CSSetSamplers(0, 1, &m_linearSampler);

	// CSMain, CSNativeWorld and CSNativeHands use 8x16; edge threads retain bounds checks.
	uint32_t groupsX = (m_eyeWidth + 7) / 8;
	uint32_t groupsY = (m_eyeHeight + 15) / 16;
	static const std::string handTrailMetadata =
	    "runtime=native_hands_v11\nreference=stage_provenance_NOT_full_native_goal\n"
	    "target_color=retained_current_hand_shading_and_skipped_world_NOT_native_world\n"
	    "masks=original_geometry_coverage_validated_against_submit_depth_NOT_final_color_support\n"
	    "facts_u64=version,history_generation,target_generation,history_eye,target_eye,other_eye,history_first,history_display_time,target_display_time\n"
	    "camera_struct=currentVP16,previousVP16,cameraClipToClip16,valid_u32,view16,actorPosition3,cameraPosition3,originDelta3,geometryValid_u32\n";
	const bool captureHandTrail = temporalAFW && handTrail.Begin(ctx,
	    nativeHands && cb.playerMaskPadding[1]>.5f && cb.debugMode<.5f,
	    outputEye, validTargetSlot ? m_slotGeneration[nativeTargetSlot] : 0,
	    handTrailRoot, handTrailMetadata);
	// End also runs on the existing early-failure exits. Only diagnostics change.
	struct EndHandTrail {
		afw_hand_trail::Capture* capture; ID3D11DeviceContext* context;
		bool awaitingUI=false;
		~EndHandTrail() { if(capture&&!awaitingUI) capture->End(context); }
	} endHandTrail{captureHandTrail ? &handTrail : nullptr, ctx};
	if(captureHandTrail){
		const uint64_t facts[]{1,m_slotGeneration[sourceSlot],m_slotGeneration[nativeTargetSlot],
		    uint64_t(sourceEye),uint64_t(outputEye),uint64_t(guideEye),1,
		    uint64_t(m_slotDisplayTime[sourceSlot]),uint64_t(m_slotDisplayTime[nativeTargetSlot])};
		handTrail.Bytes("frame-facts",facts,sizeof(facts));
		handTrail.Bytes("warp-constants",&cb,sizeof(cb));
		handTrail.Bytes("history-camera",&m_captureCamera[sourceSlot][sourceEye],sizeof(CaptureCamera));
		handTrail.Bytes("target-camera",&m_captureCamera[nativeTargetSlot][outputEye],sizeof(CaptureCamera));
		handTrail.Bytes("other-camera",&m_captureCamera[nativeTargetSlot][guideEye],sizeof(CaptureCamera));
		handTrail.Bytes("warp-shader",s_warpShaderHLSL,strlen(s_warpShaderHLSL));
		handTrail.Bytes("stereo-shader",s_stereoScatterShaderHLSL,strlen(s_stereoScatterShaderHLSL));
		handTrail.Texture(ctx,"history-color",srvs[0]);
		handTrail.Texture(ctx,"history-depth",srvs[2]);
		handTrail.Texture(ctx,"history-mask",srvs[8]);
		handTrail.Texture(ctx,"target-color",srvs[3]);
		handTrail.Texture(ctx,"target-depth",srvs[11]);
		handTrail.Texture(ctx,"target-mask",srvs[10]);
		handTrail.Texture(ctx,"target-motion",srvs[12]);
		handTrail.Texture(ctx,"other-color",srvs[6]);
		handTrail.Texture(ctx,"other-depth",srvs[7]);
		handTrail.Texture(ctx,"other-mask",srvs[9]);
		if(handTrail.FullEye()) {
			handTrail.Texture(ctx,"history-motion",srvs[4]);
			handTrail.Texture(ctx,"history-camera-motion",srvs[5]);
		}
		OOVR_LOGF("AFW StageCapture V64: selected generation=%llu eye=%d fullEye=%u; nonblocking stage capture, world skipping unchanged",
		    static_cast<unsigned long long>(m_slotGeneration[nativeTargetSlot]),outputEye,unsigned(handTrail.FullEye()));
	}
    // Slot 4 was not touched by the original pipeline. Preserve its caller state
    // across both fused demand and the indirect repair, including early exits.
    struct RestoreRepairSlot {
        ID3D11DeviceContext* ctx;ID3D11UnorderedAccessView* old=nullptr;bool active;
        RestoreRepairSlot(ID3D11DeviceContext* c,bool a):ctx(c),active(a){if(active)ctx->CSGetUnorderedAccessViews(4,1,&old);}
        ~RestoreRepairSlot(){if(active){ctx->CSSetUnorderedAccessViews(4,1,&old,nullptr);if(old)old->Release();}}
    } restoreRepairSlot(ctx,repairDemandReady);
    if(repairDemandReady){auto* demand=m_repairQueue.DemandUAV();ctx->CSSetUnorderedAccessViews(4,1,&demand,nullptr);}
	{afw_runtime::Scope kernel(afw_runtime::HistoryKernel);ctx->Dispatch(groupsX, groupsY, 1);}
    if(repairDemandReady){ID3D11UnorderedAccessView* empty=nullptr;ctx->CSSetUnorderedAccessViews(4,1,&empty,nullptr);}

	// Unbind to avoid hazards
	ID3D11ShaderResourceView* nullSRVs[13] = {};
	ID3D11UnorderedAccessView* nullUAVs[4] = {};
	ctx->CSSetShaderResources(0, 13, nullSRVs);
	ctx->CSSetUnorderedAccessViews(0, 4, nullUAVs, nullptr);
	ctx->CSSetShader(nullptr, nullptr, 0);

	if(captureHandTrail)
		handTrail.Texture(ctx,"after-history",m_warpedOutput[outputEye]);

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

	// The current rendered eye is temporally authoritative. Forward-projecting
	// it gives every covered target pixel correct current animation and exact
	// depth ownership; uncovered target pixels retain the same-eye temporal warp
	// produced above. Keep diagnostic display modes untouched.
	bool stereoApplied = false;
    bool targetQueueReady = false;
	if (stereoAvailable && cb.debugMode < 0.5f) {
		stereoApplied = ApplyStereoForwardReprojection(nativeTargetSlot, guideEye,
		        sourceSlot, sourceEye, outputEye, ctx, targetPose, targetFov,
		        cb, repairDemandReady, legacyQueue, targetQueueReady);
		if (!stereoApplied) {
			static uint32_t s_stereoScatterFailures = 0;
			if (s_stereoScatterFailures++ < 8)
				OOVR_LOG("AFW: forward stereo reprojection failed; retaining temporal result");
		}
	}

	if(captureHandTrail){
		handTrail.Texture(ctx,"after-stereo",m_warpedOutput[outputEye]);
		const uint32_t dispatched = stereoApplied ? 1 : 0;
		handTrail.Bytes("stereo-dispatched",&dispatched,sizeof(dispatched));
		if(stereoApplied)
			handTrail.Bytes("stereo-constants",&m_lastStereoWorldConstants[outputEye],sizeof(WarpConstants));
	}

	if(nativeHands && cb.debugMode<.5f){
		afw_runtime::Scope nativeTiming(afw_runtime::NativeHands);
		cb.cameraMode=targetQueueReady?-1.0f:0.0f;
		if(FAILED(ctx->Map(m_constantBuffer,0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return false;
		memcpy(mapped.pData,&cb,sizeof(cb));ctx->Unmap(m_constantBuffer,0);
		ctx->CSSetShader(m_nativeHandsCS,nullptr,0);ctx->CSSetConstantBuffers(0,1,&m_constantBuffer);
		ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);
		if(targetQueueReady)m_targetQueue.Run(ctx,m_nativeHandsCS);
        else ctx->Dispatch(groupsX,groupsY,1);
		ctx->CSSetShaderResources(0,13,nullSRVs);ctx->CSSetUnorderedAccessViews(0,4,nullUAVs,nullptr);
		ctx->CSSetShader(nullptr,nullptr,0);
		static uint64_t handCompositeCount=0;
		if(++handCompositeCount<=4 || handCompositeCount%300==0)
			OOVR_LOGF("AFW NativeHands v11: COMPOSITED generation=%llu eye=%d count=%llu historyFirst=%d; same-eye native tuple, cross-eye body OFF, world skipping ON",
			    static_cast<unsigned long long>(m_slotGeneration[nativeTargetSlot]),outputEye,static_cast<unsigned long long>(handCompositeCount),cb.playerMaskPadding[1]>.5f?1:0);
	}

	if(captureHandTrail){
		handTrail.Texture(ctx,"after-native-hands",m_warpedOutput[outputEye]);
		handTrail.Texture(ctx,"output-motion",m_warpMotionOutput[outputEye]);
		handTrail.Texture(ctx,"output-depth",m_warpDepthOutput[outputEye]);
		const uint32_t completed = 1;
		handTrail.Bytes("pipeline-complete",&completed,sizeof(completed));
		endHandTrail.awaitingUI=handTrail.FullEye();
	}

	if (temporalAFW) {
		CaptureAFWDiagnostics(sourceSlot, sourceEye, outputEye, nativeTargetSlot,
		    ctx, targetPose, targetFov, cb);
	}

	return true;
}

bool ASWProvider::SubmitWarpedOutput(ID3D11DeviceContext* ctx, bool submitDepth)
{
	afw_runtime::Scope timing(afw_runtime::Output);
	if (!m_ready || m_publishedSlot < 0 || m_pendingIdentityColorEye>=0) return false;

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
	FinishAFWTemporalCapture(ctx);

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
	if (m_afwCaptureAtlasConstants) {
		m_afwCaptureAtlasConstants->Release();
		m_afwCaptureAtlasConstants = nullptr;
	}
	if (m_constantBuffer) { m_constantBuffer->Release(); m_constantBuffer = nullptr; }
	if (m_afwCaptureAtlasCS) {
		m_afwCaptureAtlasCS->Release();
		m_afwCaptureAtlasCS = nullptr;
	}
	if (m_stereoScatterColorCS) {
		m_stereoScatterColorCS->Release();
		m_stereoScatterColorCS = nullptr;
	}
	if (m_stereoBodyResolveCS) {
		// Native hand shader is independent of the stereo-body route.
		m_stereoBodyResolveCS->Release();
		m_stereoBodyResolveCS = nullptr;
	}
	if(m_nativeHandsCS){m_nativeHandsCS->Release();m_nativeHandsCS=nullptr;}
	if (m_stereoBodyDepthCS) {
		m_stereoBodyDepthCS->Release();
		m_stereoBodyDepthCS = nullptr;
	}
	if (m_stereoScatterDepthCS) {
		m_stereoScatterDepthCS->Release();
		m_stereoScatterDepthCS = nullptr;
	}
	if (m_warpCS) { m_warpCS->Release(); m_warpCS = nullptr; }
	if (m_nativeWorldCS) { m_nativeWorldCS->Release(); m_nativeWorldCS = nullptr; }
    if(m_nativeWorldDemandCS){m_nativeWorldDemandCS->Release();m_nativeWorldDemandCS=nullptr;}
    if(m_buildRepairQueueCS){m_buildRepairQueueCS->Release();m_buildRepairQueueCS=nullptr;}
    if(m_queuedDepthCS){m_queuedDepthCS->Release();m_queuedDepthCS=nullptr;}
    if(m_legacyWorldDemandCS){m_legacyWorldDemandCS->Release();m_legacyWorldDemandCS=nullptr;}
    if(m_legacyQueuedDepthCS){m_legacyQueuedDepthCS->Release();m_legacyQueuedDepthCS=nullptr;}
    if(m_buildQueueArgsCS){m_buildQueueArgsCS->Release();m_buildQueueArgsCS=nullptr;}
    if(m_buildTargetQueueCS){m_buildTargetQueueCS->Release();m_buildTargetQueueCS=nullptr;}
    if(m_queuedColorCS){m_queuedColorCS->Release();m_queuedColorCS=nullptr;}
	m_nativeWorldLoggedEyes = 0;
	if (m_device) { m_device->Release(); m_device = nullptr; }

	m_eyeWidth = 0;
	m_eyeHeight = 0;
	m_outputWidth = 0;
	m_outputHeight = 0;
	m_warpUpscaleCallback = nullptr;
	OOVR_LOG("ASW: Shutdown");
}
