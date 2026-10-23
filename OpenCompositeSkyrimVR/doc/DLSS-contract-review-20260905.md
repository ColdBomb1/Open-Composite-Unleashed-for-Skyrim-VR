# DLSS contract fixes — September 5, 2026

## Scope and result

The user authorized reviewing/fixing standalone DLSS as well as its interaction
with AFW. This is the first bounded correctness pass, not a claim that temporal
image quality is now perfect. The capture already supplied sufficient evidence
to correct the depth declaration; no new recording was armed.

Release builds and portable contract tests pass. A hardware D3D11 test compiling
the **production DLSS wrapper** with the installed NVIDIA runtime passes 24 NGX
evaluations. An isolated build containing these fixes on top of the installed
capture-only baseline is deployed. Perceptual quality and performance still need
normal-gameplay verification with and without AFW.

## Implemented

1. **Correct depth convention.** Default creation flags are now 66 / `0x42`
   (low-resolution motion + auto exposure), not 74 / `0x4A` (which also declared
   inverted depth). The September 5 capture has standard-Z depth. Dispatch input
   explicitly describes depth inversion and motion jitter; changing either
   recreates the affected NGX feature. This changes the declaration, not pixels.
2. **Correct raw bridge motion scale.** In the native DLSS fallback without
   generated camera MVs, UV motion now receives render-width/height conversion
   to NGX pixel displacement. The existing configurable scale remains a
   multiplier. At width 2114, an input UV displacement of 0.5 means 1057 pixels,
   not 0.5 pixels. Camera-MV and AFW motion paths are unchanged. This does not
   recover missing camera motion when it is absent from the raw game field.
3. **Per-eye history validity.** First evaluation, failed evaluation/staging,
   invalid inputs, or skipped normal/warp callback evaluation invalidate only
   that handle. Its next evaluation requests a reset; failed output is not
   exposed as fresh. A logical omitted AFW submission is NOT a missing
   evaluation: the later generated input keeps the continuous per-eye history.
   Existing ASW private handles remain separate. Entirely absent callbacks
   outside these compositor paths are not claimed to be covered by this test.
4. **Settings/lifecycle correctness.** Feature identity includes dimensions,
   quality, render model, mode and flags. Same-size model/preset changes are no
   longer silently ignored. Each handle has a fresh parameter map, separate
   from capability queries; returning to Default/automatic does not retain old
   creation hints. Repeated initialization/shutdown is guarded.
5. **Input and copy validation.** Required color/depth/motion, finite metadata,
   dimensions and exact per-eye copy regions are checked before evaluation.
   MSAA/array inputs and unsupported depth encodings fail safely instead of
   becoming a stale successful temporal input. D32/typeless R32 depth is copied
   into a shader-readable R32-float resource before eye cropping. Depth-stencil
   input uses a whole-subresource copy first, per the D3D11 contract; ordinary
   shader-readable R32-float inputs avoid this additional copy.

The NGX SR helper consumes depth, but **not** the wrapper's cameraNear/cameraFar
fields. Those fields are diagnostic provenance only. The near=5 versus renderer
near≈13 discrepancy is an AFW reconstruction/calibration problem; changing an
unused DLSS near/far field would not solve it. The sharpness field is a legacy
NGX parameter that modern SR runtimes may ignore; this pass does not promise a
working sharpening adjustment.

## Verification and limits

- `OCUDlssContractTest`: compile-time flags/scale/feature keys/region checks;
  runtime successful/failed/recovered/explicit-reset and independent-eye history
  sequences. Checks remain active in Release.
- `OCUDlssGpuTest`: only config, logging and the diagnostic recorder are test
  substitutes; D3D11, NGX and DlssUpscaler.cpp are real. Verifies first/continuous
  history, alternating diagnostic native/generated roles without resets,
  invalid input rejection, recovery without resetting the other eye, same-size
  quality/model/mode/depth-flag changes, separate ASW handle, invalid indices
  and repeated shutdown. Right-eye output RGB is exactly (20, 50, 200) on the
  solid-color input. Full readback verifies every staged depth pixel after
  both stereo and single-eye typed-depth copies.
- Both main and isolated `OCOVR` Release builds pass; `git diff --check` passes.
- Complete isolated `s_warpShaderHLSL` (25,211 characters) and
  `s_stereoScatterShaderHLSL` (13,271 characters) assignments match `c975817`.
  The undeployed overnight shader/mask-cache candidate is **not** included.

These synthetic tests establish integration/lifecycle correctness, not foliage
stability, motion-vector sign/alignment in every game pass, perceptual advantage
of the corrected flags, or warm DLSS replay equivalence. The captured opaque NGX
history preceding the burst is still unavailable. Existing AFW jitter cadence,
bias generation, motion synthesis and render suppression remain unchanged.

Build/run from the repository root:

```powershell
& 'C:/Program Files/CMake/bin/cmake.exe' --build OpenCompositeSkyrimVR/build_clean_vs --config Release --target OCUDlssContractTest OCUDlssGpuTest OCOVR --parallel 4
& ./OpenCompositeSkyrimVR/build_clean_vs/tests/Release/OCUDlssContractTest.exe
# Copy the existing installed nvngx_dlss.dll beside the GPU test executable.
& ./OpenCompositeSkyrimVR/build_clean_vs/tests/Release/OCUDlssGpuTest.exe
```

The GPU test requires a compatible NVIDIA GPU/driver and the local runtime;
it fails explicitly when unavailable. It does not start Skyrim or record frames.

## Deployment

Source worktree: `build_capture_review_source/OpenCompositeSkyrimVR`.
Output: `build_capture_review/bin/Release/vrclient_x64.dll`.
Deployed SHA-256:
`8C79FFB778CD5D7A2A6D962414FB15F9D2C3F5CC77B97CED60B08AEA3B762AEA`.

Verified matching copies:

- `C:/SteamLibrary2/steamapps/common/SkyrimVR/openvr_api.dll`
- `C:/Users/JLWel/AppData/Roaming/Vortex/skyrimvr/mods/open_composite_fsr3/openvr_api.dll`

Previous game/Vortex DLLs and configurations are backed up under
`build_clean_vs/afw_backups/20260905-dlss-contract`. Previous DLL hash:
`6177C2F21CCD005E6F124F05FBD604A71765314704D005A92A7D0F0D81E1CD20`.
Skyrim was closed during deployment. Configuration was not edited:
DLSS=true, AFW=true, AFW render skipping=true, capture=false.
No NVIDIA runtime, Community Shaders, game save or plugin configuration changed.

Next gameplay check: current DLSS+AFW settings, stationary hands then start/stop
strafing, head rotation, combined stick-turn/strafe, foliage and distant texture.
Then compare DLSS without AFW as an independent quality control. No heavy
recording is needed to establish whether this bounded update regresses anything.

## Remaining quality/design priorities

See [capture audit](AFW-capture-audit-20260905.md) and
[design review](AFW-design-review-20260905.md). The capture disproved the claimed
first-person mask identity; fixed frame-distance guards also reject legitimate
motion during long frames. Neither is fixed by these NGX changes. Next steps:

1. Verify first-person render-pass identity rather than trusting a matching
   depth texture's size. Do not blindly re-enable the engine hook documented as
   conflicting with Community Shaders; do not require Community Shaders changes.
2. Compose motion with timestep-aware cut/teleport handling and a single
   renderer-derived depth/projection/unit convention.
3. Emit one surface-ownership result that transports color, depth, previous
   correspondence and confidence together, including current-other-eye fills.
4. Resolve the mixed-source jitter/sampling-lattice contract, then measure
   temporal stability and silhouette errors on independent recordings.

Preserve optional AFW render savings, but judge standalone DLSS and DLSS+AFW
separately. Improving a still warp's RGB error alone is not proof of better
temporal upscaling or binocular stability.

## API references

Local NGX SDK `nvsdk_ngx_helpers.h` documents MV scaling in **pixels**; its
feature flags and types are compile-time checked by the wrapper. This differs
from Streamline's normalized motion-scale interface.
[NVIDIA's integration guide](https://github.com/NVIDIAGameWorks/Streamline/blob/main/docs/ProgrammingGuide.md)
describes depth inversion, jitter and reset semantics.
[Microsoft's CopySubresourceRegion contract](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-copysubresourceregion)
requires whole-subresource depth-stencil copies and compatible format families.
