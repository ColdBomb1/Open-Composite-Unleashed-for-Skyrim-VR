"""Stage compact-coordinate shader variants; never edit the installed shaders.

VR camera-buffer layouts stay native. AFW_COMPACT_EYE selects a physical camera
independently of the sole image slot. This is a foundation, not a live enable
switch: target/view setup, all shader permutations and temporal ownership must
be qualified before these variants can be used in the game.
"""
import argparse
import hashlib
import json
from pathlib import Path


DOMAIN = '''#ifndef AFW_COMPACT_DOMAIN_HLSLI
#define AFW_COMPACT_DOMAIN_HLSLI
#if defined(AFW_COMPACT_EYE)
#if !defined(VR) || (AFW_COMPACT_EYE != 0 && AFW_COMPACT_EYE != 1)
#error Compact domain requires VR and physical eye 0 or 1
#endif
#define AFW_COMPACT_DOMAIN 1
#define AFW_DEFAULT_PHYSICAL_EYE AFW_COMPACT_EYE
#else
#define AFW_COMPACT_DOMAIN 0
#define AFW_DEFAULT_PHYSICAL_EYE 0
#endif
#endif
'''


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError('Missing or ambiguous compact-domain anchor: ' + old[:90])
    return source.replace(old, new)


def patch_vr(source):
    source = replace_once(source, '#define __VR_DEPENDENCY_HLSL__',
                          '#define __VR_DEPENDENCY_HLSL__\n#include "Common/AFWCompactDomain.hlsli"')
    for old, new in (
        ('uv.x = (uv.x + (float)a_eyeIndex) / 2;', '#if !AFW_COMPACT_DOMAIN\n\t\tuv.x = (uv.x + (float)a_eyeIndex) / 2;\n#endif'),
        ('uv.x = 2 * uv.x - (float)a_eyeIndex;', '#if !AFW_COMPACT_DOMAIN\n\t\tuv.x = 2 * uv.x - (float)a_eyeIndex;\n#endif'),
        ('return (texCoord.x >= 0.5) ? 1 : 0;', '#if AFW_COMPACT_DOMAIN\n\t\treturn AFW_COMPACT_EYE;\n#else\n\t\treturn (texCoord.x >= 0.5) ? 1 : 0;\n#endif'),
        ('return monoUV * float2(bufferDim.x * 0.5, bufferDim.y);', '#if AFW_COMPACT_DOMAIN\n\t\treturn monoUV * bufferDim;\n#else\n\t\treturn monoUV * float2(bufferDim.x * 0.5, bufferDim.y);\n#endif'),
        ('normalizedCoord.x = 2.0 * (-0.5 + abs(2.0 * (uv.x - 0.5)));', '#if AFW_COMPACT_DOMAIN\n\t\tnormalizedCoord.x = 2.0 * uv.x - 1.0;\n#else\n\t\tnormalizedCoord.x = 2.0 * (-0.5 + abs(2.0 * (uv.x - 0.5)));\n#endif'),
        ('uv.x = clamp(uv.x, eyeIndex == 0 ? 0.0f : 0.5f, eyeIndex == 0 ? 0.5f : 1.0f);', '#if AFW_COMPACT_DOMAIN\n\t\tuv.x = saturate(uv.x);\n#else\n\t\tuv.x = clamp(uv.x, eyeIndex == 0 ? 0.0f : 0.5f, eyeIndex == 0 ? 0.5f : 1.0f);\n#endif'),
        ('int halfWidth = (int)((uint)frameDim.x >> 1);\n\t\tpx.x = clamp(px.x, eyeIndex == 0 ? 0 : halfWidth, eyeIndex == 0 ? (halfWidth - 1) : ((int)frameDim.x - 1));', '#if AFW_COMPACT_DOMAIN\n\t\tpx.x = clamp(px.x, 0, (int)frameDim.x - 1);\n#else\n\t\tint halfWidth = (int)((uint)frameDim.x >> 1);\n\t\tpx.x = clamp(px.x, eyeIndex == 0 ? 0 : halfWidth, eyeIndex == 0 ? (halfWidth - 1) : ((int)frameDim.x - 1));\n#endif'),
    ):
        source = replace_once(source, old, new)
    # This installed helper's float2 overload divides only X. Repair it in the
    # compact branch, keeping the native branch byte-for-byte equivalent.
    source = replace_once(source, 'screenPosition.x /= a_resolution.x;',
                          '#if AFW_COMPACT_DOMAIN\n\t\treturn screenPosition;\n#else\n\t\tscreenPosition.x /= a_resolution.x;\n#endif')
    for name in ('VS', 'PS'):
        signature = 'uint GetEyeIndexVS(uint instanceID = 0)' if name == 'VS' else 'uint GetEyeIndexPS(float4 position, float4 offset = 0.0.xxxx)'
        source = replace_once(source, signature + '\n    {', signature + '\n    {\n#if AFW_COMPACT_DOMAIN\n        return AFW_COMPACT_EYE;\n#endif')
    source = replace_once(source, '\t\tfloat placementStereo = StereoEnabled;',
                          '''#if AFW_COMPACT_DOMAIN
        vsout.VRPosition = clipPos;
        vsout.ClipDistance = vsout.CullDistance = 1.0f;
        return vsout;
#endif
\t\tfloat placementStereo = StereoEnabled;''')
    # A previously scoped eye lease must not override the immutable compact
    # shader's camera index in Effect/Water/etc.
    source = replace_once(source, 'return AFWEngineEyeControl.x == 0x41465736u &&',
                          '#if AFW_COMPACT_DOMAIN\n    return false;\n#else\n    return AFWEngineEyeControl.x == 0x41465736u &&')
    source = replace_once(source, 'AFWEngineEyeControl.w == 1u;', 'AFWEngineEyeControl.w == 1u;\n#endif')
    # Camera arrays still describe both physical eyes. Image ownership is a
    # different contract: only the selected eye has current scene pixels.
    source = replace_once(source, '\tvoid ResolveMonoUVForEye(float3 monoUV, uint eyeIndex, out float2 sampleUV, out uint sampleEyeIndex)', '''	bool ImageOwnsEye(uint eyeIndex)
	{
#if AFW_COMPACT_DOMAIN
		return eyeIndex == AFW_COMPACT_EYE;
#else
		return eyeIndex < 2;
#endif
	}
	void ResolveMonoUVForEye(float3 monoUV, uint eyeIndex, out float2 sampleUV, out uint sampleEyeIndex)''')
    source = replace_once(source, '\t\tsampleEyeIndex = eyeIndex;\n#\tifdef VR', '''		sampleEyeIndex = eyeIndex;
#if AFW_COMPACT_DOMAIN
		// Keep offscreen rays offscreen. Never alias missing partner pixels to
		// the sole texture, even though its camera matrix is available.
		if (!ImageOwnsEye(eyeIndex)) {
			sampleUV = float2(-1, -1);
			sampleEyeIndex = AFW_COMPACT_EYE;
		}
#elif defined(VR)''')
    source = replace_once(source, '\t\tresult.backCheckPassed = false;\n\n\t\tuint otherEyeIndex', '''		result.backCheckPassed = false;
#if AFW_COMPACT_DOMAIN
		// Stereo exchange is unavailable; callers retain their source-eye
		// effect (including the local shadow blur preceding this helper).
		return result;
#endif

		uint otherEyeIndex''')
    source = replace_once(source, '\t\tfloat depthDiff = abs(depth - otherEyeDepth);', '''#if AFW_COMPACT_DOMAIN
		result.valid = result.backCheckPassed = false;
		result.blendWeight = 0;
		return;
#endif
		float depthDiff = abs(depth - otherEyeDepth);''')
    source = replace_once(source, '\t\treturn ConvertToStereoUV(float3(resolvedUV, monoUV.z), resolvedEye);', '''#if AFW_COMPACT_DOMAIN
		// Preserve invalid/offscreen coordinates for the caller's bounds test.
		return float3(resolvedUV, monoUV.z);
#else
		return ConvertToStereoUV(float3(resolvedUV, monoUV.z), resolvedEye);
#endif''')
    return source


def patch_frame(source):
    source = replace_once(source, '#define __FRAMEBUFFER_DEPENDENCY_HLSL__',
                          '#define __FRAMEBUFFER_DEPENDENCY_HLSL__\n#include "Common/AFWCompactDomain.hlsli"')
    # Only these two blocks describe packed texture bounds. VR declarations and
    # all camera math retain the original two-array ABI.
    source = replace_once(source, '#if defined(VR)\n\t\t// VR uses side-by-side',
                          '#if defined(VR) && !AFW_COMPACT_DOMAIN\n\t\t// VR uses side-by-side')
    source = replace_once(source, '#if defined(VR)\n\t\tbool isRight = screenPosition.x >= 0.5;',
                          '#if defined(VR) && !AFW_COMPACT_DOMAIN\n\t\tbool isRight = screenPosition.x >= 0.5;')
    if source.count('uint a_eyeIndex = 0') != 3:
        raise ValueError('Unexpected default camera helper layout')
    return source.replace('uint a_eyeIndex = 0', 'uint a_eyeIndex = AFW_DEFAULT_PHYSICAL_EYE')


def patch_shadow_raymarch(source):
    source = replace_once(source, '#include "Common/FoveatedMask.hlsli"',
                          '#include "Common/AFWCompactDomain.hlsli"\n#include "Common/FoveatedMask.hlsli"')
    source = source.replace('defined(RIGHT)', 'defined(RIGHT) && !AFW_COMPACT_DOMAIN')
    source = replace_once(source, '''#if defined(VR)
		// VR side-by-side: halve x to map stereo pixel coords to texture UV.''', '''#if defined(VR)
#if AFW_COMPACT_DOMAIN
		bool coord_out_of_eye = any(coord < 0) || any(coord >= inParameters.DynamicRes);
		bool coord_offset_out_of_eye = any(coord_with_offset < 0) || any(coord_with_offset >= inParameters.DynamicRes);
#else
		// VR side-by-side: halve x to map stereo pixel coords to texture UV.''')
    source = replace_once(source, '''		// Clamp cross-eye depth reads to FarDepthValue''', '''#endif
		// Clamp cross-eye depth reads to FarDepthValue''')
    source = replace_once(source, '''#	if defined(VR)
	// Enforce strict per-eye write bounds''', '''#if AFW_COMPACT_DOMAIN
	uint outputWidth, outputHeight;
	inParameters.OutputTexture.GetDimensions(outputWidth, outputHeight);
	if (any(write_xy < 0) || write_xy.x >= outputWidth || write_xy.y >= outputHeight)
		return;
#endif
#	if defined(VR)
	// Enforce strict per-eye write bounds''')
    return source


def patch_motion(source):
    # Water uses this overload without an explicit camera index. Camera 1's
    # compact motion image must not silently contain camera 0's velocity.
    return replace_once(source, 'uint a_eyeIndex = 0', 'uint a_eyeIndex = AFW_DEFAULT_PHYSICAL_EYE')


def patch_gi_common(source):
    # Texture mips round down, whereas multiplication alone leaves fractional
    # bounds/reciprocals on odd native eye grids. Preserve native math and the
    # effect's resolution choice; compact pixel coordinates use integer mips.
    for factor in ('0.5', '0.25'):
        source = replace_once(source, '#\tdefine OUT_FRAME_DIM (FrameDim * ' + factor + ')',
                              '#\tif AFW_COMPACT_DOMAIN\n#\t\tdefine OUT_FRAME_DIM max(floor(FrameDim * ' + factor + '), 1.0)\n#\telse\n#\t\tdefine OUT_FRAME_DIM (FrameDim * ' + factor + ')\n#\tendif')
    for multiplier in ('2', '4'):
        source = replace_once(source, '#\tdefine RCP_OUT_FRAME_DIM (RcpFrameDim * ' + multiplier + ')',
                              '#\tif AFW_COMPACT_DOMAIN\n#\t\tdefine RCP_OUT_FRAME_DIM (1.0 / OUT_FRAME_DIM)\n#\telse\n#\t\tdefine RCP_OUT_FRAME_DIM (RcpFrameDim * ' + multiplier + ')\n#\tendif')
    source = replace_once(source, '\treturn max(1u, (uint)round(frameWidth * 0.5));', '''#if AFW_COMPACT_DOMAIN
	return max(1u, (uint)round(frameWidth));
#else
	return max(1u, (uint)round(frameWidth * 0.5));
#endif''')
    source = replace_once(source, '\tint minX = (int)(eyeWidth * eyeIndex);', '''#if AFW_COMPACT_DOMAIN
	int minX = 0;
#else
	int minX = (int)(eyeWidth * eyeIndex);
#endif''')
    source = replace_once(source, '\tif (eyeIndex == 0) {\n\t\tmaxUV.x = 0.5 - halfPixelX;', '''#if AFW_COMPACT_DOMAIN
	minUV.x = halfPixelX;
	maxUV.x = 1.0 - halfPixelX;
#else
	if (eyeIndex == 0) {
		maxUV.x = 0.5 - halfPixelX;''')
    source = replace_once(source, '\t\tminUV.x = 0.5 + halfPixelX;\n\t}', '\t\tminUV.x = 0.5 + halfPixelX;\n\t}\n#endif')
    source = replace_once(source, '\tconst float minX = ((float)(eyeWidth * eyeIndex) + 0.5) / safeTexWidth;\n\tconst float maxX = ((float)(eyeWidth * (eyeIndex + 1)) - 0.5) / safeTexWidth;', '''#if AFW_COMPACT_DOMAIN
	const float minX = 0.5 / safeTexWidth;
	const float maxX = ((float)eyeWidth - 0.5) / safeTexWidth;
#else
	const float minX = ((float)(eyeWidth * eyeIndex) + 0.5) / safeTexWidth;
	const float maxX = ((float)(eyeWidth * (eyeIndex + 1)) - 0.5) / safeTexWidth;
#endif''')
    return source


def patch_gi_prefilter(source):
    return replace_once(source, '\tuint eyeWidth = max(1u, (uint)round(FrameDim.x * 0.5));\n\tuint eyeMin = eyeIndex * eyeWidth;', '''#if AFW_COMPACT_DOMAIN
	uint eyeWidth = max(1u, (uint)round(FrameDim.x));
	uint eyeMin = 0;
#else
	uint eyeWidth = max(1u, (uint)round(FrameDim.x * 0.5));
	uint eyeMin = eyeIndex * eyeWidth;
#endif''')


def patch_gi_blur(source):
    return replace_once(source, '#ifdef VR\n\t\t\tfloat3 worldSamplePos', '#if defined(VR) && !AFW_COMPACT_DOMAIN\n\t\t\tfloat3 worldSamplePos')


def patch_gi_history(source):
    source = replace_once(source, 'void readHistory(', '''#if AFW_COMPACT_DOMAIN && defined(REPROJECTION)
#include "ScreenSpaceGI/AFWGIHistory.hlsli"
#define AFW_HISTORY_NORMAL , curr_world_normal
#else
#define AFW_HISTORY_NORMAL
#endif

void readHistory(''')
    source = replace_once(source, 'float bilinear_weight,', '''float bilinear_weight
#if AFW_COMPACT_DOMAIN && defined(REPROJECTION)
    , float3 curr_world_normal
#endif
    ,''')
    source = replace_once(source, '#ifdef VR\n\tpixCoord = ClampPixelCoordToEye', '''#if AFW_COMPACT_DOMAIN
    // Reject unavailable bilinear taps rather than duplicating edge texels.
    if (any(pixCoord < 0) || any(pixCoord >= int2(OUT_FRAME_DIM)))
        return;
#elif defined(VR)
\tpixCoord = ClampPixelCoordToEye''')
    start = '\tif (abs(curr_depth - prev_depth) > curr_depth * DepthDisocclusion * 3)'
    end = '\tprev_pos = ViewToWorldPosition(prev_pos, PrevInvViewMat[eyeIndex]) + FrameBuffer::CameraPreviousPosAdjust[eyeIndex].xyz;'
    a, b = source.index(start), source.index(end) + len(end)
    native = source[a:b]
    source = source[:a] + '''#if AFW_COMPACT_DOMAIN && defined(REPROJECTION)
    if (!isfinite(prev_depth) || prev_depth < FP_Z)
        return;
    float3 prev_pos = AFWHistoryWorldPosition(screen_pos, prev_depth);
    float3 prev_normal = GBuffer::DecodeNormal(prev_geo.yz);
    if (!all(isfinite(prev_pos)) || dot(curr_world_normal, prev_normal) < AFWHistoryTolerances.y)
        return;
#else
''' + native + '\n#endif' + source[b:]
    # Initialize every compact output, including first-person/invalid history.
    # Native mode preserves its original program and reflected register ABI.
    source = replace_once(source, '\tconst float2 frameScale = FrameDim * RcpTexDim;', '''#if AFW_COMPACT_DOMAIN
    if (any(pixCoord >= uint2(OUT_FRAME_DIM)))
        return;
    outAccumFrames[pixCoord] = 1.0 / 255.0;
#ifdef TEMPORAL_DENOISER
    outRemappedAo[pixCoord] = 0;
#endif
#ifdef GI
    outRadianceDisocc[pixCoord] = 0;
    outRemappedIlY[pixCoord] = 0;
    outRemappedIlCoCg[pixCoord] = 0;
#ifdef TEMPORAL_DENOISER
    outRemappedPrevGISpecular[pixCoord] = 0;
#endif
#endif
#endif
\tconst float2 frameScale = FrameDim * RcpTexDim;''')
    source = replace_once(source, '#ifdef REPROJECTION\n\tprev_screen_pos +=', '#if defined(REPROJECTION) && !AFW_COMPACT_DOMAIN\n\tprev_screen_pos +=')
    source = replace_once(source, '#ifdef REPROJECTION\n\tif ((curr_depth', '''#ifdef REPROJECTION
#if AFW_COMPACT_DOMAIN
    float3 current_world_pos = ViewToWorldPosition(ScreenToViewPosition(screen_pos, curr_depth, eyeIndex),
        FrameBuffer::CameraViewInverse[eyeIndex]) + FrameBuffer::CameraPosAdjust[eyeIndex].xyz;
    float3 curr_world_normal = normalize(ViewToWorldVector(GBuffer::DecodeNormal(
        FULLRES_LOAD(srcCurrNormal, pixCoord, uv * frameScale, samplerLinearClamp).xy), FrameBuffer::CameraViewInverse[eyeIndex]));
    float2 native_motion = FULLRES_LOAD(srcMotionVec, pixCoord, uv * frameScale, samplerLinearClamp).xy;
    bool history_valid = AFWHistoryCoordinates(current_world_pos, native_motion, eyeIndex, prev_screen_pos);
    prev_uv = prev_screen_pos; // no stereo packing or saturating an offscreen coordinate
    if (history_valid && (curr_depth <= DepthFadeRange.y)) {
#else
\tif ((curr_depth''')
    source = replace_once(source, '// float3 curr_normal = GBuffer::DecodeNormal(srcCurrNormal[pixCoord]);', '#endif\n\t\t// float3 curr_normal = GBuffer::DecodeNormal(srcCurrNormal[pixCoord]);')
    for weights in ('(1 - bilinear_weights.x) * (1 - bilinear_weights.y)',
                    'bilinear_weights.x * (1 - bilinear_weights.y)',
                    '(1 - bilinear_weights.x) * bilinear_weights.y', 'bilinear_weights.x * bilinear_weights.y'):
        source = replace_once(source, weights + ',\n\t\t\tprev_ao', weights + ' AFW_HISTORY_NORMAL,\n\t\t\tprev_ao')
    return source


def patch_shadow_sync(source):
    return replace_once(source, '\t\tconst float eyeWidth = max(FrameDim.x * 0.5, 1.0);\n\t\tfloat2 eyePx = float2(dtid);\n\t\tif (eyeIndex == 1)\n\t\t\teyePx.x -= eyeWidth;', '''		float2 eyePx = float2(dtid);
#if AFW_COMPACT_DOMAIN
		const float eyeWidth = max(FrameDim.x, 1.0);
#else
		const float eyeWidth = max(FrameDim.x * 0.5, 1.0);
		if (eyeIndex == 1)
			eyePx.x -= eyeWidth;
#endif''')


def patch_reflections(source):
    return replace_once(source, '#\tifdef VR\n\t\t\tfloat2 centerDistance', '#\tif defined(VR) && !AFW_COMPACT_DOMAIN\n\t\t\tfloat2 centerDistance')


def patch_deferred(source):
    # The packed-era dispatch lease must not halve an already compact image.
    source = replace_once(source, '#if defined(VR)\ncbuffer AFWDeferredEyeV1', '#if defined(VR) && !AFW_COMPACT_DOMAIN\ncbuffer AFWDeferredEyeV1')
    return replace_once(source, '#if defined(VR)\n    if (AFWDeferredControl.x', '#if defined(VR) && !AFW_COMPACT_DOMAIN\n    if (AFWDeferredControl.x')


def patch_sss(source):
    anchor = '#if defined(VR) && defined(BURLEY)'
    if source.count(anchor) != 2:
        raise ValueError('Unexpected Burley entry-point wrappers')
    return source.replace(anchor, anchor + ' && !AFW_COMPACT_DOMAIN')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--shaders', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True)
    args = ap.parse_args()
    # Freeze the entire small shader tree so compilation cannot silently mix a
    # new installed include with the staged variant. Never copy ShaderCache.
    files = sorted([*args.shaders.rglob('*.hlsl'), *args.shaders.rglob('*.hlsli')])
    if not files or args.shaders.resolve() in (args.output.resolve(), *args.output.resolve().parents):
        raise ValueError('Output must be outside the installed shader tree')
    if (args.output / 'shader-domain-manifest.json').exists():
        raise ValueError('Use a fresh staging directory; preserve existing verification evidence')
    proof = []
    for path in files:
        data = path.read_bytes()
        relative = path.relative_to(args.shaders)
        dest = args.output / 'native' / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        proof.append(dict(path=relative.as_posix(), sha256=hashlib.sha256(data).hexdigest()))
    patches = {'Common/VR.hlsli': patch_vr, 'Common/FrameBuffer.hlsli': patch_frame,
               'Common/MotionBlur.hlsli': patch_motion,
               'ScreenSpaceGI/common.hlsli': patch_gi_common,
               'ScreenSpaceGI/prefilterDepths.cs.hlsl': patch_gi_prefilter,
               'ScreenSpaceGI/prefilterRadiance.cs.hlsl': patch_gi_prefilter,
               'ScreenSpaceGI/blur.cs.hlsl': patch_gi_blur,
               'ScreenSpaceGI/radianceDisocc.cs.hlsl': patch_gi_history,
               'ScreenSpaceShadows/StereoSyncCS.hlsl': patch_shadow_sync,
               'ScreenSpaceShadows/bend_sss_gpu.hlsli': patch_shadow_raymarch,
               'ISReflectionsRayTracing.hlsl': patch_reflections,
               'DeferredCompositeCS.hlsl': patch_deferred,
               'SubsurfaceScattering/SeparableSSSCS.hlsl': patch_sss}
    overlay = args.output / 'overlay'
    staged = []
    for relative, patch in patches.items():
        source = (args.output / 'native' / relative).read_text(encoding='utf-8-sig').replace('\r\n', '\n')
        data = patch(source).encode()
        dest = overlay / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        staged.append(dict(path=relative, sha256=hashlib.sha256(data).hexdigest()))
    (overlay / 'Common/AFWCompactDomain.hlsli').write_bytes(DOMAIN.encode('ascii'))
    staged.append(dict(path='Common/AFWCompactDomain.hlsli', sha256=hashlib.sha256(DOMAIN.encode('ascii')).hexdigest()))
    history = Path(__file__).parent / 'shaders/AFWGIHistory.hlsli'
    data = history.read_bytes()
    (overlay / 'ScreenSpaceGI/AFWGIHistory.hlsli').write_bytes(data)
    staged.append(dict(path='ScreenSpaceGI/AFWGIHistory.hlsli', sha256=hashlib.sha256(data).hexdigest()))
    # Keep an inventory for GPU qualification; a source policy is not proof of
    # full permutation coverage or correct temporal history on alternating eyes.
    unresolved = []
    helpers = ('ConvertMonoUVToOtherEye', 'ConvertStereoUVToOtherEyeStereoUV',
               'ResolveMonoUVForEye', 'ConvertStereoRayMarchUV', 'ReprojectToOtherEye', 'FinalizeStereoBlend')
    for path in files:
        relative = path.relative_to(args.shaders).as_posix()
        if relative == 'Common/VR.hlsli':
            continue
        for number, line in enumerate(path.read_text(encoding='utf-8-sig').splitlines(), 1):
            if any(name + '(' in line for name in helpers):
                unresolved.append(dict(path=relative, line=number, text=line.strip()))
    report = dict(staged=True, deployed=False, liveReady=False, vrABIUnchanged=True,
                  physicalEyeMacro='AFW_COMPACT_EYE=0 or 1', nativeFiles=proof, overlayFiles=staged,
                  crossEyeCallers=unresolved,
                  imageOwnershipPolicy='Current compact texture owns only AFW_COMPACT_EYE; absent partner exchange is invalid',
                  retainedSourceEffects=['GI and AO', 'view-space GI blur', 'local bilateral shadow blur',
                                         'SSR raymarch in source image', 'deferred composite', 'subsurface scattering'],
                  requiredBeforeLive=['allocation/view/dispatch qualification', 'shader permutation coverage',
                                      'cross-eye effect source ownership', 'temporal history ownership',
                                      'UI composition and compact submission contract'])
    (args.output / 'shader-domain-manifest.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(staged=True, shaderFiles=len(files), crossEyeCallers=len(unresolved), liveReady=False)))


if __name__ == '__main__':
    main()
