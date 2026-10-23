# V24 results: terrain prepass offset is the leading depth-contract cause

## Completed live capture

`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/DepthProvenance-144448-2507119781`
completed both requested samples with both final-eye depth crops. No deadline or
capture failure. Discovery thread 151528 differs from render owner 39632, proving
the startup-thread mismatch that v24 was built to tolerate.

- Sample 0: sequence 2717, world eye 0, 10.016 seconds, 619,184 payload bytes.
- Sample 1: sequence 2866, world eye 1, 12 seconds, 619,270 payload bytes.
- Each has 12 retained-Utility, 19 ordinary-writer and 8 depth-tested-nonwriter
  observer records. These are sampled observer invocations, not unique GPU draws
  or complete producer coverage. Per-draw before/after depth was not captured.
- Every sampled VS b12 projection factors to near approximately 13 for both
  eyes. The sampled VP matrices agree with submitted RSS to 9.17e-9 max absolute
  difference. No sampled projection at near 8.
- Most viewports have MinDepth=0, MaxDepth=0.999997973. Ordinary ordinal 640 has
  MaxDepth=0.999971986, DepthBias=-1, SlopeScaledDepthBias=-0.65. These are not a
  global 1.625 depth-scale explanation. DepthBiasClamp=-100 alone is not an
  applied bias when the actual constant/slope bias is zero.
- Submitted scalar near/far remain 5/100000, an independent uncorrected contract
  issue. History validation uses matrices, not those scalars.
- All final-depth samples are finite in [0,1]. Crops contain different hand/world
  proportions; their scalar medians are not a stereo correspondence comparison.

Audit, archived OC/Input/CS logs, frozen installed shader sources and the numerical
offset experiment are in `tests/artifacts/v24-depth-provenance/`.

## Specific shader behavior found after the matrix audit

Installed `Data/Shaders/Utility.hlsl`, OFFSET_DEPTH branch:

```hlsl
vsout.PositionCS.z += 5.0;
```

This occurs **after** multiplying by the ordinary camera VP. Thus correct draw
matrices do not certify that the shader writes ordinary geometric depth.

The local Community Shaders source at
`C:/Users/JLWel/Documents/GitHub/cs-pl-vr/src/Features/TerrainBlending.cpp`
provides the corresponding producer design:

- `GetTerrainOffsetVertexShader` compiles Utility with RENDER_DEPTH+OFFSET_DEPTH.
- `BSBatchRenderer__RenderPassImmediately` runs eligible terrain twice.
- `TerrainShaderHacks` sends the clean draw to `terrainDepth`, and the offset
  draw to kMAIN using the offset VS.
- `RenderTerrainBlendingPasses` later shades terrain and writes depth in kMAIN.
- `BlendPrepassDepths` already combines clean terrain with main depth. The
  **installed** `TerrainBlending/DepthBlend.hlsl` writes
  `min(mainDepth, TerrainDepthTexture[pixel])` to BlendedDepthTexture.

Source checkout correspondence is not a bytecode or call-sequence certification
of the installed CS DLL. The installed log confirms TerrainBlending loaded;
SettingsUser has Terrain Blending.Enabled=1 and TerrainCullDistance=1024.
Captured VS pointers were not resolved to bytecode, so do not claim the sampled
VS identity alone proves OFFSET_DEPTH was executed.

AFW's current retained Utility route admits original depth-only kMAIN draws,
including an offset draw if it otherwise qualifies. It does not inspect the VS's
depth semantics. Later ordinary terrain color/depth draws remain eye-clipped.
The fully rendered eye can therefore end with normal terrain depth while the
skipped eye retains the intermediate offset depth. Clean terrain uses a non-main
DSV; AFW's `UpdateAFWRasterScopeForTarget` restores original raster state for that
target. It may already be available in both eyes without additional rendering.

This is a much more specific mechanism than a global near-plane or hand-mask
error. It does not yet explain every UI, view-dependent parallax or edge issue.

## Independent prediction on the old capture

For the measured conventional projection, clip Z = A*z+B, clip W=z, with
B approximately -13.0004778. Adding 5 to clip Z produces an inverse-distance
term B+5, approximately -8.0004778. For an offset terrain pixel only:

`ordinaryNdcZ = A + (offsetNdcZ - A) * B/(B+5)`.

The predicted factor is 1.62496267, independent of fitting captured depth pairs.
The diagnostic applies this inverse **before** the existing recorded temporal
projection and regathers the historical depth. It uses the same pre-existing
256-square shift-challenge patch for each eye and the intersection of valid,
four-tap, hand-free pixels in both models. No residual-selected fit mask.

| Old v22 sample | Shared pixels | Original depth RMS | +5 hypothesis RMS |
| --- | ---: | ---: | ---: |
| 0 / eye 0 | 55,333 | 0.0212042 | 0.00000203 |
| 1 / eye 1 | 65,536 | 0.0212219 | 0.00000081 |
| 2 / eye 0 | 46,299 | 0.0195879 | 0.00000113 |
| 3 / eye 1 | 65,536 | 0.0196411 | 0.00000124 |

That is over 10,000-fold lower RMS on every selected patch without fitting a
constant. The old capture lacks viewport values; the diagnostic explicitly
assumes [0,1]. V24's slightly reduced viewport maximum, D24 quantization, small
camera motion and float arithmetic remain limitations. No native world goal,
terrain identity mask, GPU replay or image-quality score is claimed.

**Do not deploy this as a blanket depth conversion.** Hands and other geometry
are already unoffset, and earlier captures contain mixed-region depth behavior.
The new tests explicitly demonstrate that this formula corrupts unbiased depth.

## Next controlled live test: Terrain Blending off, parallax/AFW still on

No DLL, OC INI, warp equation, hand mask, history threshold, menu policy, DLSS,
parallax shader, or parallax setting changed this turn. The only semantic settings
change is game CommunityShaders/SettingsUser.json: Terrain Blending.Enabled 1->0.
Deep JSON equality was verified after accounting for that one field.

Backup:
`build_clean_vs/afw_backups/20260910-terrain-blending-isolation/SettingsUser-before.json`.
Original SHA256: `92633BD54ADA9066AA4D0D0C3F95F445A5592BC5C7159DAA940990999FCDFF7B`.
Test SHA256: `410767FC38D765205F211656E649ABE6913AAFAA75A50E94E4A3A59A51456E6E`.
This is a game-owned runtime settings file; no CS Vortex staging or CS DLL changed.

Verified installed OC/Input/INI remain v24/v23/unchanged respectively:

- OC `DB6D215A9EBE6283A5A916DFC8D451D27134C3C2AA47168C919812F3BDB8FE7F`
- Input `0A81FFE76239AB887A3809E5E206E5AD88B1CC018FF31D2B8CA7266C0FEEB7AF`
- INI `2940DA0B691DD00471B5901F89003B1CBDE2E8E64FD27D42B3D190C76D035CF3`

Only `C:/SteamLibrary2/steamapps/common/SkyrimVR/NativeParallaxAudit.request` is
armed. Existing passive 4-sample 10/12/35/37-second stage capture, no new producer
recorder and no full second-eye world render. AFW/native scene depth/native hands
and render skip stay on; temporal upscalers and ASW stay off. No timed switch back
to baseline; Terrain Blending stays off for this entire test until restored.

Load the same affected outdoor scene, hands visible over the textured ground,
and hold still about 90 seconds. Then move hands/head and strafe briefly to check
the artifacts. No precise phase timing. Avoid menus until quitting. Report whether
the hand-shaped background distortion and scrunched terrain remain. Terrain
blending changes rendering and capture adds readback cost, so this is not an AFW
performance benchmark.

On completion: validate all capture receipts, compare native history depth
acceptance/domain relations, and preserve run logs. Restore Terrain Blending.Enabled
to 1 after this diagnostic (patch only that field if CS has saved other settings;
do not overwrite unrelated changes by restoring the whole backup blindly).

If confirmed, pursue a frame/resource/grid-qualified clean-terrain depth SRV and
merge it with final main depth during the existing extraction, preserving current
hands/water/other later writers. Do not replace final depth wholesale with a
prepass, disable blending permanently, restore full world shading, key off a
persistent texture ID, or introduce another whole-frame copy unnecessarily.
Actual source freshness, projection/viewport agreement, coverage, synchronization,
and incremental GPU cost must be validated before deployment.

## Offline verification

New `afw_terrain_offset_audit.py` and six synthetic tests cover inverse clip-space
offset, asymmetric perspective, arbitrary valid viewport range, identity,
singularity/unsupported projection rejection, and corruption of unbiased geometry.
Six tests pass. Existing depth-domain tests: 9 pass. Provenance reader: 24 pass.
Old capture reproduced in `terrain-offset-model.json`. No runtime build needed.
