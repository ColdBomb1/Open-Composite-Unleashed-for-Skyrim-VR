# AFW revision-2 capture audit — September 5, 2026

## Result and scope

The user's run saved a complete, structurally valid bundle:
`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/Temporal-20260905-083624`.
It contains 14 consecutive frames (4 pre-motion, 10 motion), generations
907–920, alternating output eyes, and both actual NGX evaluations per frame.
The source is the immediately preceding generation. No NGX history reset occurs.
The native target is recorded as a comparison only, never a reconstruction input.
Render size is 2114x2114; DLSS output size is 3644x3644.

At completion of this capture audit the capture-only DLL was unchanged, SHA-256:
`6177C2F21CCD005E6F124F05FBD604A71765314704D005A92A7D0F0D81E1CD20`.
Only `aswCaptureEnabled` was changed to false in the game/Vortex configuration
after validation. No runtime warp, depth flag or motion algorithm was changed.
The subsequent, separately tested DLSS-only fixes and their deployed hash are
recorded in [the DLSS contract review](DLSS-contract-review-20260905.md).

### Why recording stalled

The log arms recording at 08:36:12.621, detects locomotion at 08:36:24.202,
finishes the GPU burst at 08:36:24.959, and reports COMPLETE at 08:36:30.921.
Saving alone takes about 5.96 seconds. Before that, native oracle rendering and
full-resolution GPU-to-CPU readback substantially increase frame cost, including
while waiting for motion. Initial buffer preparation is only about 16 ms; do not
attribute the whole stationary FPS drop to allocation.

The 14 frames span approximately 1.04 seconds of predicted display time; median
predicted interval is 80.06 ms, maximum 133.33 ms. These are not exact wall-clock
dispatch intervals. Captured NGX evaluation deltas also show long frame times.
This is useful diagnostic data, **not a normal-performance quality benchmark**.
It records left-strafe onset, not the later stop or a full left/right sequence.
The inspected frames show hands and static scene edges, not a prominent NPC.

## 1. First-person mask semantics are wrong in this run

Full-resolution comparison over every pixel of all 14 native target frames:

`(native_target_first_person_mask != 0) == (native_target_depth < 0.999999)`

There are **zero mismatches in every frame**. Frame 006 has 3,753,299 mask pixels
out of 4,468,996: roughly 84% of the image. The mask visibly includes ground,
walls and trees, not just hands/arms. The previous assumption that a populated
explicit mask was an exact body identity buffer is disproved by this recording.

The source selector in `Hook_OMSetRenderTargets` identifies first-person depth
using only "different from main depth, same dimensions and format." The log
repeatedly adopts two distinct 4228x2114 textures, even after recording completes.
Changing the selected pointer also releases/recreates its copy/SRV resources;
the performance cost of this churn has not been isolated.

The stereo shader's mode-2 body tests trust this mask. Sampled ownership in
frame 006 assigns about 62.4% of output pixels to current-body handling and only
9.3% to current-world handling. This is consistent with misclassifying the world,
not with a subtle hand-silhouette fill error. Because oracle recording disables
eye raster suppression, verify the normal suppressed-render path separately
before claiming all consequences occur identically in normal gameplay.

Next: identify a genuine first-person renderer pass/draw scope, then derive its
coverage/depth and verify that world surfaces are excluded. Existing engine hooks
are the first place to investigate; no Community Shaders modification is needed
for this audit. Do not accept an occupancy/depth cutoff as proof of identity.

## 2. Fixed per-frame teleport rejection drops ordinary strafing

Two AFW paths in `dx11compositor.cpp` accept translation only while squared
distance is below 225 (15 game units per frame). One controls the horizontal
origin delta injected into camera motion; another controls filtered locomotion
and subsequently the body-motion gate.

Frame 004 has a 6.49-unit actor translation and gets horizontal correction.
Frames 005–013 have 28.07–35.73-unit translations and **zero horizontal origin
correction**, despite continuing ordinary strafing. The filtered locomotion delta
decays during this movement; `bodyMotionActive` becomes false from frame 009.

Recording-induced slow frames exposed a genuine timestep-dependent guard. The
camera-MV field can reproduce its recorded matrix perfectly while that matrix
omits required motion. Do not treat such agreement as proof of correct movement.

Next: distinguish camera cuts/teleports from legitimate motion using elapsed time
and trustworthy discontinuity state. Preserve loading/cut safety, but do not
interpret a fixed frame-distance threshold as a speed-independent test. Separate
motion filtering from geometry ownership. Retained actor/camera positions support
offline reconstruction of unclamped transforms without another capture.

## 3. Depth calibration and NGX declaration disagree

Numerical matrix-layout and perspective-structure checks pass for the renderer
projection recovered as `inverse(view) * currentVP` in row-vector convention.
Its depth coefficients are approximately A=1.00003669, B=-13.00047779, w=z:
standard Z (near=0, far=1), with near about 13 and far about 354,000 game units.
The far estimate is sensitive to the precision of the recorded coefficients.
AFW warp constants instead specify near=5 and far=100000.

All 28 captured NGX dispatches use feature flags 74, including `DepthInverted`.
Recorded NGX depth matches the corresponding AFW/native depth on the sampled
grid; there is no intervening inversion in those sampled inputs. Sky is near
1 and foreground depth is smaller, consistent with the recovered projection.
The reversed-Z comment at DLSS feature creation is not supported by this data.

Next: establish renderer-derived projection and physical-unit transforms, and
correct the declared NGX depth convention through a controlled comparison.
The empirical stereo scale 27 may partly absorb the wrong near-plane assumption
(`72*5/13` is about 27.69); this is a hypothesis, not a validated calibration.
Do not fix only the scale and leave an inconsistent geometry/depth contract.

## Replay and remaining temporal limitations

The runtime replay uses captured shader text and constant buffers, with native
target data withheld from reconstruction. Frame 000 and frame 006 reproduce
captured RGB with zero mean absolute error. Frame 007 differs by only 0.000077
8-bit RGB levels on average; do not claim every parallel scatter is bit-exact.
Native-goal RGB MAEs are approximately 3.99, 10.00 and 9.72 respectively. These
are baseline measurements under distorted timing, not quality improvements.

Recorded camera clip-to-clip matrices reproduce camera MVs to roughly 0.001 px
median, with larger tails consistent with half-float precision. This validates
layout/replay, not independent correctness of the original transforms.

Native DLSS evaluations declare target jitter; warped evaluations declare source
jitter even though the final image mixes source times and eyes. That remaining
sampling-phase contract requires investigation alongside coherent color/depth/MV
ownership. Continuous per-eye handles and no resets are confirmed, but the
opaque warm NGX history preceding the burst is unavailable for exact offline
DLSS reevaluation. Native oracle rendering may also affect upstream temporal
effects; a production-path control remains necessary later.

## Reproduction and artifacts

From the repository root, with NumPy and Pillow available:

```powershell
$env:OPENBLAS_NUM_THREADS='1'
python -B OpenCompositeSkyrimVR/tests/afw_temporal_contract_audit.py 'C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/Temporal-20260905-083624' 'OpenCompositeSkyrimVR/build_clean_vs/afw_eval/temporal-20260905-083624/audit'
```

The script validates structure, checks full-resolution mask semantics, samples
camera/depth/NGX contracts, and decodes unmodified recorded RGB previews. It does
not edit original capture data. The output directory contains `contract-audit.json`
and native/recorded-warp/NGX/mask PNGs for frames 000, 004 and 006.

Sibling `frame-000-baseline`, `frame-006-baseline` and `frame-007-baseline` folders
contain runtime replay results/metrics. A copy of `OCUnleashedSKSE.log` in their
parent directory preserves this run's evidence before a later launch overwrites
the game log. No ImageMagick or high-thread-count image processing was used.

Priority: verified pass identity, timestep-safe composed motion, renderer-derived
depth/projection, then one coherent surface winner for color/depth/MV and jitter.
Do not request another recording or tune disocclusion thresholds before using
the evidence already retained here.
