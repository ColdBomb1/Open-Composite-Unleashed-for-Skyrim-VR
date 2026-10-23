# Native scene depth: original-pipeline prerequisite

## Status

Follow-up: [bounded cost / material-boundary trial](AFW-depth-cost-trial-20260907.md).
The new SKSE gate requires a one-shot request and performs an automatic A-B-A
test before diagnostic readback. It returns to ordinary AFW automatically;
full-eye depth retention is not a production requirement. The original
implementation checkpoint below predates that trial and its deployment.

Implemented an **off-by-default development experiment**, not a hand fix or a
complete native-layer producer. No deployment, INI edit, capture request, commit
or Community Shaders modification. The separate final-shading producer remains
unfinished. See [integration design](AFW-native-layer-integration-20260907.md).

The previous native-player replay proved raw shader fidelity but used private
player-only depth. Replaying those hands into the skipped eye without fresh
scene depth/materials would preserve the wrong occlusion or lighting. This step
lets the game's original eligible Utility depth draws run in both eye halves,
while retaining AFW's ordinary color-render suppression.

## Implementation

- New OC INI option `afwNativeSceneDepth=false` (default). Requires AFW and
  render skipping. Do not enable this in the user's current live installation.
- `AFWNativeSceneDepth.h`: synchronous original-draw ABI, conservative D3D
  classifier and scoped original-raster execution. This is NOT a Ready player
  layer or scene visibility ABI.
- `AFWNativeSceneDepthClient.h`: render-thread Utility scope, matching game
  clear/context/resource/frame gate, recursion guards and cumulative telemetry.
- SKSE Utility setup/restore hooks are installed for this option as well as the
  pre-existing opt-in private replay. Original vtable chains are preserved.
  If OC loads after initial installation, Lighting retries once per control
  frame. An initially missed Utility prepass is not invented as valid data.
- Both legacy direct draw hooks and the current-public-entry-point observer
  route the original six draw forms. Indexed stereo draws reach the native
  depth route BEFORE the existing left-eye instance reduction. Indirect
  arguments are not mapped or altered.
- `DrawObserver` has an optional before-draw callback. A successful route issues
  the original draw once; failure issues the ordinary draw once. Existing
  after-draw capture/mask callbacks retain their original arguments.

OC validates opt-in state, immediate render context, active AFW raster scope,
matching control sequence and live bridge main-depth identity. A pending legacy
FP-stencil injection is rejected because another draw hook could then change the
validated stencil behavior inside the original call.

SKSE requires an observed game main-depth clear to far=1, on the same context,
resource and control sequence. Stencil-only clears do not erase the depth epoch.
Unsupported depth clears invalidate it. Toggle/re-enable cannot reuse an older
clear. No fabricated clear, old frame depth seed or fixed render-target ID.
If the game's clear bypasses the currently observed public entry point, this
path stays inactive; it does not assume the clear happened.

Utility classification alone is insufficient: Utility also produces shadow
masks, normals and other outputs. The GPU-state check requires:

- Supported full, single-sample, double-wide D24 or D32 depth resource/view.
- Depth enabled, writable, ordinary LESS or LESS_EQUAL, and stencil disabled.
- No writable channels in ANY bound MRT (including higher slots and both
  independent/non-independent blending rules). Bound write-masked MRTs are OK.
- No alpha-to-coverage, output-merger UAV or stream-output side effects. The
  UAV check covers the slot count appropriate to the device feature level.

Everything else falls back to existing AFW behavior; no color-render exception
is implemented here. Original PS discard, PS depth output, vertex/geometry
shaders, materials, transforms, draw offsets/instances, sample mask, viewport,
depth test and predication remain unchanged. Predicated-off game draws are NOT
forced to execute (unlike independent private compute passes).

Only OC's original raster/scissor setter trampolines are used around the draw.
The ordinary effective AFW raster/scissors are restored immediately afterward.
There is no OM rebinding, bridge skip-bit toggle, whole-frame bypass, private
replay, Map, Flush, CPU wait, texture allocation or copy in this route. The
original remembered game rasterizer/scissors are not overwritten by it. Null
game rasterizer and disabled stale scissor rectangles preserve D3D semantics.

Sparse OC accepted/rejected messages and SKSE totals every 600 control frames
report requests, issued/rejected calls, missing clear prerequisites, observer
failure and six draw-kind counts. A draw-observer failure latches the experiment
off for that render thread/process; it is logged, not presented as success.

## Verification

`OCUAFWNativeSceneDepthTests` passes on hardware and WARP with the D3D11 debug
layer: **10,756 assertions, 8,664 exact depth-pixel comparisons and 38 counted
original callback invocations per run**, plus actual public draw-observer
route/fallback tests. No debug-layer warnings/errors in the final fixture.

Coverage includes both world-eye parities, D24 and D32, ordinary/default/game-
enabled scissors, stale disabled scissors, original alpha holes, overlapping
near/far geometry and native EQUAL shading using that scene depth. Depth is
compared to an independently issued original full-stereo reference, not a
reprojected result. The shaded fixture verifies visibility, not Skyrim lighting.
Rejected writable-color passes leave the extra eye unchanged; the original
color call still executes. Sequence/resource/clear/toggle failures, higher MRT
channels, stencil, read-only/EQUAL, reverse/ALWAYS functions, UAV/SO, deferred
context, predication and recursion/state restoration are exercised.

Existing native-player probe and body-probe suites pass on hardware and WARP
with debug. The previous native-layer consumer suite also passes both modes
(61 contract / 94 GPU cases, 15,823 exact color-depth-MV-owner pixel tuples).

SKSE plugin and full OC Release builds succeed. The OC build initially hit
MSVC C2026 on the pre-existing 17,708-character stereo shader raw literal.
Splitting it into adjacent 8,289/9,419-character raw literals fixed packaging;
the concatenated extracted shader is **byte-for-byte unchanged**. No warp
algorithm/threshold was modified as part of that build fix.

```powershell
cmake --build "OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs" --config Release --target OCUAFWNativeSceneDepthTests OpenCompositeInput
& "./OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWNativeSceneDepthTests.exe" --warp --debug
& "./OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWNativeSceneDepthTests.exe" --hardware --debug
cmake --build OpenCompositeSkyrimVR/build_clean_vs --config Release --target OCOVR
```

The full development OC DLL also contains earlier **unshipped** warp/depth/DLSS
experiments. Successful compilation is NOT permission to replace the isolated
live `build_capture_review` deployment with this DLL. Isolate intended changes
before any deployment.

## What is not proven / next implementation

This is a depth retention mechanism, not proof that all world geometry has a
Utility prepass. Missing shader families, newly switched unobserved draw entry
points, later depth writes, alpha, unusual stencil passes, world occlusion
queries/culling or dynamic scene domain changes can leave incomplete depth.
An observed clear plus some successful depth calls is never `CurrentTargetScene`
visibility certification. The public observer can learn later IA variants only
after encountering them; this cannot silently become a completeness guarantee.

No performance benefit is claimed: the extra eye depth raster and per-draw
state queries cost CPU/GPU time. The eventual production implementation needs
measured coverage/cost and cached state tracking if worthwhile. Color remains
single-eye, but some screen-space passes can consume the newly populated depth;
the end-to-end effect must be validated before shipping.

Next: establish the early material-buffer completion/first-consumer boundary,
reconstruct required skipped-eye WORLD material context there (not final
tone-mapped RGB), protect exact native player material ownership, and let the
original lighting/forward pipeline run. Only enable original player color draws
in both eyes once that world context/visibility is valid. Forward-only/no-CS
needs its own observed boundary; the disabled FinishAccumulating hook stays off.

Then capture final target-native reference and temporal endpoints to test the
actual producer. Do not repeat the already-proven private raw-player fidelity
capture. HUD, historical-hand-free background, world overlap seam, later alpha,
and AFW/DLSS coherent color-depth-MV/history integration remain separate work.

Live OC/Input/INI hashes remain as documented in the integration checkpoint;
no capture request is armed and no new in-game run is requested at this step.
