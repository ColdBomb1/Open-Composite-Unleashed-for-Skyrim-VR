# V42: Burley SSS and continued optimization

September 13 live update: routing and attribution passed; 10.188187 -> 7.270643
ms / 28.6365% rendering saved. This does not establish an additional gain over
V41's 28.9961%. See `AFW-v42-live-results-20260913.md` for evidence, variation,
mask/copy limitations and the next per-shader profiling step. The original
implementation/deployment notes below describe the pre-run state.

35% is a milestone, not a stopping point. Continue reducing measurable redundant
work across the frame while preserving selected-eye world/UI output. The most
recent measured result is V41: 10.012086 -> 7.108970 ms, 28.9961% in render
isolation. Full AFW still needs preparation and reconstruction cost measured.

V42 targets Burley subsurface scattering. This document describes the change;
live performance and visual acceptance are pending.

## Boundary and dependency audit

Installed SSS settings select Burley (SSMode=1, 16 samples). The SSS compute
entry reads MAIN color at t0, depth/mask/albedo/normal at t1–t4 and writes a
distinct temporary texture at u0. The Burley variant fully initializes its
temporary: non-SSS pixels copy their input color. CS then unbinds the UAV and
copies the whole temporary back to MAIN. This copy precedes deferred composite.
The source references are the installed shaders and the corresponding local
CS implementation; actual runtime binding qualification is still required.

Burley's inclusive ClampToEyeUV endpoint, converted to integer coordinates,
can read the other eye's first column (left eye) or outside the texture at the
right/bottom edge. The narrow Burley include patch clamps the final integer
sample to the current eye's last valid pixel. Both baseline and candidate use
this correction. Common/VR.hlsli and the Lighting shader cache are untouched.
The separable SSS variants retain their original dispatch and shader body;
their different neighbor/temporary dependencies are not yet qualified.

## Reduction

Only bytecode with AFWBurleyEyeV1, its 32-byte b7 contract, the 752-byte SSS
profile buffer, 8x8x1 group size and the five named inputs receives a tag.
Routing checks current world/frame/eye, owner thread and immediate context,
actual tagged shader, MAIN input identity, distinct matching temporary,
same-domain input views, required buffers and full-target direct dimensions.
The existing independent compute policy owns this scope and restores b7.

At 5156x2578, candidate dispatch is 323x323 instead of 645x323. Each lane runs
diffusion for a selected-eye pixel and copies its partner's source color to the
temporary. This keeps the existing full copy-back safe even if the temporary
contains stale pixels from another frame. It avoids the unused eye's diffusion
kernel; it does not eliminate both eyes' copy bandwidth. Group count is not
equivalent to total work reduction.

As in V41, the shader checks actual GPU dimensions and inverse dynamic-resolution
ratios. A mismatch runs both strips through full Burley processing. No GPU
readback, shader compilation or fixed startup delay is added to Dispatch.
Baseline uses the corrected full-resolution shader with disabled control.
The reconstruction-free ABBA still compares native stereo with combined Lighting,
deferred and Burley reductions, then performs separate detailed attribution.

## Validation and evidence

The new GPU test compares corrected native stereo with selected-eye output,
then exercises the actual full CopyResource back into MAIN. Temporary storage
is poisoned before each frame. Both eyes, non-group-aligned seams, 5156-pixel
width, no-SSS pixels, resolution mismatch, binding rejection, original forwarding
and constant restoration are checked. A zero-sample control must change the
output to prove active diffusion. Changing all inputs in the other eye must
expose the old seam bug and leave the corrected selected eye unchanged.

The report additionally requires qualified Burley receipts from both eyes in
every ABBA block. Frames without SSS work may be absent; they do not count as
proof of optimization. Missing shaders, rejections, policy failure, baseline
changes or absent group reductions invalidate the new comparison.

Artifacts live under `tests/artifacts/v42-burley-eye/`. The patch script archives
the installed originals, creates a corrected native reference and a separate
optimization overlay. Never deploy the sibling CS checkout wholesale.

Hardware and WARP each passed 2,285,860 checks, including 1,142,208 exact
component comparisons. Active diffusion, the original seam defect, corrected
opposite-eye independence, poisoned temporary/full copy-back, both eyes,
resolution fallback, real hooked dispatch invocation counts and b7 restoration
passed with no D3D11 debug warnings/errors. Horizontal and vertical separable
variants compile and do not receive the Burley contract. The 43 Python patch
and report tests passed, including invalid/missing Burley receipts.

The existing local dependency installation was used for the Release build.
Vcpkg compiler-hash discovery stalled; the attempt was stopped and the local
CMake cache was configured with `VCPKG_MANIFEST_INSTALL=OFF`. Configuration and
compilation then succeeded without replacing dependencies. This is a local
build-cache setting, not a runtime warmup or readiness change.

Hardware regressions also passed: deferred composite's 11 variants and
2,819,880 exact output components, plus the engine's 1,024 per-eye comparisons,
six Lighting variants, restoration/subsequent stereo and exclusive GPU tracing.

## Deployment and next run

Installed while SkyrimVR was stopped; game and Vortex destination hashes match.
Input DLL SHA256 is
`774AF7179F6313539A4A0D718AFD56E9C8AA9C8233C20DDBBD8C73A70876E58A`.
Only Input, the two SSS shader files and the experiment INIs were changed.
Both INIs add `burleyCompute=1`; deferredCompute/profile/attribution stay enabled.
The shader owner is `cs-1.7.3-PL3.165-AIO-VR_RC59`. OC/CS DLLs, deferred shader,
Common/VR.hlsli, Lighting cache and OC settings were retained. Backups of every
destination precede writes, including both names of hardlinked shader files:
`build_clean_vs/afw_backups/20260912-v42-burley-eye/`. The complete before/after
receipt is `tests/artifacts/v42-burley-eye/deployment.json`.

Use the same benchmark save/view, with an NPC visible, roughly stationary for
about 60 seconds. Freeze Input/OC/CS logs and run `afw_attribution_report.py`.
Require all existing primary/diagnostic validation and the new qualified Burley
receipts. This remains render isolation: AFW preparation/generation are disabled
and partner-eye blanking during candidate blocks is intentional. Live performance
and visual acceptance are pending; no new percentage is claimed.

## Further opportunities

Measure this change before retaining it as a performance win. Remaining work
includes full SSS copy-back bandwidth, other compute passes, retained indexed
shader families/instancing, tonemap and work outside the world scope. Shared
scene, shadow and simulation work may remain necessary. Keep a record of real
costs and unsuccessful reductions rather than assuming a percentage ceiling.
Reintroduce AFW preparation/reconstruction once the render savings are understood
and measure net benefit at the same resolution and visual quality.
