# Native hands v11: locate hand-color provenance

## Scope

User clarified the v10 headset/controller-motion regression is an extra
hand-colored image, not the stationary distorted-background hand silhouette.
Native composition copies current target color/depth/motion at the same pixel.
Read-only review found no established hand transform or cache-slot mismatch.
The historical and other-eye world sources exclude original hand geometry
coverage, not every final-color pixel influenced by hand shading, alpha or HUD.
This is a hypothesis to test, not a diagnosis of SSS or temporal AA. Skyrim TAA,
FXAA and OC temporal upscalers are off. No Community Shaders edits are made.

## Independent correctness fix

v10 accepted history uses output alpha as internal known/unknown coverage. But
stereo CSColor retained the source game's alpha. A valid stereo fill with alpha
<=0.5 could therefore be replaced by the final spatial hole fill. In native
history-first mode only, mark successful stereo RGB writes alpha=1. Legacy
alpha remains unchanged. Preserve main's gather and deployed isolated source's
point-scatter distinction; do not deploy the unrelated broad main build.

An exact-shader regression fails on the old shader and passes after the fix:
66938 checks each on hardware/WARP, main and isolated source, D3D debug clean.
Source alpha 0/0.25/0.5/1, both eyes, stationary and signed camera movement,
final fill preservation, and legacy RGBA are covered. Latest older image-bearing
capture's four submitted-color crops had alpha255 throughout. This bug is NOT
proven to explain the newly reported colored trails.

## Bounded stage capture

`AFWNativeHands.request` still enables the existing 146s Input v9 trial.
An additional `NativeHandTrail.request` enables OC's diagnostic only. Its name
intentionally does not conflict with Input's AFW-prefixed exclusive requests.
Consume once per process, no recurring filesystem probes without a marker.

After first eligible native history-first frame: four samples due at 10, 12,
35 and 37 seconds, alternating requested output eye 0/1/0/1. Pending readback or
writer delays selection instead of queuing overlapping bundles; deadline 65s.
Snapshots preserve the actual world-skip path. No full-native world oracle is
requested and target retained color must NOT be labeled a native world goal.

Each sample contains 15 unscaled lower-center crops, up to 1280x1280:

- Previous same-eye color, depth, original/final-depth-validated hand mask.
- Current target color, depth, hand mask, raw motion.
- Current other-eye color, depth and hand mask.
- Output after validated history, after stereo fill, after native hand compose.
- Final output motion and depth.

The AFWTEX1 headers and per-plane manifest retain original pixel origins and
full-eye dimensions. Cropped-away data is unknown, never a black native goal.
Exact embedded warp/stereo shaders, the 512-byte constant buffers, three camera
records, generation/eye facts, stereo-dispatch and pipeline-completion receipts
are included. Runtime shader+constant metadata stays below the 64KiB blob cap.

All GPU copies precede one event query; readbacks use DONOTFLUSH and DO_NOT_WAIT.
Poll maps at most one plane per game generation. Disk writes run asynchronously.
No added shader pass, full-world color render, Flush or GPU wait. One bundle at
a time, 20 planes max, 128MiB payload hard cap (256MiB conservative staging+CPU
bound); normal RGBA8/RG16/R32/R8 inputs total about 80MiB/sample. Capture copies
and CPU transfer still have cost and may cause brief dips; do not use this run
as an isolated production performance benchmark. Writer future may join only
at process shutdown. Let the run finish rather than exiting during capture.

Header GPU tests: 1724 checks on hardware and WARP debug, including exact crop
bytes, formats, schedule/parity, resource limits, context/predication rejection,
pipeline state preservation, failure and delayed-completion receipts.

## Next user run

Load and keep hands visible near the lower-middle of the view, away from edges.
At about 20s, gently turn the headset back and forth for about 20s while keeping
controllers still. Then keep the headset still and move hands for about 30s.
Broad windows cover capture times around 28/30s and 53/55s after eligible load;
no exact frame timing or movement-trigger threshold required. Remain in game
for about three minutes total so the trial returns to baseline and reports.

Afterward verify four completed samples, both parities and capture hashes; inspect
the first stage containing colored pixels beyond hand geometry. Compare current
masked output to target native-hand tuple exactly, but never score unrendered
target world color. Preserve the successful stationary/strafing/stick-turn behavior.

## Deployment receipt

Isolated OC Release build succeeds. Built/game/Vortex OC SHA256:
`D0468EA51544E31DB5FE5F21039E711DA6368C1F2C5BFB610721CE674874ED2E`.
Input intentionally unchanged, both destinations:
`F1DED6E5603206FD19DA60D725E0B2B338D4FB2E9DC50E9E468F8D4272D9AEB7`.
Both INIs unchanged:
`CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Skyrim was closed; existing destination v10 hashes checked before replacement,
new deployed hashes verified. Backup under
`build_clean_vs/afw_backups/20260908-native-hands-v11-provenance/` contains v10 OC,
v9 Input, both INIs, both current logs and v10 performance report. Only the two
test request markers above are armed. No old captures deleted, CS edits, INI
changes, staging, commit or push.

Main/isolated WarpFrameFromSource and warp shader match after line-ending
normalization; intentional world gather/point difference preserved. Capture
header copies match SHA256. Compiled isolated metadata blobs total about 50KiB
(50503 bytes), below 64KiB limit; normal 15-plane payload is 83558400 bytes plus
metadata. The capped copy cost is diagnostic-only and drops away after sampling.

`tests/afw_hand_trail_audit.py <HandTrail-root-or-sample>` checks the saved stage
contracts, native masked tuples and generation/crop consistency. Eleven Python
tests cover malformed/incomplete captures and known stage/tuple regressions.
It does not automatically detect hand colors or claim perceptual warp quality.
Require four complete sample directories and a successful schedule receipt in
addition to per-sample checks.

## Completed capture receipt: current hand color is stale

`AFWCaptures/HandTrail-90228-2355782328` completed all four requested samples,
both output eyes, without reaching the deadline. Every stage-copy invariant
passes: accepted history survives stereo, accepted stereo survives final fill,
and the final native tuple exactly copies its target inputs. Those checks alone
did not certify the age of the input color.

In all four samples, **100% of historical hand-mask pixels have exactly identical
RGB in history-color and target-color** (155007, 293327, 562683 and 620507 pixels).
Their target geometry masks and depth have changed. Sample 2 additionally has
identical RGB throughout its entire 1280x1280 crop, despite 166484 changed mask
pixels. This whole-crop observation is specific to sample 2; samples 0, 1 and 3
contain changes outside the historical hand coverage, including UI.

Concrete sample 2 / eye 0: crop pixel (900,450), full-eye (1549,1485), has current
hand mask 255 and depth 0.52249. Its historical mask is 0 and depth is 0.97511
(background). Yet both target/history RGB are (142,129,120)/255, the historical
background. History and stereo stages both leave this pixel unknown; final
native-hand composition copies that stale background into the current hand.
At crop row 150, one historical finger spans x646..688 while current geometry
spans x693..735. Color did not follow the fresh geometry. The target-color
metadata's "current hand shading" label describes the intended source role,
not a validated final-color freshness contract.

This locates a genuine color/geometry mismatch before the native-hand copy and
explains missing hand-colored coverage in this capture. It does not establish
which upstream pass failed to refresh final color, prove every reported trail
has one cause, or provide a full native-world goal. Investigate submitted color
production/routing before changing mask dilation, camera strengths or stereo
fill preferences.

The offline audit now separately reports exact RGB/depth agreement within the
historical, current and union masks, mask symmetric difference/IoU, and a narrow
`suspicious_unchanged_hand_color_despite_changed_geometry` diagnostic. It does
not reject stationary identical color, does not declare changed RGB fresh, and
does not change the independent stage-contract pass/exit result. Fifteen Python
tests pass, including stale shifted color with a correct native copy, legitimate
static identical color, changed current color and absent hand coverage.

Matching performance report `NativeMaterial-90228-2355770906/performance.txt`:
8996 candidate frames, 17992 hand resolves, no coverage/missing-depth/OC-reject
failures. Whole-phase GPU means: baseline 9.58831ms, candidate 9.85870ms, recovery
9.63117ms. The +0.23..0.27ms candidate difference is **not isolated render cost**:
movement/scene and the four diagnostic readbacks differ across phases. Preserve
world-color skipping while tracing the final hand-color producer.
