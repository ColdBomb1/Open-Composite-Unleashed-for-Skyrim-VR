# AFW native hands v16: localized pre-HDR brightness asymmetry

## v15 capture evidence

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-139920-2398974109`.

Both samples completed, with 180 planes / 55,181,080 bytes each and no sample failure file. Sample 1 is sequence 2808, real world eye 1; sample 2 is sequence 2995, real world eye 0. The existing v14 original-HDR correction is still active. This capture contains original game processing, not the generated AFW warp or a full native-world goal.

Audit output, including original-pixel stage PNGs:
`OpenCompositeSkyrimVR/tests/artifacts/v15-independent-final-audit/audit.json`.

Within each same-eye, same-frame, same-crop comparison, original post-deferred, `ISCopySubRegionCS/Dispatch` source t0, its destination-after, and the next `final-draw43` source t0 / destination-before are byte-exact. `final-draw43` is the first observed original fullscreen draw in the new gap window. Its **scope is empty**; `post_copy_pre_hdr` is an observation phase, not an engine shader name.

| Sample | Real eye | Real-eye RGB pixels changed by draw 43 | Skipped-eye RGB pixels changed | Exact factor-and-quantization matches |
| --- | ---: | ---: | ---: | ---: |
| 1 | 1 | 262,144 / 262,144 | 0 / 262,144 | 262,144 / 262,144 |
| 2 | 0 | 262,144 / 262,144 | 0 / 262,144 | 262,144 / 262,144 |

Every real-eye output RGB component equals source RGB multiplied by the captured PS b2 float at byte offset 28, **0.8333333134651184**, then truncated to R11G11B10 mantissa precision. Maximum numerical residual is exactly zero in both crops. The observed approximately 17% loss is therefore localized to this original draw, not inferred from stereo correspondence or the final displayed hand alone.

## Original draw, state and resource continuity

`final-draw43` is `DrawIndexed(6, 0, 0)`, a full-screen quad: four vertices at clip-space corners, UVs 0..1, indices `0,1,2,0,2,3`. Viewport is `0,0,5156,2578`; each eye is 2578 square. The captured 512-square rectangles are `1033,1419,1545,1931` and `3611,1419,4123,1931`.

- Effective raster has scissoring enabled and includes only the real eye: x=2578..5156 for sample 1, x=0..2578 for sample 2.
- Saved original game raster query succeeds and has scissoring **disabled**, with no requested scissors.
- Depth and stencil testing are disabled. Blending is disabled, all color channels writable. This is not an alpha overlay or an object mask.
- Copy 42 u0 / draw 43 t0 resource is `2786481505888`; draw 43 RTV0 is `2786481492512`. Both are R11G11B10_FLOAT. Draw 43 t1 is RGBA8 resource `2786481512928`; its captured crops are zero. Depth t2 is `2786481508704`.
- Draw 43 PS / VS debug labels are absent. Bound PS b2 begins with fog parameters and colors; near/far color alpha both equal the measured 5/6 factor. VS b7 is `[0,0,1,1]`.

Manifest references, identical line locations in both `sample-N.txt` files: gap begins 2183; draw kind/arguments/phase 2184-2187; resources 2192-2210; effective versus original raster 2211-2217; depth/blend 2218-2223; constant buffers 2248-2279; geometry 2280-2292; output images 2293-2298. VB0 and IB are captured. The large bound VB1 arena is explicitly omitted by the geometry size limit; its actual input-layout use was not decoded.

## Source-specific interpretation, with one remaining ambiguity

Installed `C:/SteamLibrary2/steamapps/common/SkyrimVR/Data/Shaders/ISSAOComposite.hlsl` is byte-identical to `C:/Users/JLWel/Documents/GitHub/cs-pl-vr/package/Shaders/ISSAOComposite.hlsl`, SHA256:
`4A8A0725B3103DCA8EF53DA543A3FE666C9933011F66B714E351EACAFE9AC45D`.

Its t0/t1/t2 bindings and b2 `PerGeometry` fog layout match the captured resources/constants. Under `APPLY_FOG`, line 184 applies:

```hlsl
composedColor.xyz = FogNearColor.w * lerp(composedColor.xyz, fogColor, Color::FogAlpha(fogFactor));
```

This is strong evidence for the fog-composite family and specifically suggests `ISSAOCompositeFog`. However, this draw has neither a native engine scope nor shader-bytecode identification in v15. **The exact native variant remains unconfirmed until the next scoped observation.** Do not rename the recorded empty scope, assume every SAO variant is equivalent, or deploy a guessed inverse gain on this evidence. The narrow corrective target is original fullscreen processing coverage, while retaining the omitted world-eye render and the already-correct hand motion.

## Reproduce the numerical check

From the repository root, run the existing auditor:

```powershell
python OpenCompositeSkyrimVR/tests/afw_final_color_audit.py C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-139920-2398974109 OpenCompositeSkyrimVR/tests/artifacts/v15-independent-final-audit
```

The following Python check decodes its original payloads and evaluates the captured factor. It models truncation only for the finite positive scene values present here; it is not a general R11G11B10 encoder.

```python
import sys
from pathlib import Path
import numpy as np

sys.path.insert(0, 'OpenCompositeSkyrimVR/tests')
from afw_final_color_audit import load_final

root = Path('C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-139920-2398974109')
for sample in (1, 2):
    fields, images, raw, layouts, budget = load_final(root / f'sample-{sample}.txt')
    eye = fields['source_eye']
    source = images[f'final-draw43-source-t0-before-eye{eye}'][..., :3]
    output = images[f'final-draw43-destination-after-eye{eye}'][..., :3]
    factor = np.frombuffer(raw['final-draw43-ps-b2'], dtype='<f4')[7]
    predicted = (source * factor).astype(np.float32)
    bits = predicted.view(np.uint32)
    for channel, shift in enumerate((17, 17, 18)):
        bits[..., channel] &= np.uint32(0xffffffff ^ ((1 << shift) - 1))
    exact_pixels = int(np.all(output == predicted, axis=2).sum())
    max_error = float(np.abs(output - predicted).max())
    print(sample, float(factor), exact_pixels, max_error)
```

Expected output:

```text
1 0.8333333134651184 262144 0.0
2 0.8333333134651184 262144 0.0
```

## What this capture does not establish

Gap quotas were explicit: four image events (draws 43-46), fourteen metadata events, approximately 32 KiB. Sample 1 omits 237 of 251 seen gap events; sample 2 omits 253 of 267. Draws 47-56 have metadata only (`gap_image_limit`); named HDR 57 and overlay 58 remain captured. See manifest lines 3343-3354. No claim of complete intermediate producer coverage is warranted.

The later HDR t1 resource is different (`2786481503776`). Comparing draw 43 output to that input, changed RGB pixels are 942 / 11,888 in sample 1 eyes 0/1, and 7,308 / 0 in sample 2. Maximum difference is .015625 and median RGB ratio is 1 in each comparison: small later differences remain, but not the uniform 5/6 loss. Overlay 58 before/after is unchanged and its output matches Submit byte-exact in all four crops. These facts do not establish every intervening copy or draw.

The hand-shaped distorted background remains a separate warp-stage issue. This capture cannot establish its origin or validate a fix for it. Preserve the working motion correction; see `AFW-native-hand-ring-audit-20260909.md` for the separate stage-capture proposal.

## Narrow v16 test implementation

Added only the verified native `ISSAOCompositeFog` Render and Dispatch scope wrappers, bringing the total to 22. Correction requires the exact **Render** scope plus the current visible-hands trial, gameplay, same control sequence, active AFW raster suppression, current bridge main-depth identity, and ordinary `DrawIndexed(6,0,0)`. Dispatch, SAO, SAOFog, unnamed quads and other layouts do not qualify. If the inferred native identity is wrong, the correction does not activate; the next capture will expose that rather than silently broadening the exemption.

`Pass::SAOCompositeFog=3` extends the existing request ABI without changing its size. The shared classifier requires full SBS R11G11B10 input t0 and output RTV0, RGBA8 t1 and a separate D24 texture through R24 SRV t2, all single mip/sample/array and exact extents/views. Existing full viewport, geometry, depth/stencil, blend, predicate and side-effect checks remain. The HDR layout stays unchanged. Original shader, constants, textures, native stencil, and original game raster execute exactly once; AFW raster/scissors are restored immediately afterward. No guessed 5/6 constant, mask change, cross-eye color copy or shader substitution is introduced. Fog and HDR acceptance/rejection counters are separated by pass for bounded startup receipts.

The performance cost is additional **omitted-eye fullscreen fog shading**, not another draw call or restored second-eye world geometry. It is not free and has not yet been measured in game. The current timing trial reports aggregate native-hands/depth candidate cost, not isolated fog cost; capture readback also contaminates some samples. Preserve that distinction in later comparisons. Copied depth freshness and spatial fog quality beyond the near-hand crop remain unproven by v15.

No AFW warp/motion, disocclusion, DLSS, INI or Community Shaders edits. The distorted hand-shaped background remains unresolved.

## Verification

- Production Input Release build and isolated OC `build_capture_review` / `OCOVR` Release build passed. Existing unrelated Input C4244/C4211/C4189 warnings remain.
- NativeImageSpace GPU fixtures: **524,801 checks / 104 original callbacks** on hardware+debug and WARP+debug, no D3D warnings/errors. They retain HDR regression cases, vary Fog constants and eye parity, compare corrected output byte-exact with an actual native-raster fixture goal, preserve depth/stencil, and verify subsequent ordinary draws remain eye-clipped. These are synthetic contract tests, not a reproduced native Skyrim shader.
- All 22 native Render/Dispatch lifecycle/forwarding tests pass.
- Final-color capture regression: 790 checks each on hardware+debug and WARP+debug. Python final-color auditor: 34 tests pass.
- Independent scope/layout/callback review found no blocker. Dev and isolated helper hashes match: `6E370E89574424161094D1BA9064382A0D55185BA2FCCC7FEABC25AB9CE76FEB`. Only the focused helper and export changes were synchronized to the isolated OC source; broad development OC was not deployed.

## Deployment and next test

With SkyrimVR closed, backed up prior OC v14 / Input v15, both INIs and v15 run logs to `build_clean_vs/afw_backups/20260909-native-hands-v16-fog-transfer/`. Verified the existing deployment hashes before overwriting; deployed the new binaries to both game and Vortex staging and verified each against its built source:

- OC v16: `E591009F56D1EA4E33BCD2946E3FE64224460955F9BD9B90405396486256ADE0`.
- Input v16: `E591E6754F4794A826D1AFECCA84386DE6562D63F3D01641658AEC40E482BBDF`.
- Both INIs remain `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Armed only game-root `AFWNativeHands.request` and `NativeFinalColor.request`. No HandTrail or other capture marker is armed. Load the usual save, keep hands visible in the lower middle and stand still for about 40 seconds. Then test gentle head and hand movement, returning to the same stationary position afterward. Stay in gameplay for about three minutes total, avoiding menus until quitting, so the existing 120-second candidate and recovery phases can finish. Exact user timing or feeling a hitch is unnecessary.

Primary question: did alternating hand brightness stop without reintroducing colored motion trails? Check logs for pass=3 acceptance and capture for actual `ISSAOCompositeFog` scope with original raster and consistent processing in both eyes. Do not claim in-game success before that run. The separate hand-shaped background ring is expected to remain. No commit or push; unrelated dirty work preserved.
