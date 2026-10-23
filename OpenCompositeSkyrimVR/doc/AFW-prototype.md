# Alternate Frame Warping prototype

This is an opt-in validation path for Alternate Frame Warping (AFW). It keeps
one current authoritative eye, alternates that eye on successful frames, and
reconstructs the missing eye from that eye's own previous-frame history with
the existing D3D11 warp provider.

The reconstruction path can run in validation mode, where Skyrim still renders
both native eyes, or in an experimental render-suppression mode. In suppression
mode OpenCompositeInput publishes the selected eye and OpenComposite clips the
other half of Skyrim's double-wide `kMAIN` target with a rasterizer scissor.
Skyrim still completes its normal frame and makes both OpenVR Submit calls,
while OCU reconstructs the unrendered partner. The scissor wrapper preserves
Skyrim states that already use their own scissor and ignores stale rectangles
from states where scissoring was originally disabled.

## Enable it

Add these settings to the general section of `opencomposite.ini`:

```ini
afwEnabled=true
afwRenderSkip=false
afwTranslationScale=1.0
afwMotionVectorScale=1.0
afwGuideReject=0.0075
afwYawMotionVectorScale=1.0
aswEnabled=false
```

Restart Skyrim after changing `afwEnabled` or `afwRenderSkip`; they are not
hot-reloaded settings. Validate reconstruction first with `afwRenderSkip=false`,
then use `afwRenderSkip=true` to test actual game-render savings.
The prototype requires the OpenCompositeInput render-target bridge and uses
Skyrim's native depth and `kMOTION_VECTOR` targets directly. Community Shaders
is not required. If its render scale changes the MV grid size, AFW temporarily
disables MV extrapolation but continues to use UV-scaled depth.

If ASW and AFW are both enabled, AFW takes precedence over OCU's temporal ASW
injection and split-frame paths.

## What the first pass does

For each successfully reconstructed game frame, OCU:

1. Caches two generations of each eye's color, depth, motion vectors, pose,
   field of view, texture orientation, and predicted display time.
2. Selects left or right as the current authoritative eye, alternating only
   after a successful AFW submission.
3. Copies the authoritative eye from the newest generation and reconstructs
   the partner from the previous generation of that same partner eye.
4. FOV-remaps the current authoritative eye's motion vectors onto the missing
   eye, using previous same-eye vectors as a rejection fallback at silhouettes
   and disocclusions (`afwGuideReject`). This avoids applying camera motion twice.
   While sustained thumbstick yaw is active, captured testing instead selects
   previous same-eye vectors and scales them by the measured ratio between the
   current and prior generation's yaw. `afwYawMotionVectorScale` is an optional
   bias on that adaptive ratio.
5. Adds Skyrim's backward (`previousUV - currentUV`) native motion vectors at
   `afwMotionVectorScale`. Valid temporal pixels use the reprojected sample
   directly instead of blending it with stale history; invalid/out-of-bounds
   pixels fall back to the previous same-eye image, not the already-rendered
   native target.
6. With `afwRenderSkip=false`, keeps the current native missing eye available
   only as diagnostic ground truth (`aswDebugMode=12`). With suppression enabled,
   that region is stale and the ground-truth/error debug modes are not meaningful.
7. Submits the reconstructed stereo color swapchain without a depth composition
   layer. There is no valid reconstructed partner-eye depth image yet.

If the bridge, cache, D3D11 context, shader dispatch, or swapchain submission is
unavailable, OCU disables eye suppression and does not advance the alternating
eye sequence. Two native-stereo recovery frames are rendered before suppression
is armed again. AFW is paused on loading screens, the main menu, and gameplay
menus.

## First test

Start with a static interior or a quiet exterior, keep the headset still, and
compare:

- `afwEnabled=false`: native stereo reference.
- `afwTranslationScale=0.0, afwMotionVectorScale=0.0`: stale-history and
  texture-orientation baseline.
- `afwTranslationScale=1.0, afwMotionVectorScale=0.0`: pose/depth warp only.
- `afwMotionVectorScale=1.0, afwGuideReject=0.0075`: current-other-eye guided
  motion with previous same-eye rejection fallback.
- `aswDebugMode=10`: tint the reconstructed temporal eye red.
- `aswDebugMode=12`: show the current native ground truth.
- `aswDebugMode=13`: show amplified absolute error against native ground truth.
- `aswDebugMode=14`: show temporal output on the left half and native ground
  truth on the right half of each eye.
- `aswCaptureEnabled=true`: after AFW resumes from the last loading screen, wait
  ten seconds and remain still through the allocation hitch. Then strafe for
  about two seconds and wait through the save hitch. Native stereo supplies a
  withheld oracle while logical AFW/DLSS cadence remains active. OCU writes an
  `AFWCaptures/Temporal-*` v9 bundle, resumes render skipping, and stops recording
  until Skyrim is restarted. A 60-second trigger timeout fails closed.

Capture v9 records a memory-bounded full-resolution consecutive burst: 4 or 8
pre-roll frames followed by motion onset. Revision 2 accepts 8–48 total frames,
adapting the duration to both memory and disk budgets without dropping inputs
or reducing resolution. The manifest records the actual pre-roll and planned
length. It does not record the entire motion/stop cycle.
Each frame includes previous same-eye, native target and current-other-eye
color/depth/game-MV/camera-MV/first-person-mask inputs; generated color, depth,
motion and ownership; constants, renderer cameras/origins, poses, FOVs, jitter
and generation IDs; and actual per-eye DLSS inputs/outputs and flags. NGX is not
reset, but its opaque initial history cannot be serialized. The capture changes
GPU workload and must not be used as a performance benchmark.
The `.afwtex` files contain a 36-byte `AFWTEX1` header followed by tightly packed
rows in the recorded DXGI format. BMP previews are generated offline to avoid
duplicating all burst color data during saving. See the
[design review and protocol](AFW-design-review-20260905.md) and validate with
`tests/afw_validate_temporal_capture.py` before replay.

Then inspect near geometry, weapon/hands, foliage, particles, water, and object
silhouettes while translating the headset. The log should initially contain
alternating messages such as:

```text
AFW: submitted current eye 0 + temporal eye 1
AFW: submitted current eye 1 + temporal eye 0
```

A repeated native-stereo fallback message means the AFW output was not ready;
the fallback is intentional and should not interrupt rendering.

## Known limitations

- `afwRenderSkip=false` still renders both game eyes and therefore has warp
  overhead with no expected performance gain.
- `afwRenderSkip=true` clips rasterization of the omitted half of the `kMAIN`
  double-wide target. Vertex processing, compute passes, clears, copies, and
  other fixed per-frame work still run, so it cannot halve total GPU frame time.
- The initial backward depth warp is followed by current-other-eye depth-tested
  world and first-person reconstruction. Areas hidden in both inputs can still
  stretch, expose holes, or use stale history.
- AFW extracts an authoritative per-eye first-person geometry mask from Skyrim's
  separate first-person depth pass, with bridge/MV compatibility fallbacks.
  The exact mask is preferred to the game-MV-minus-camera-MV classifier. Transparency,
  particles, water, and foliage still do not have AFW-specific layer identity.
- There is no adaptive mesh or layered A-buffer. Stereo fill is implemented,
  but final color/depth/MV provenance is not yet fully coherent, and exact
  temporal reconstruction of disocclusions is not established.
- Mixed-resolution native motion vectors are not sampled yet; their cache is
  enabled only when the MV and submitted-eye grids match.
- The current cache path requires the OpenCompositeInput bridge. Community
  Shaders remains optional.

The 2016 Guacamole `feature/warping` branch is a useful GPL-licensed reference
for spatial/temporal warp structure, adaptive grid generation, transparency,
and hole handling:

<https://github.com/vrsys/guacamole/tree/feature/warping>

No Guacamole source was copied into this first prototype. It reuses OCU's
existing ASW provider and shader so the initial experiment stays small. If
Guacamole algorithms are ported later, preserve its GPL attribution and record
the specific source files and commit used.

## Next milestone

Keep repaired color, target depth, temporal correspondence and jitter coherent,
and improve source coverage without eroding the confirmed first-person mask.
See [the September 5 offline investigation](AFW-overnight-20260905.md) for replay
validation, a non-deployed filtered-world candidate, and the remaining data gaps.
Community Shaders may supply optional higher-quality data without becoming a
dependency.

## Inputs for an exact reconstruction

A deterministic opaque-surface reconstruction needs more than color plus one
depth buffer. For every target-eye pixel it ideally has:

1. Target-time visibility: the nearest surface identifier and depth in the
   missing eye.
2. Target-time shading for that surface, or enough material/lighting data to
   reproduce it.
3. Per-surface motion from the source sample to the target time. Camera motion,
   actor-root motion, and skinned vertex motion are separate signals.
4. Layer identity for camera-relative first-person geometry, alpha-tested
   foliage, transparency, particles, water, and UI so unrelated layers are not
   compared or composited as one opaque surface.
5. Color for newly visible surfaces. No image warp can recover a surface hidden
   in both the previous same-eye image and the current authoritative eye.

OCU now has exact camera motion, depth, current-other-eye color/depth, and an
explicit first-person geometry mask. Skyrim's native vectors add object motion,
but moving skinned characters are not guaranteed to have exact per-vertex
target-time motion. The fundamental remaining gap is newly visible color. A
wider authoritative-eye render/guard band can reduce outer-FOV holes, and the
current other eye can fill many ordinary stereo disocclusions. Pixels absent
from both sources require a new render, retained multi-frame/background data,
or an inpainting estimate; they cannot be made exact from the present pair.
