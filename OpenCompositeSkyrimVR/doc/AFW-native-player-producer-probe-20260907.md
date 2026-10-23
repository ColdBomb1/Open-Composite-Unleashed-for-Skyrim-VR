# Isolated native-player producer probe (2026-09-07)

Follow-up: [coherent native-layer compositor prototype and integration gates](AFW-native-layer-integration-20260907.md).

## Scope

First implementation step of the approved native-player-layer proposal. This
is an opt-in **capture-only producer experiment**, not a new displayed warp.
World skipping, production mask collection, AFW shaders and upscaler algorithms
remain unchanged. Do not feed its outputs into the production compositor yet.

The exact live first-/third-person player ancestry from BodyProbe qualifies
draws. The original shaders, material bindings, geometry and original draw
arguments are replayed immediately into private two-eye MRTs and depth. For a
left-world-eye DII, the original game draw remains one instance; only the
private replay uses the original two instances. No recycled IB identity, NPC
classification, full native world render or Community Shaders patch is used.

The private DSV exits OC's main-target scissor scope. A versioned, read-only
`OCUAFWQueryGameRasterV1` export retrieves the requested GAME rasterizer and
scissors before AFW clipped them. It requires the exact current context, main
depth identity and frame sequence. Rebinding the main target restores normal
eye suppression. The scratch depth has an explicit GUID tag so the legacy
same-sized FP-depth detector cannot adopt it or trigger extra FP readbacks.
That tag check is inactive in runs without a successful opt-in query.

Original opaque PS discard is executed; no replacement mask PS substitutes for
color. Unsupported transparency, alpha-to-coverage, stencil, unusual depth
functions, SO/UAV side effects and target layouts are rejected and logged.
The six draw entry points use the existing observer forwarding chains and
recursion guards; legacy SKSE hooks do not reduce a private replay's instances.

## Deliberate limitations / questions this capture answers

- Private depth starts at far, not a copy of stale skipped-world depth.
- Original EQUAL/no-write passes stay EQUAL. If their prepass wasn't observed,
  they produce no pixels. This is evidence of missing prerequisites, not a
  reason to change them to ALWAYS. Earlier traces show such passes before
  depth-writing lighting, so incomplete sleeves are a plausible result.
- These are original **raw MRT shader outputs**, not necessarily final lit
  player color. Deferred lighting, postprocessing and material dependencies
  outside the observed lighting passes are not reproduced.
- World occlusion is absent. Scene-depth comparisons must be added at the
  eventual production integration point, not inferred from this scratch depth.
- HUD/transparent layers remain separate and unimplemented. Opaque lighting
  ancestry is not a general UI contract. Old hand pixels in world history and
  the world overlap seam are not fixed by this experiment.
- MRT slot/format mapping is logged; motion semantics still require validation.
  This is not yet the complete player color/depth/motion/alpha consumer ABI.
- A real rendered eye's submitted color and depth are saved as context. The
  other eye remains skipped: **there is no full native missing-eye oracle in
  this bundle**. Do not claim it is the previous full-native warp capture.
- Extra draws can contribute to active application GPU queries; this one-shot
  diagnostic is not a representative timing/culling benchmark. Direct scene
  color/depth and pipeline restoration are tested; in-game integration still
  needs verification.

Every bundle states `production_layer_ready=0`, its reference role, raw color
stage, absent world occlusion and unverified motion semantics. Missing data
must not be promoted to a production-ready layer.

## Capture and validation

One-shot game-root `AFWNativePlayerProbe.request`, consumed into a unique
`AFWCaptures/NativePlayer-<timestamp>-<pid>/` directory. No INI addition is
needed. AFW + world skipping on, all upscalers/ASW and temporal burst capture
off for this first test. Request absence leaves the probe inert.

Three individual frames are selected after approximately 10, 15 and 20 seconds
of uninterrupted gameplay eligibility, with opposite real-eye parity between
samples. No exact human timing is required. Only one readback/writer can be in
flight. Selection times out at 45 seconds; menus reset gameplay warmup. Keep
both hands and sleeves visible, first still, then gently moving/turning them,
and strafe a little. Stay in game around 40 seconds before quitting. Allocation
and copying may hitch; do not rely on feeling a hitch as capture confirmation.

Per bundle:

- `player-depth.bin`: full doublewide private depth, original DXGI encoding
  (e.g. R24G8 typeless is packed depth/stencil, **not** float32).
- `player-mrtN.bin`: full doublewide raw private outputs; slot/format mappings
  are recorded per draw. Values are not tone mapped or otherwise converted.
- `reference-real-eye-color.bin`, `reference-real-eye-depth.bin`: exact cropped
  native rendered-eye reference at submission, not warped/OC-upscaled output.
- `sample-N-complete.txt`: metadata + ordered accepted/rejected draw trace;
  written last, only after all binaries succeeded. Includes sequence, real
  eye, original draw parameters, live geometry identity, shaders, viewport,
  target formats, jitter/color-space flags and reference view-projection.

Private GPU storage and readback payload each have a 512 MiB cap. Only one
staging plane is mapped/copied into RAM per subsequent frame. Runtime polling
uses DONOTFLUSH/DO_NOT_WAIT, and a worker performs file writes. Exceeding a
budget/layout or missing submit fails closed rather than collecting stale data.

Read the completion markers and SKSE `AFW NativePlayerProbe` logs first. Check
that both parities occurred and identify rejected draws before measuring any
image difference. Compare current real-eye player coverage against the private
layer, inspect the skipped-eye raw geometry, and identify missing prepass or
lighting dependencies. Only then select a production layer/composite approach.

## Verification / deployment isolation

`OCUAFWNativePlayerProbeTests` exercises original two-eye draw arguments,
original pixel discard, missing prerequisite EQUAL rejection-by-depth,
write-then-EQUAL shading, both world scissor parities, game-enabled scissors,
native color/depth preservation, OM/PS/raster restoration, transparent and
unrelated-target rejection, private-depth tagging, and asynchronous bundle
readback/cropping/completion. Tests run on WARP and hardware.

Existing `OCUAFWBodyProbeTests` remain the runtime ownership regression suite.
OC is built from `build_capture_review_source/OpenCompositeSkyrimVR`, not the
main tree's unrelated unshipped filtered-world/depth/DLSS experiments. Only the
new raster query and explicit scratch-resource exclusion are mirrored there.
SKSE builds from its existing working source. No commit or push in this step.

Release OC and SKSE builds succeeded; both new and existing producer suites
passed on WARP and hardware. `git diff --check` passed (line-ending warnings
only). The OC query export was verified in the built DLL.

Deployed with Skyrim closed to game and Vortex, preserving the entire game
INI and synchronizing Vortex's copy. Baseline backup including separate Vortex
files and logs: `build_clean_vs/afw_backups/20260907-native-player-producer-v1/`.
One game-root NativePlayerProbe request is armed; other capture requests absent,
`aswCaptureEnabled=false`, AFW/skip on and all temporal upscalers/ASW off.

Verified game/Vortex SHA256:

- OC: `5CE6A550878DBFD2EFFF82D0A06EC8925F47FE2D44E3EED922D85059113E206C`
- SKSE: `7D76271DF2AFAA7310B32CACBACB5CD94AECCE4D2AF3E4EBCB69CF7352DE7540`
- INI (unchanged): `597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`

Next: user run, then inspect NativePlayer completion markers/raw targets and
rejections before treating any of this as usable native foreground data.

## First live result and revision 2

The first run completed all three bundles at
`AFWCaptures/NativePlayer-20260907-032942-74448` (sequences 1496/1853/2210,
real eyes 1/0/1). All binary sizes match the declared layouts. All eight raw
MRTs are byte-zero in every sample, and packed R24G8 depth is uniformly far in
both halves. The submitted native references visibly contain both hands.
This is a successful capture of an **empty experimental producer**, not a
working native-player layer or a bad user capture.

Each frame accepted six ZERO/EQUAL lighting draws and rejected eighteen
ALL/LESS_EQUAL draws under the old `transparent_blend` check. The accepted
draws cannot pass against private depth cleared to far. No observed player
depth prepass preceded them. The old trace did not record blend equations;
the eighteen rejections do NOT establish that those draws were transparent.

Reproducible byte/depth audit and native previews:
`tests/afw_native_player_probe_audit.py`, output
`build_clean_vs/afw_eval/native-player-20260907-v1/`.

Revision 2 extends only the opt-in SKSE producer:

- Observe BSUtilityShader SetupGeometry/RestoreGeometry (CommonLib VR vtable
  `0x1907fa8`, slots 6/7), preserving the existing forwarding chain. Hooks are
  installed only when the NativePlayer request exists. No CS edits or CS
  module dependency. The Utility family supports depth-rendering techniques;
  **actual matching in-game player prepass coverage is still to be tested**.
- Start frame selection before the first observed Utility/lighting setup.
  Re-walk live first-/third-person player ancestry for selected Utility draws.
  Use an independent scope, never add Utility draws to the production lighting
  body-mask contract. Reject nested Utility/lighting scopes rather than reuse
  an ambiguous identity. Utility replay requires actual depth writes and the
  same current main depth/scissor context as lighting.
- Preserve original Utility VS/PS/discard, geometry, draw arguments and depth
  comparison into private targets. Lighting EQUAL remains unchanged. No copied
  stale world depth, relaxed ALWAYS comparison, or synthetic hand depth.
- Log family, technique/render flags, exact geometry and draw args for accepted
  AND rejected attempts. Log bound-depth identity/layout on raster-query
  failure, shader pointers, depth state, every bound MRT's full blend equation,
  write masks, blend factors, sample mask and alpha-to-coverage.
- Accept blend-enabled ONE/ZERO/ADD overwrite (including channel write-mask
  semantics); it is equivalent to opaque replacement. Other equations remain
  conservatively rejected as `unverified_blend_equation`. A bound unused PS
  output can still cause conservative rejection; no PS reflection proof yet.
- Save rejection evidence and native context even if no draw was accepted.
  Metadata revision 2 records Utility-hook presence, accepted family counts,
  main-scope match, and `production_layer_ready=0` regardless of pixel count.

The standalone renderer tests pass on WARP and hardware, including actual
no-MRT depth-only Utility -> EQUAL shading, independent callback routing,
nonplayer Utility overriding a stale lighting flag, live/reparented ancestry,
opaque blend equivalence and full rejection logging. Existing body-probe
regressions pass on both devices. Release builds succeed; existing compiler
warnings remain. No production warp, world skip, mask, OC or DLSS algorithm
change in this revision. The expected next output is raw player data, NOT
final lit color or a complete UI/foreground layer.

Next capture uses the same three isolated samples around 10/15/20 seconds.
Hold both hands/arms in view; first still, then gently move them and strafe.
Stay in gameplay around 40 seconds. Exact user timings are unnecessary.

Revision 2 deployed to game and Vortex with Skyrim closed. Verified SKSE DLL
SHA256 `6FC960CEC50C06D604FF4B26DA865B55F5F650403365AA00C2900C0512F1F1AA`.
OC and INI are unchanged from revision 1 (hashes above). The previous input
DLLs and run logs are backed up separately in
`build_clean_vs/afw_backups/20260907-native-player-producer-v2/`.
One new game-root NativePlayer request is armed; no other capture request.
Await the next user run before claiming Utility prepass coverage is complete.

## Revision 2 live result: native geometry established, not a final layer

The next run completed all three bundles in
`AFWCaptures/NativePlayer-20260907-043131-136956`. Sequences 1463/1822/2181,
real eyes 0/1/0, world skipping active. Every sample accepted six Utility
depth-only draws followed by six Lighting draws. Utility used the original
null PS, no MRT, ALL/LESS_EQUAL depth; Lighting used ZERO/EQUAL and eight MRTs.
Thus the missing depth prerequisite is now observed, not simulated by relaxing
the depth test. Both private eye halves contain current hands and sleeves.

| Sample | Real eye | Private left covered pixels | Private right covered pixels | Native real-eye depth max absolute error |
| --- | ---: | ---: | ---: | ---: |
| 0 | 0 | 465,932 | 595,339 | 2.981e-8 |
| 1 | 1 | 466,117 | 598,326 | 2.981e-8 |
| 2 | 0 | 1,172,944 | 1,134,476 | 2.981e-8 |

The last column is a rounded-up bound, measured only where the private player
depth is non-far, comparing packed D24 / 16777215 with the real-eye float depth.
All such pixels agree to float-conversion precision. This is strong evidence
for current player positioning and self-occlusion in these poses, including
crossed arms in sample 2. It is NOT a complete silhouette/alpha recall metric,
an occluded-by-world test, or an independent native missing-eye oracle.

Raw MRT0 (R11G11B10_FLOAT) and MRT1 (R16G16_FLOAT) decode to finite values on all
covered pixels. MRT0 has zero nonblack pixels outside private depth coverage;
black pixels inside it, left/right, are 2/1, 1/2, and 0/0. This is a support
check, not a proof that black always means unshaded. MRT7 remains all zero;
the other seven targets are populated. Raw MRT1 channels are reported without
assuming units, sign, history interval or cross-eye endpoint equivalence.

Every sample rejected eighteen later Lighting draws. Revision 2 state traces
now establish genuine SRC_ALPHA / INV_SRC_ALPHA / ADD equations, RGB-only
writes, depth ALL/LESS_EQUAL, and three MRTs for these draws. They are not opaque
ONE/ZERO overwrite accidentally rejected by the old check. Their role and
contribution are not yet established; do not guess the materials from mesh
counts or quietly admit them as opaque coverage.

Reproducible audit:

```powershell
python tests/afw_native_player_probe_audit.py `
  C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativePlayer-20260907-043131-136956 `
  build_clean_vs/afw_eval/native-player-20260907-v2
python -m unittest discover -s tests -p test_afw_native_player_probe_audit.py -v
```

`audit.json` records sizes, byte counts, coverage, depth errors, decoded channel
statistics and limitations. `sample-N-player-alignment.png` shows the real-eye
native reference, private raw diffuse with explicit clamp+sRGB diagnostic
mapping, and the private depth contour over the native reference. These are
NOT newly generated final AFW images. Decoder tests cover subnormals, normals,
maximum finite values, Inf/NaN, channel packing, both reference-eye crops and
empty-depth handling. Five tests pass.

### What is still missing and the next useful experiment

The raw player preview is visibly different in brightness/material appearance
from the final reference. Do not fix that difference with an arbitrary exposure
or copy MRT0 directly into final AFW color. Read-only inspection of local
`cs-pl-vr/package/Shaders/Lighting.hlsl` and `src/Deferred.cpp` is consistent
with the recorded diffuse/MV/normal/albedo/specular/reflectance/masks layout:
additional deferred processing and later postprocessing contribute after the
observed geometry. This source inspection is not reflection/proof of the
exact loaded shader binary. No Community Shaders code was changed or added as
a producer dependency.

The next gate is **same-stage fidelity and final shading**, not another run of
the same geometry probe:

1. Compare private player outputs against the original real-eye MRTs at the
   corresponding end-of-opaque-player stage. This separates replay errors
   from expected differences introduced by downstream lighting/postprocessing.
   Include real-eye raw motion and original resource/view layouts; the current
   final color/depth reference alone cannot validate raw motion endpoints.
2. Establish a bounded path that preserves original lighting/postprocessing
   for native target-eye player pixels. Prefer using the original pipeline
   over approximating lighting or replaying the entire world. A draw exception
   alone is insufficient: the skipped eye's world depth is stale, and arbitrary
   downstream passes may require valid neighboring world/G-buffer inputs.
   Any isolated pass replay needs explicit dependency/side-effect validation.
3. Validate final color/depth/coverage/motion together on both parities, with a
   selectively enabled full-native oracle only for testing. A short consecutive
   sequence is necessary for motion/history validation; three samples five
   seconds apart cannot establish temporal stability or DLSS input correctness.
4. Keep HUD separate, and reconstruct the exposed world without old hand/HUD
   pixels. Native player geometry does not by itself remove the existing ghost
   silhouettes, duplicated compass, or world-overlap seam.

Only the offline audit/tests and these notes changed after this user run.
No DLL/INI/runtime shader was replaced and no new capture request was armed.
The live probe remains capture-only with `production_layer_ready=0`. No claim
of a displayed ghost-hand fix or steady-state performance improvement yet.

## Revision 3: same-stage color/motion reference (next capture)

Implements step 1 above, without modifying displayed AFW, world suppression,
DLSS, or the original shaders. The capture still uses the live Utility and
Lighting observers and three selected frames at approximately 10/15/20 seconds.
It does not attempt to substitute raw MRT0 for final player color.

After each accepted player Lighting draw, copy the current real-eye slot-0 and
slot-1 original MRT regions into persistent staging snapshots. Record the
underlying private-target indices instead of assuming an index is a universal
shader semantic. Also snapshot original main depth. These are refreshed at
accepted draw boundaries and frozen before Submit; do not read the original
MRTs at Submit and mislabel their later contents as an opaque-stage reference.

Depth must be copied as the entire subresource; only color/raw motion are GPU
eye crops. This follows the documented [D3D11 depth/stencil copy restriction](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-copysubresourceregion).
The saved opposite main-depth half remains stale/unrendered and **is not an
oracle**. The offline auditor crops only `real_eye` from it.

`same_stage_ready=1` requires matching accepted-draw ordinal, eye and complete
snapshots; it still does NOT imply `production_layer_ready=1`. A later accepted
Utility draw invalidates that comparison until another Lighting snapshot.
Rejected alpha draws leave the private stage unchanged. Snapshots survive later
changes to original MRTs/depth. No source texture contents or bindings are
modified by snapshot copies. Mapping remains deferred/nonblocking and the
background writer emits the completion marker last.

Revision-3 readback contains:

- Full doublewide private `player-depth`, plus only the private targets mapped
  to original slot-0 color and slot-1 raw motion channels.
- `same-stage-main-depth` (doublewide; only the real eye is valid reference).
- `same-stage-real-eye-mrt<index>` for those two MRTs, real-eye crops.
- The existing final submitted real-eye color and depth, clearly separate.

Original replay still binds all original private MRTs to preserve shader output
layout. It merely omits unrelated material planes from CPU readback. With the
last run's 5156x2578 layout, payload drops from 505,102,384 to 319,012,032 bytes
per sample (~37% less); the 512 MiB private and staging budgets stay in place.
GPU snapshots refresh on each accepted Lighting draw, so capture overhead is
still not a normal frame-time benchmark and may hitch. No forced Flush/wait.

### Offline validation and limits

The auditor verifies matching eye/draw metadata, scores original-versus-private
color and raw motion on private-covered pixels whose D24 depth agrees within
one integer unit, and separately reports native depth closer/farther. It reports
byte equality, finite-value status, and decoded channel errors. This is not a
color-derived hand classifier: zero-valued outputs remain in the statistics.
Depth-only coverage does not establish original PS alpha/discard recall, and
differences there must not automatically be classified as material errors.

Raw motion equality establishes fidelity to the game at this stage, not that
the game's motion has correct sign/units/history endpoints for AFW or DLSS.
Consecutive frames and a full target-eye oracle remain later validation gates.

Release input build succeeds. Extended renderer fixtures pass on WARP and
hardware, including both with the D3D11 debug layer and no debug-layer errors:

- Actual D24S8 Utility prepass -> EQUAL two-MRT color/motion replay.
- Both reference-eye crops, exact stage color/motion and preserved game buffers.
- Whole-resource depth snapshot, rejected alpha pass, stale ordinal guard.
- Subsequent native clears cannot alter frozen snapshots; the asynchronous
  writer saves the frozen stage rather than current Submit-time contents.

The existing body-probe GPU suites pass on WARP and hardware. Seven Python
tests pass (format decode, eye/ordinal guards, world-depth occlusion exclusion,
known color discrepancy, equal motion and missing-stage handling). End-to-end
audits of both GPU fixture bundles report 88/88 depth-covered pixels matching
and byte-identical color and motion. Those are synthetic fixture results, not
the pending in-game result.

Next run: leave AFW/world skip on and upscalers off. Keep hands/sleeves visible
for about 40 seconds after loading. Hold them still briefly, then gently move
and cross them; a little strafing is useful. No precise timing or hitch sensing
is required. The new data answers a different question than revision 2's
geometry check; original final lighting and postprocessing are not yet replayed.

Revision 3 is deployed to game and Vortex with Skyrim closed; both Input DLLs
match build SHA256
`999C9A05D59AAE653F6D5F485E6BA361D4A3F696439B25F68BF1255FCBDB2734`.
The separate prior Input DLLs, game INI and run logs are preserved under
`build_clean_vs/afw_backups/20260907-native-player-producer-v3/`.
OC remains `5CE6A550878DBFD2EFFF82D0A06EC8925F47FE2D44E3EED922D85059113E206C`;
INI remains `597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`.
One game-root NativePlayer request is armed. Await the user run before claiming
same-stage player shader fidelity in Skyrim or selecting a final shading path.

## Revision 3 live result: same-stage fidelity passes

User run completed in
`AFWCaptures/NativePlayer-20260907-052248-142556`. All three revision-3 bundles
saved successfully, each 319,012,032 bytes. Sequence/eye and last accepted draw
metadata agree. Each has six Utility draws, six accepted Lighting draws,
eighteen rejected alpha-blended draws, and `same_stage_ready=1` at draw 12.

| Sequence | Real eye | Private-covered comparison pixels | Exact D24 depth | Byte-identical raw color | Byte-identical raw motion |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1421 | 1 | 1,137,549 | 100% | 100% | 100% |
| 1784 | 0 | 1,048,552 | 100% | 100% | 100% |
| 2151 | 1 | 1,214,012 | 100% | 100% | 100% |

Total: 3,400,113 pixels. Maximum D24 integer error is zero, not just below the
one-unit audit tolerance. Color and raw motion have zero decoded channel error
and no nonfinite pairs. There are no closer/farther native depth exclusions in
these samples. Private raw color has no nonzero pixels outside private depth
coverage and no all-zero pixels inside it, in either eye.

The original real-eye same-stage snapshots are independent original game
resources, not aliases of the private replay targets. Their buffer data is
frozen after the matching accepted Lighting draw. The earlier GPU fixture
checks preservation of the original scene and proves that later native clears
cannot change these snapshots or the saved reference file.

These measurements establish original opaque player shader-output fidelity
within the compared coverage on both real-eye parities. They do NOT establish:

- Full recall/alpha coverage (the comparison region is private depth coverage).
- A full current native oracle for the opposite skipped eye.
- Correct final lighting, later alpha contributions, UI or world occlusion.
- Correct AFW/DLSS temporal endpoint semantics merely because raw game MVs match.
- Fixes to the currently displayed warp, which still uses its existing path.

Audit output: `build_clean_vs/afw_eval/native-player-20260907-v3/`.
`sample-N-same-stage-comparison.png` uses one explicitly labeled shared
comparison region to show original raw color, identical private raw color,
and final submitted color. Both raw panels use the same clamp+sRGB diagnostic
display transform; the last panel is already processed by the game. This is
not a final warp preview or a claim of independent mask accuracy.

### Decision after this capture

Stop tuning/re-capturing opaque player replay offsets: no such discrepancy was
found. The raw-versus-final appearance difference survives in the original
game's own raw output; it is not introduced by our private geometry replay.
The next work is final-layer integration through the original render pipeline.

Prefer a narrowly scoped native-player exception in the existing pipeline over
duplicating an entire mod-dependent deferred/postprocessing renderer. However,
the experiment must first arrange valid current target-eye depth and required
world/G-buffer context for player shading; simply unscissoring native player
draws into the skipped eye's stale targets is not correct. Preserve the proven
Utility/EQUAL ordering and actual shader bindings. Keep original game lighting
and postprocessing, rather than applying an exposure/ratio correction to raw
MRT0 or borrowing final hand color at the other eye's UV.

Prototype this separately from deployed production, with explicit ownership
for player color/depth/motion/coverage and a native final target-eye oracle.
Verify world occlusion, later alpha passes, screen-space dependencies, both eye
parities and temporal intervals before enabling it for display. Keep HUD and
old-hand removal from world reconstruction as separate required layers. Do not
revive the disabled FinishAccumulating hook without checking its documented
Community Shaders coexistence/crash issue.

No repeat of this same-stage capture is needed. No capture is armed after this
run; no runtime DLL, shader or INI was changed during analysis. The input DLL
still matches the revision-3 hash above, and OC/INI remain unchanged. The audit
now also reports exact D24 agreement and emits same-stage comparison previews;
all seven Python audit tests pass.
