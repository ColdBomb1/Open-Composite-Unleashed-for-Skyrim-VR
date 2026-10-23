# V95: independent source canvas and renderer-origin history

This continues the requested architecture: render and postprocess one eye,
reconstruct the partner, then submit the finished pair. It is an **offline
implementation milestone**, not a deployed whole-engine conversion. Installed
backend V93 and Input V88 remain unchanged. DLSS work remains deferred.

## Implemented

- The reconstruction now has independent source, historical-source and display
  grids. Seed projection and source sampling use source dimensions; visibility,
  inverse lookup error, output writes and resolve use display dimensions.
  Overscan no longer implies upscaling or lowering the displayed pixel density.
- `AFWFinishedEyeFrustum.h::PlanPair` creates one fixed allocation for both
  alternating source eyes, preserving their integer real-eye crops and angular
  pixel densities. It recomputes border exclusion for the shared allocation;
  taking the maximum of two independently planned dimensions was insufficient.
- GPU tests generate a wider analytic scene, poison its excluded border with
  bright magenta, and reconstruct both physical eyes. They cover sky, finite
  geometry, first-person ownership, flipped source rows, unequal current/history
  grids, and historical hand rejection. Every expected display pixel is checked
  against independently evaluated scene color/depth. The real view is copied
  using its exact integer crop. There is no game postprocessing after either
  final output in this prototype.
- A source-camera-motion compute shader derives motion from actual renderer VP
  matrices and camera origins. This needs camera metadata for the previous
  frame, not a freshly rendered partner image. The camera pass is included in
  the replay work callback when enabled, including any future benchmark using
  that callback. No new timing comparison was run in V95.
- Full-native September 6 captures are now usable as withheld CPU references.
  The adapter validates consecutive generation, eye, projection, origin and
  jitter contracts. It hardlinks original images without modifying them and
  writes separate derived metadata. Current partner color, depth and masks
  remain CPU scoring inputs only and are never uploaded by this replay.

Source files: `tests/AFWFinishedEyeReplay.cpp`,
`tests/AFWFinishedEyeCanvasTests.h`, `tests/fixtures/finished-eye/{mesh,gather}.hlsl`,
`DrvOpenXR/AFWFinishedEyeFrustum.h`, `tests/AFWFinishedEyeFrustumTests.cpp`,
`tests/prepare_afw_finished_eye_oracle.py`, `tests/afw_finished_eye_report.py`,
and `tests/verify_afw_finished_eye_canvas.py`.

## Important correction to interpretation of old captures

The September 6 sequence contains an old locomotion inconsistency. Recorded
camera-only vectors differ from game vectors by median residuals of 11.21,
19.53 and 43.48 pixels in the last three sampled source images. The normal
moving-surface rejection consequently accepts only 8.8-9.7% of sampled world
pixels as static. This is not evidence that today's accepted V93 has that bug.

Deriving camera motion from the recorded renderer origins and matrices raises
that acceptance to 99.7-99.8%, without relaxing the rejection threshold or using
native target pixels. The source-to-target history transform also needs those
origins. At motion onset, using the older recorded transform incorrectly moves
world history before the renderer camera position advances. With the renderer
transform, world RGB mean absolute error drops from 7.854 to 3.297 (0-255 scale)
and the combined wrong-depth world fraction falls from about 15.18% to 1.27%.

For the last three frames, the final GPU implementation reduces unknown world
pixels from 33.176%, 31.606%, 34.137% to 4.202%, 10.656%, 4.743%. These are replay
coverage results, not visual acceptance. The original ordinary-FOV images
still lack content: 29-50% of withheld native hand pixels project outside the
current source view, with another 5-7% in the excluded source color border.
Overscan addresses that missing frustum coverage, not true self-occlusion.

In particular, historical background filling can produce a known pixel where
the reference has a hand. Hand unknown percentage alone must not be used as a
quality score: the final replay still has 7-34% of native hand pixels at a depth
farther than the hand. No current partner-depth repair was added to hide this.

Another test correction: writing alpha 0.5 to RGBA8 produced 127 on these GPU
paths, while the old scorer counted history only at 128. History is now encoded
as exactly 128/255; the scorer accepts any known, non-current provenance alpha
when reading earlier captures. This fixes reporting, not missing image content.

## Validation

- Release builds of both existing EXCLUDE_FROM_ALL replay/frustum targets pass.
- Final hardware and WARP eight-frame runs each pass 1,048,205 checks with no
  D3D11 debug warnings/errors. This includes 1,047,800 synthetic/canvas checks.
- Frustum tests pass 37,393 checks, including asymmetric paired allocations,
  native crop preservation, guarded ray coverage, invalid inputs and limits.
- The independent-grid change reproduces all eight original ordinary-grid
  replay outputs byte-for-byte before the explicit provenance-alpha change.
- Hardware versus WARP known/unknown coverage differs at 101 of 53,168,672
  output pixels. RGB/depth bit identity across drivers is not claimed.
- GPU camera vectors agree with the independent CPU reference within one
  R16G16_FLOAT quantization step plus 5e-7 UV. A first fixed 0.06-pixel bound
  failed on large captured motions because one half-float step can exceed it.
  Maximum discrepancies in the two largest-motion frames are 0.315 and 0.629
  pixels; the format-aware check passes. Do not report subpixel bit identity.
- Full-native color, depth and hand-region scoring completed on both drivers.
  These capture intervals are 53-67 ms and include recording hitches; they are
  not ordinary frame-time or present-day runtime performance measurements.

Artifacts live in `tests/artifacts/v95-source-canvas/`. `final-hardware`,
`final-warp`, their metrics/logs and `verification.json` are authoritative.
`oracle-*` keeps the original-history comparison, `origin-*` tests origin-only
correction, and `origin-motion-*` is the CPU-derived motion intermediate.
`gpu-origin-inputs` supplies source metadata for the final GPU path; target
images inside it are used only by the separate CPU report.

## Remaining engine work and performance limits

This code still does not change Skyrim's allocations, native stereo flag,
material shaders, UI producer or submit path. The larger canvas must be routed
through all of those producers/consumers coherently. `Common/VR.hlsli` currently
maps UVs and screen positions into two packed eye regions; its current-eye
selection extension deliberately preserves that layout. Merely allocating a
smaller texture or setting the stereo flag false cannot replace this contract.

The eventual layout must separate physical source-eye identity from storage
location, preserve the correct camera/temporal slot while the eye alternates,
and stop packed-eye processing at the producer level. Native helper regions,
depth/visibility, first-person rendering and single-view UI metadata remain
part of that conversion. Current pre-UI captures cannot validate menu parallax.

The wider canvas is a tested coverage mechanism, not an assumed performance
win. V94 geometry estimates required about 32-47% more pixels than one ordinary
eye depending on the nearest supported depth; the paired allocation can add a
little more. Its cost must appear in the final native/current/new comparison.
Do not combine the earlier 2578-square standalone warp timings with the user's
3560-square game measurements, or claim a 30% improvement from this work.

No new headset test, game setting change, capture request or deployment was
performed. The next integration needs a real expanded source produced by the
engine; no native reference pixels have been stitched into a fake wider input.
