# V96 R3 results and expanded-source reconstruction

The 10:49 run completed all three capture bursts. The submitted-allocation
correction worked at the game's actual 3830x2758 per-eye size. All 24 eye records
passed the source/crop/projection/depth/motion audit. The engine rendered the
expanded FOV: maximum tangent error against the recorded renderer matrices was
3.98e-7. Native display crops were 2554 square, at [180,104] and [1099,101].

This establishes a real expanded producer, **not a completed mono renderer or a
performance improvement**. Both native eyes were rendered to record references.
No new native-versus-AFW timing comparison was made. Recording hitches and this
test's reduced resolution must not be compared with the user's 3560-square run.

Capture completed at 10:50:41.454. Shutdown began normally at 10:51:06.893; the
log subsequently reports the existing swallowed XR teardown exception. That
exception did not interrupt capture. Every recorded menuOpen value was zero:
the brief menu opening missed the scheduled windows. Menu reconstruction is
not validated by this run.

## Implemented offline from this run

`prepare_afw_source_canvas_replay.py` adapts the last native pair in each burst,
in both reconstruction directions. The GPU receives the expanded current real
eye's color/depth. Its target is the partner's native display crop. Source and
target dimensions and FOVs are independent. Withheld current partner images
are cropped into a separate CPU-reference directory, never uploaded to the GPU.

Projection depth uses the actual renderer near plane (13 game units), rather
than mixing it with the older near-5 calibration. Physical eye translation uses
an explicit 70 units/metre from this installation's fVrScale setting, not a fit
to native target pixels. V96 did not record the effective runtime scale, so this
remains caller-supplied metadata rather than an independently proven engine value.

The optional `--unsegmented-history-diagnostic` adds only the preceding frame's
real eye, which is the current target's physical eye in an alternating schedule.
It uses renderer matrices and camera-origin changes, maps the historical
expanded image into the current display crop, and builds camera-only motion on
the GPU. Game-versus-camera residual rejection and the two-percent color border
remain in place. Current visible source pixels retain priority.

This history mode explicitly lacks hand/UI ownership. Neutral mask bindings do
not establish that every pixel is world geometry. It is a diagnostic, has
`runtimeEligible=false`, and is not permission to remove native runtime inputs.
The current-only mode remains available independently.

`audit_afw_source_canvas_visibility.py` classifies withheld native depth on the
CPU after reconstruction. It reports outside/guard, matching surface, partial
bilinear support, occlusion and unresolved depth disagreement separately. Its
analytic checks include identity, translation, clear-depth sky, flips, border
exclusion and strip processing. It does not supply native depth to the warp.

## Corrected motion contract

V96 R3 wrote `motionUVSpace=packed-stereo`. That label conflated storage layout
with vector units. The installed `Common/MotionBlur.hlsli` computes motion from
each eye's NDC, yielding **per-eye UV vectors**, even though the render texture
is packed stereo. Extracting an eye does not require doubling vector X.

An initial diagnostic doubled X and appeared to show missing locomotion. This
interpretation was wrong. With unscaled vectors, median game-versus-renderer
residuals are 0.0003-0.0257 source pixels across 18 consecutive-eye transitions.
Motion-threshold acceptance is 94.08-99.87% of sampled pixels, including moving
content; that is not a semantic static-world accuracy measure. The incorrect
double-X interpretation is retained as an explicit audit control.

Future capture metadata now separates `motionTextureLayout=packed-stereo` from
`motionUVSpace=per-eye`. The backend builds with this metadata-only correction;
it was not deployed. Original recordings remain unchanged. The source-only
adapter consumes raw motion without changing its scale.

## Coverage and limits

| Burst / output eye | Current-only unknown | With history unknown |
| --- | ---: | ---: |
| 0 / 0 | 6.451% | 0.263% |
| 0 / 1 | 8.250% | 0.317% |
| 1 / 0 | 4.976% | 1.684% |
| 1 / 1 | 6.582% | 1.639% |
| 2 / 0 | 4.823% | 1.530% |
| 2 / 1 | 6.595% | 1.931% |

None of the target depth samples in this CPU audit were outside the expanded
source view or in its excluded color border. Roughly 69-80% of current-only
unknowns were fully occluded by nearer source geometry; only 3.3-4.6% had at
least half of a matching bilinear footprint. Much of the remainder had partial
surface support. This is evidence against spending more pixels on overscan to
address these particular holes, not proof that every possible pose is covered.

Coverage is not correctness. With history, combined too-near/too-far depth
fractions are 1.24-2.09% of all scored pixels; several increase relative to
current-only output. Source/target shading and final UI also differ. Near-depth
regions are not hand masks. Visual inspection still finds unresolved foliage
boundaries and notification/UI errors. Do not deploy a hole-filled image merely
because its unknown count is lower. Single-view UI geometry/depth and dependable
dynamic/first-person ownership remain required for the requested architecture.

## Verification

- Release replay and OCOVR builds pass; the backend reused all 11 production
  shader blobs without recompiling them.
- Current-only hardware replay passes 1,047,897 checks across six captures.
- Final history hardware and WARP runs each pass 1,048,048 checks, including
  1,047,801 synthetic/canvas checks, with no D3D debug warnings/errors.
- Every current-source color result is byte-identical with and without history
  on hardware. The native partner is still CPU-reference-only.
- Final hardware/WARP known-versus-unknown coverage differs at 115 of 39,137,496
  pixels. Bit-identical color/depth across drivers is not claimed.
- GPU camera motion is checked over every source pixel against an independent
  CPU projection, within one half-float step plus 5e-7 UV on both drivers.
  Maximum component error in large-motion regions is 0.468 pixel; do not claim
  sub-millipixel agreement there.

The first history replay accidentally supplied a read-only zero-motion texture
as its camera output. Camera-vector verification caught this even though the
D3D debug layer did not. The output now has a UAV, and `SourceMotion` explicitly
rejects an unwritable output. `history-diagnostic-hardware*` and its report are
failed-development evidence; only `history-final-*` is authoritative.

## Saved state and next work

Evidence: `tests/artifacts/v96-source-canvas/run-20260928-1049-complete/`.
It contains the audit, current replay, visibility/motion audits, final hardware
and WARP history results, CPU reports, replay verification, frozen source files,
and a SHA256 manifest of all 99 raw files (3,042,213,002 bytes). Raw captures stay
at `SkyrimVR/AFWCaptures/SourceCanvasV96-90876-1213922687/`.

After recording and offline checks, the guarded restoration script restored
the exact pre-V96 V93 backend and INI, including the original DLSS setting.
Input V88 stayed unchanged. `restoration-latest.json` and this run's
`restoration.json` record verified installed hashes. `deployment.json` is now a
historical V96 deployment receipt, not a claim that V96 is still installed.

Continue offline quality work with these captures before requesting another
outdoor recording. Resolve dynamic/first-person and UI ownership without feeding
fresh partner images into the GPU. Then integrate the single-eye producer across
the engine's storage and temporal consumers and measure native/current/new at
matched settings. The temporary 1.62x source allocation itself has a rendering
cost; eventual performance accounting must include it. No new headset test is
needed just to repeat this successful source-canvas capture.
