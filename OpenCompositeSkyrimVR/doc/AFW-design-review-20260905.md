# AFW design review and next capture

## Bottom line

Keep the working alternating-eye cadence, render suppression, pre-upscale color
cache and continuous per-eye DLSS history. Retain the goal of explicit
first-person identity, but **do not trust the current mask as that identity**:
the new recording disproves this assumption (see finding 4 below).
The next major improvement should be a **coherent surface reconstruction**, not
another collection of motion-strength and depth-cutoff adjustments. A winning
surface must determine color, target depth, previous-frame correspondence and
confidence together.

This is a source/capture review, not evidence that the proposed replacement has
already improved gameplay. The user's successful motion/hand tests remain
valuable regression cases. They establish that those tests look good; they do
not establish exact calibration, arbitrary-motion correctness, or temporal
stability in all scenes. The overnight candidate remains separate and undeployed.

The successful revision-2 recording and its semantic checks are documented in
[the capture audit](AFW-capture-audit-20260905.md). Structural validation passed,
but it exposed an all-scene "first-person" mask, legitimate locomotion rejected
by the fixed per-frame teleport cutoff, and a confirmed depth-contract mismatch.
Resolve these before interpreting aggregate warp quality or tuning hole filling.

## Findings, ordered by importance

### 1. Color and temporal metadata can describe different surfaces — confirmed

In `ASWProvider.cpp`, the base shader writes `warpMotionOutput` using
`parallaxUV - uv`, even when its cross-eye fallback supplied color. Its depth
output is sampled source hardware depth, not necessarily re-encoded depth in
the destination camera. `CSColor` and `CSBodyResolve` then replace color without
updating those outputs. The DLSS callback consumes that final color alongside
the earlier depth and motion.

This is a structural mismatch, not merely a hole-filling quality issue. It can
give the upscaler the wrong surface correspondence at exactly the pixels whose
visibility changed. Improving a single RGB comparison cannot validate this.
The previous local-plane experiment's silhouette regression does not demonstrate
that keeping inconsistent depth is correct: it exposes a separate visibility or
calibration problem that also needs solving.

Proposed contract: one winner record per pixel containing source eye, source
generation, subpixel source coordinates, geometry layer, target-camera depth,
previous same-eye correspondence, and validity/confidence. Resolve all outputs
from that record. For a genuinely newly visible surface, report unavailable
history rather than fabricate a trustworthy motion vector. A reactive/bias mask
is appropriate for unavailable correspondence, not as a substitute for correct
depth or motion on stable surfaces.

### 2. Geometry and depth conventions are not fully established — confirmed risk

The stereo transform uses XR eye poses and FOVs with an empirical factor of
27 depth units per meter. Other legacy paths contain 72; temporal AFW currently
sets the pose delta to identity, so these are not simply two simultaneously
applied factors. RSS renderer matrices also contain camera-relative coordinates
and world scale. Tuning 27 against an image is not proof that it matches all
world scales, projections, near planes and sampling phases.

More urgently, `DlssUpscaler::EnsureFeature` sets `DepthInverted`, whereas AFW
uses the standard-Z linearization `near*far / (far-d*(far-near))`. The retained
NPC capture has native raw depth minimum 0.26436, median 0.97917 and maximum 1;
its near/bottom region has much smaller values than distant geometry. This is
consistent with standard Z. The September 5 revision-2 recording now confirms
standard Z from the renderer projection and records that same depth convention
at NGX evaluation, while `DepthInverted` remains set. The renderer near plane is
about 13 game units, whereas the AFW constants say 5. This is a concrete mismatch,
not just a risk inferred from an old depth histogram. Correct projection/units
and feature flags through a controlled test; do not merely retune the factor 27.

Capture each eye's renderer view and unjittered VP, actor/camera positions and
the exact origin delta injected into the camera-MV transform. Derive projection
and eye-to-eye transforms in that renderer coordinate system, then test round
trips against target depth and camera-MV oracles. Do not assume the array's
storage convention from a comment: validate it numerically. Missing pixels at
silhouettes must not be used to fit camera calibration.

### 3. Turning and locomotion still use different estimators — confirmed

Temporal AFW selects a previous camera-MV field during yaw, with yaw-ratio
scaling and a raw-depth near-field branch. Outside yaw it can select current
opposite-eye game MVs via FOV/ray alignment and a disagreement threshold. The
opposite-eye lookup does not establish depth-correct binocular correspondence
or transform both endpoints of a motion vector into the target eye.

A previous frame's backward vector evaluated at a source pixel is also not an
exact future backward vector. Reusing it is an extrapolation approximation; it
does not generally invert the flow under changing motion. The unused exact
`cameraMode` shader branch does not mean exact matrix reprojection is active.

Recommended replacement: use the composed current/previous renderer camera
transform for static geometry regardless of controller input. Carry object
motion separately, with correct source and target time/coordinate conventions.
Prefer current-other-eye geometry where valid; use history to cover what that
eye cannot see. Do not simply add complete camera flow and complete game flow:
that double counts motion. If only 2D object flow exists, depth changes and
occlusion make its full 3D transport underdetermined; mark that limitation.

### 4. The purported exact hand mask includes the scene — confirmed in recording

The initial review assumed the explicit mask was authoritative. Full-resolution
checks now show that the native-target mask equals all non-clear scene depth
at every pixel in all 14 recorded frames. It covers 80–90% of the image, including
ground, walls and trees. It is not a hands-only mask in this run.

`Hook_OMSetRenderTargets` classifies any non-main depth texture of matching
dimensions/format as first-person depth. That does not establish render-pass
identity; the log repeatedly adopts two different such textures. Later body
passes trust this classification and, in frame 006, claim roughly 62% of the
output. Capture renders the oracle eye normally, so a suppressed-render control
is still required before generalizing every observed consequence to production.

Identify a verified first-person pass or draw scope before constructing the mask.
Do not replace one ambiguous classifier with an occupancy or arbitrary depth
threshold. Body handling also changes at a locomotion/turn threshold. The new
recording shows that the 15-unit per-frame movement rejection causes the filtered
locomotion delta to decay and disables body-motion handling during a continuing
strafe. Neither that switch nor hand ownership should depend on this failure.
The user-confirmed hand behavior remains a regression case, not proof of the
classifier. A common scene visibility test is still needed for body compositing.

Turning off all hand compensation is not generally correct: controller motion,
head translation/rotation and animated fingers still move hands relative to the
eye. Correct options are first-person transforms/velocity with consistent depth,
or a cheap fresh target-eye first-person render. The latter is worth measuring
as a hybrid, using the existing renderer hooks without a Community Shaders
dependency. It must preserve occlusion, materials and postprocessing, not just
paste a flat hand image over the world.

### 5. Jitter and history need a single explicit contract

The continuous native/warped per-eye DLSS sequence fixed an important cadence
problem. Keep it. But a generated eye mixes previous-same-eye and current-other-
eye samples, then declares the previous source's jitter as one global phase.
AFW camera-MV generation also currently passes zero jitter parameters. These
choices need a pixel-space audit, particularly around foliage and subpixel edges.

Choose one target sampling lattice. Unjitter each source ray, project into that
lattice, and output vectors with the convention actually declared to NGX/FSR.
Returning a source coordinate difference is not sufficient if source and target
phases differ. Do not globally reset DLSS or suppress all history to hide errors.
FSR's separate warp callback has different history/jitter handling and needs
its own parity work; the DLSS fix does not automatically validate FSR.

AMD documents that temporal inputs must use consistent jitter/depth conventions,
and defines motion as current-to-previous surface correspondence; inverted depth
must be declared explicitly. These support the contract above, not any specific
claim that our new algorithm is validated.
[FSR temporal integration documentation](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/super-resolution-temporal/).

### 6. The old oracle capture changed the upscaler path — confirmed

`ShouldRenderNativeCaptureFrame` disables raster suppression so the missing eye
is really rendered. `AFWSingleEyeRenderActive` previously used that suppression
bit to decide which DLSS history path to run. Thus collecting a native reference
could switch from the production alternating history to native rendering plus
separate warp history. Old RGB replay tests are still useful, but not proof of
production DLSS behavior.

The capture build now separates logical AFW/upscaler cadence from diagnostic
native rendering. It skips the oracle eye's normal DLSS evaluation and retains
the usual native/warp evaluations through handles 0 and 1. The native reference
is pre-upscale and is not bound to the reconstruction shader during recording.
Nonzero `aswDebugMode` is refused. No native goal is a reconstruction input.

Recording still changes GPU workload, bandwidth and frame timing: this is a
quality/correspondence test, not a performance benchmark. Native oracle rendering
may also change renderer-side temporal effects upstream; a later suppressed-
render control recording should test that separately.

## What can and cannot be exact

| Information | Available / next action |
| --- | --- |
| Current other-eye color, depth, raw/camera MVs | Already available; validate correspondence before trusting |
| Previous same-eye inputs and body-mask buffers | Recorded with generations; current mask semantics fail validation and must not be treated as exact identity |
| Renderer projection, relative camera transform, origins, jitter | Read existing RSS/bridge data; record and verify rather than infer from XR alone |
| Final visibility and previous correspondence | Must be reconstructed consistently; current ownership texture is only partial provenance |
| Actual NGX inputs, flags and warm output sequence | Record at evaluation; internal accumulated NGX history cannot be serialized here |
| Hidden background unseen by either usable source | Absent; history, guard-band rendering or selective fresh target shading can supply some, not all |
| First-person geometry at target time | Investigate selective native draw or existing replay/transform hooks |
| Object identity, skinned/deforming motion, transparency, lighting changes | Not fully represented by one depth and 2D MV; additional renderer data or fresh rendering needed |

A perfect image is not recoverable from these images in general: a previously
hidden surface may have never been sampled, and view-dependent lighting or
transparency need not match the other eye. This is not a reason to accept
avoidable camera/metadata errors. Separate missing information from incorrect
use of information already available.

## Implementation sequence after the recording

1. Establish real first-person pass identity; repair the timestep-dependent
   locomotion rejection; validate projection/depth direction and scale, eye
   rects, jitter and generations. Run static-plane, foreground-edge and pure-
   motion synthetic tests. The captured camera fields validate matrix layout,
   but are implementation outputs, not independent correct-motion oracles.
2. Introduce an offline winner-record resolve for color + depth + MV. Start
   with static world coverage, retaining the confirmed hand path as a comparator.
3. Use a depth-discontinuity-aware mesh/quad or conservative subpixel footprint
   for coverage. Avoid bridging foreground/background with oversized splats;
   deterministic ownership and depth-aware filtering matter as much as coverage.
4. Add explicit first-person ownership and object-motion transport. Evaluate a
   cheap native first-person pass if available information is insufficient.
5. Integrate one jitter convention and coherent previous correspondences into
   continuous per-eye upscaling. Compare raw and upscaled sequences separately.
6. Optimize measured work: avoid the base shader's repeated 25-by-3 stereo
   search when a shared visibility buffer supplies the answer; classify tiles/
   dilate masks once, and reuse ownership. Preserve the render-skipping gain.

Do not accept whole-image MAE alone. Report silhouette false-positive/negative
coverage (including hands), transported temporal residual/flicker, stable-surface
texture alignment, binocular consistency and end-to-end GPU/CPU cost. Tune on
one capture and validate on independent scenes/motion directions. A one-level
RGB difference or plane error is not equivalent to a perceptual stability win.

## Capture v9 protocol and limitations

The capture-only build preserves the confirmed runtime shaders; the filtered
world candidate from overnight is not included. No Community Shaders changes.

- Leave DLSS on at the present settings. Use a stationary NPC with visible
  background and hold both hands in view; keep the headset reasonably still.
- Load the save and stay still for about **15 seconds**. The recorder arms after
  10 seconds of eligible gameplay and prepares a bounded full-resolution buffer.
- Strafe one direction steadily for about **2 seconds**. No right-stick turn
  for this first recording. Then release, wait for saving to finish, and quit.
- The recorder retains 4 or 8 consecutive pre-motion frames and the following
  full-resolution frames, with a budget-sized total capacity of 8–48. This is a short
  onset burst, **not** a claim to record the entire two-second movement or stop.
- Each frame stores all three input views' color/depth/raw MV/camera MV/FP mask,
  the generated color/depth/MV/ownership, matrices, jitter, generations, poses,
  and both actual NGX evaluations' resolved inputs, bias masks, outputs and flags.
- It does not reset NGX. Its in-game outputs include warm history; the opaque
  history preceding the recorded interval is **not** available for exact replay.
  Longer replay with a controlled warmup is a separate later experiment.
- Raw data are written only after the burst. A saving hitch is expected; speed
  during capture is not representative. Capacity is bounded by 12 GiB and half
  available physical memory, with disk checks and a 60-second trigger timeout.
- Bundles are saved under `SkyrimVR/AFWCaptures/Temporal-*`. A versioned manifest
  and explicit COMPLETE/INCOMPLETE log are the confirmation, not feeling a hitch.

Follow-up recordings should isolate stop/reversal, combined turn+strafe, moving
hands while stationary, moving NPCs, and foliage. Do not combine every motion
into the first calibration capture and lose the ability to identify the cause.

## Deployment and verification

The initial capture-only Release build was deployed to both game and Vortex
copies with SHA-256:
`8FBE6A71A58568E49A0A7A7EA376B64DFAAD2258CF64EA5B760D3A190E49A898`.
`aswCaptureEnabled=true`, with existing DLSS and AFW settings retained. Previous
DLLs and configurations are preserved under
`build_clean_vs/afw_backups/20260905-review-capture`.

The isolated capture build's warp and stereo-scatter HLSL strings were checked
against commit `c975817` and are unchanged. The overnight reconstruction
candidate remains offline. Both Release builds succeeded, the nine capture
validator tests passed, and `git diff --check` passed. Structural capture tests
do not establish image quality or the correctness of the depth convention.

### First v9 run: recorder budget rejection, not a motion failure

The September 5 08:22 run loaded the expected DLL and armed at 08:22:53 after
the ten-second warmup. It immediately logged insufficient memory/disk for the
minimum 16 full frames and disabled capture. There is no saved native/warp pair
from this run to evaluate. The user moved forward into position, waited still
for 15 seconds, strafed left/right, and quit normally.

The actual render/output sizes were 2114x2114 / 3644x3644. The conservative
per-frame estimate at this output size makes the old 16-frame minimum exceed
the recorder's 12 GiB ceiling; the first deployment should have covered this
case. The failure log alone did not distinguish memory from disk, but the drive
still had about 210 GiB free on inspection. Do not attribute failure to movement.

Recorder revision 2 uses a separately tested budget policy: capacity is the
even frame count fitting the lesser of 12 GiB, half available physical memory,
and disk space minus 2 GiB. Minimum 8 frames retain four pre-motion and at least
four motion frames; capacity 16+ retains eight pre-motion frames. Full image
resolution, precision and captured inputs are unchanged. Logs now include
actual dimensions, per-frame estimate, free RAM, RAM/disk budgets, selected
capacity, pre-roll count and disk-query errors. This is still a short calibration
burst, not a replayable multi-second DLSS warmup.

Both Release builds and the portable compile-time budget/property tests pass;
all 13 capture-validator tests pass. The replacement capture-only DLL hash is
`6177C2F21CCD005E6F124F05FBD604A71765314704D005A92A7D0F0D81E1CD20`.
The previous DLL, configuration and failed-run log are preserved under
`build_clean_vs/afw_backups/20260905-buffer-sizing`.
The next run successfully saved 14 consecutive frames. Capture has since been
disabled in both deployed configurations. See [the capture audit](AFW-capture-audit-20260905.md)
for verified results and the important timing/semantic limitations. No new warp
algorithm was deployed during that audit.
