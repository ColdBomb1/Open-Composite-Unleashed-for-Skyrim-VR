# V94: implementation toward a single finished-eye pipeline

The requested endpoint is one Skyrim eye through geometry, lighting and post
processing, followed by AFW reconstruction and submission of both eyes. The
partner must not depend on freshly rendered native depth, hands, lighting or UI,
and must not go through another Skyrim post-processing chain.

This change implements an **offline source-only reconstruction prototype and
render-canvas planner**, not that entire runtime. V93 remains installed. No game
settings, shader cache, DLLs or capture requests changed. DLSS remains deferred.

## Verified boundaries and dependencies

On the existing non-upscaled runtime, `ASWProvider::SubmitWarpedOutput` already
copies the prepared images directly to the OpenXR color swapchain. The
upscaler-callback branch is separate. There is no additional Skyrim bloom or
tonemap pass applied to that non-upscaled generated image at submission.

However, the reconstruction still consumes the current partner's native depth,
mask and hand color. `WarpFrameFromSource` binds these as `nativeHandsDepth`,
`nativeHandsMask` and the native target color; `SampleValidatedNativeWorld` and
`SampleCurrentWorldGapWeighted` use the partner's depth as their target surface.
`CSNativeHands` overlays the current native partner hands. Engine policy therefore
keeps stereo depth and lighting needed by those hands. The UI producer is also
explicitly retained in stereo, and its final layer is composited separately.
Changing submission order alone cannot eliminate those upstream dependencies.

The pre-UI world snapshot is after the game's world-color post chain. V64/V66
captures contain this completed world/hand color, separate UI, depth, masks and
camera metadata. They are useful for testing a finished-world warp; they do not
contain a single-eye menu depth/geometry contract or a full native partner world
color oracle. Native partner data in this work is CPU scoring data only.

## Implemented reconstruction

`tests/AFWFinishedEyeReplay.cpp` exposes only a current real `SourceEye` and an
older `SourceEye` to its GPU producer. Target projection/camera metadata does not
require drawing that target. No current partner color, depth, mask or motion
texture is uploaded or bound. The Python scorer reads native partner data only
after GPU reconstruction.

Two implementations in `tests/fixtures/finished-eye/` exercise this contract:

- `mesh.hlsl`: project an adaptive depth mesh, retaining pixel-sized quads at
  discontinuities and larger quads on planar surfaces. Keep visibility in a
  reconstructed depth buffer. No triangles bridge large depth/mask changes.
- `gather.hlsl`: forward-project current depth seeds, then recover continuous
  color through inverse lookup, source-depth validation and a bounded local
  seed search. Historical reconstruction runs only for gaps and the source-edge
  transition. Current animated surfaces retain priority; historical hands and
  independently moving history pixels are excluded.

Both consume already processed color; their resolve is part of reconstruction,
not another game post chain. Both preserve the V93 two-percent color guard and
one-percent transition idea. Unknown pixels remain explicitly marked. They are
not silently filled with target-native color or counted as correct reconstruction.

The newer compute path also keeps an explicit sky identity across homogeneous
division and interpolation. Treating a rounded `w/w` or weighted clear depth as
finite geometry produced patterned holes in the initial prototype. A projective
sky test catches that defect. Authoritative artifacts start with `final-`;
earlier mesh/gather/demand directories and timings are development experiments.

## Coverage results: not ready for live use

The final hardware compute replay covers eight 2578x2578 snapshots: four V64
turning captures and four V66 captures. Only the last V66 sample is a strong
locomotion example; the controller interruption limited the original capture.

| Capture set | Unknown world | Unknown interior world | Unknown native hand region |
| --- | ---: | ---: | ---: |
| V64 | 3.89-10.31% | 0.94-5.28% | 6.94-28.52% |
| V66 | 5.16-7.25% | 0.12-2.52% | 13.84-56.08% |

Interior excludes the outer two percent of the target image. A known pixel is
not automatically correct: the reports separately retain wrong-depth counts.
For example, V66 sample 3 has about 39.54% of its native hand region assigned
depth farther than the native hand. This is not acceptable hand reconstruction.
Current color/depth rejection, disocclusion and unavailable source coverage all
contribute; do not attribute every remaining hole to the source frustum.

A CPU audit projects withheld native hand depth back into the current real eye
using the captured, previously calibrated stereo transform. In V66, roughly
16.4-48.9% of native partner hand pixels land **outside** the real image, before
the color guard is applied. A further 5.6-11.4% fall within the excluded border.
The full count breakdown is in `final-v66-hardware-metrics.json`. This separates
unavailable current source color from overly conservative reconstruction. It
does not certify the fitted stereo calibration as an exact native projection.

Widening the single-eye render canvas can address frustum coverage. It cannot
recover a surface hidden behind an object from that viewpoint. Close hand
self-occlusion needs a separate temporal/object-motion treatment. Using the
old current-partner native hand overlay would defeat this architecture.

## Canvas implementation and its budget

`DrvOpenXR/AFWFinishedEyeFrustum.h` computes a canvas covering both display
frusta down to a supplied minimum target depth. It uses camera metadata, keeps
angular pixel density unchanged, allows for the color guard and bilinear
footprint, and returns an integer crop containing the unchanged native real-eye
grid. It rejects camera-plane crossings, invalid inputs and oversized resources.
The header is not connected to runtime rendering or skip permission yet.

For representative captured frusta and calibrated stereo translation:

| Minimum depth, captured calibration units | Eye 0 canvas | Eye 1 canvas | Pixels vs one ordinary eye |
| --- | --- | --- | ---: |
| 5 | 3612x2699 | 3619x2688 | 1.464-1.467x |
| 20 | 3336x2699 | 3343x2688 | 1.352-1.355x |
| 100 | 3263x2699 | 3269x2688 | 1.322-1.325x |

The reference ordinary eye is 2578x2578, guard fraction 0.02. These are geometric
coverage calculations, not measured game allocations or timings. The minimum
depth cannot be raised just to report cheaper rendering while omitting near
hands. At constant pixel density, overscan has a real cost; it must appear in
the eventual native-vs-AFW comparison. This method does not establish a 30% gain.

## Validation and measured prototype cost

- Release builds of `OCUAFWFinishedEyeReplay` and `OCUAFWFinishedEyeFrustumTests` pass.
- Hardware and WARP pass 125,409 synthetic checks: planar/constant depth,
  discontinuities, invalid inputs, current hands, moving-history exclusion,
  foreground ownership with stereo translation, and projective historical sky.
- Eight hardware capture replays and four WARP replays pass with no D3D debug
  warnings/errors. Each four-capture run reports 125,537 checks. This validates
  execution/invariants, **not visual acceptance**.
- Hardware/WARP final V66 coverage differs at 25 of 26,584,336 pixels across the
  four captures. Output color and depth are not claimed bit-identical.
- Frustum tests pass 36,779 checks, including interior rays, multiple depths,
  both eyes, canted transforms, integer native crop and unchanged pixel density.
- Python scoring runs successfully on final V64 hardware and V66 hardware/WARP.

Final standalone hardware ABBA timing uses 24 samples per mode per capture,
eight repetitions per query, no D3D debug layer. It includes projection, clears,
inverse lookup, history demand, and output resolve. `baseline` means the new
adaptive-mesh prototype; `optimized` means the new compute prototype. Neither
is native Skyrim or the accepted V93 warp:

| V66 sample | Adaptive mesh | Demand-limited compute |
| --- | ---: | ---: |
| 0 | 1.64934 ms | 1.00224 ms |
| 1 | 1.55078 ms | 0.999168 ms |
| 2 | 1.64890 ms | 0.981626 ms |
| 3 | 1.73727 ms | 1.09754 ms |

These results omit game rendering, allocation, runtime state preservation,
swapchain copies, UI reconstruction and the expanded canvas. No end-to-end new
performance saving has been measured. User's 3560x3560 readings remain 19.2 ms
native and 16.6 ms current AFW; do not subtract these 2578x2578 prototype timings
from those unrelated measurements.

## Remaining implementation

1. Route a single expanded real-eye canvas through the engine's depth,
   visibility, lighting, post and transfer consumers. Source and display grids
   must become distinct in the new warp; the current replay uses equal grids.
   The existing per-material stereo lease is not a whole-pipeline switch.
2. Reconstruct close player geometry with appropriate temporal/object motion,
   and fill true disocclusions without old hand/NPC silhouettes. Do not assume
   overscan fixes surfaces hidden behind foreground geometry.
3. Supply single-view UI geometry/depth or equivalent layer metadata. Warping
   menu color using the world behind the menu gives the wrong parallax. Current
   pre-UI fixtures cannot prove menu correctness for this architecture.
4. Retire all current partner-native dependencies together, including engine
   occlusion/visibility and temporal consumers. Publish only a complete pair;
   never label a retained stereo depth/hand pipeline as this endpoint.
5. Once correctness is ready, run one batched native/current/new comparison at
   matching resolution with settled windows. Report render, preparation and
   total GPU times separately. No new headset test is needed for this offline
   implementation; do not deploy the prototype with its known coverage failures.

Artifacts: `tests/artifacts/v94-finished-eye/`, including frozen source hashes,
final logs, images, reports and raw benchmark observations. Existing September 6
full native temporal captures were located for additional offline oracle work;
they have not yet been adapted or scored by this new replay. No new capture was
armed simply to repeat already available data.
