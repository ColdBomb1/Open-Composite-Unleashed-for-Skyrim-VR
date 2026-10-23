# AFW v20: preserve valid same-eye clear-depth history

## Valid v19 run, unlike the preceding failed v18 startup

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/HandTrail-149660-2444938343`.
The four samples are generations 2089/2240/3965/4114, eyes 0/1/0/1. Each records
adjacent same-eye history, `history_first=1`, both completed world stages, and
the final native-hand stage. `schedule.txt` reports selected=4, completed=4,
expected=4, deadline_reached=0. These are unscaled 1280x1280 crops at (649,1035)
within 2578x2578 eye images; unrecorded pixels remain unknown.

Input's run log confirms gameplay-bound technique attachment at 16:23:36.118
with installed=true/errors=0 and matching owner/caller. Retention starts at
16:23:43.940; six logged Fog-lease draws report issued=true beginning
16:23:43.948. The later 16:25:18.782 abort follows Journal Menu entry, after all
four samples completed. It does not invalidate the earlier active capture.
The failed v18 run and its baseline-only screenshots are not evidence for this
candidate's behavior.

The capture does not request a second native world render. Target color contains
retained native hands and skipped world color, not a full native-world goal.
Capture stalls/timing are not a steady-state performance benchmark.

## Captured failure: unnecessary history rejection exposes a stereo blind spot

All four stage-contract audits pass: zero native color/depth/MV tuple mismatches,
zero accepted-history pixels overwritten by stereo, and zero accepted-stereo
pixels overwritten by final composition. The old stale-target-color signature
is absent. These checks establish stage ownership, not perfect image quality.

| Sample | World pixels using final spatial fill | Of those, current depth exactly 1 |
| --- | ---: | ---: |
| 0 / left | 85,873 | 80,415 |
| 1 / right | 126,728 | 120,574 |
| 2 / left | 63,339 | 60,727 |
| 3 / right | 21,387 | 7,137 |

Example: sample 0, full-eye pixel (1182,1342), crop pixel (533,307), inside the
outward hand-shaped background footprint. Recorded after-history and
after-stereo alpha are both zero. Current depth and all four recorded history
depth taps are exactly 1; none of the history taps is a player-mask pixel.
The camera correspondence is approximately (1181.9137,1342.3146). CPU float32
reconstruction gives expected depth 1.000000119: the old strict `>1` test rejects
the pixel before otherwise usable same-eye sky taps are considered.

The projected other-eye hand occludes a different set of background rays than
the target-eye hand. In sample 1, projecting the recorded other-hand mask at sky
depth identifies 97,443 current-sky world pixels: 94,596 use final fill, 2,842
retain history, and only 5 obtain stereo fill. This is a cropped, texel-center
visibility estimate, not a full-image mask certification. It explains why a
background-only hand shape appears on opposite sides in the two eyes without
any accepted history being overwritten.

Final output motion records the fallback's sampled coordinate. Among known
sky fallback footprints, 80,277/80,361, 120,466/120,574, 60,372/60,637, and
7,117/7,117 pixels sample approximately one pixel left of their camera-history
coordinate. This matches the existing final shader's first search direction
(-1,0), radius 1. The visible source boundary is hand-shaped because stereo
cannot rescue those occluded rays; the fallback adds a spatial approximation
where valid same-eye history should have survived.

CPU arithmetic cannot certify exact per-pixel sky decisions at this boundary:
operation ordering changes float32 rounding around 1. GPU replay is required.
Sample 3 also contains ordinary depth-edge rejections, which this sky change
does not claim to solve.

## Narrow correction and independent source review

`SampleValidatedNativeWorld` is synchronized in both `DrvOpenXR/ASWProvider.cpp`
and the deployed isolated source under
`build_capture_review_source/OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp`.

- A current depth exactly equal to 1 enters clear-depth handling only when
  `abs(expectedDepth - 1) <= 4 * FLT_EPSILON` (4.76837158203125e-7).
- Historical taps must themselves have depth exactly 1. Existing player-mask,
  finite-value, UV, positive clip-W, bilinear-weight and crop-independent full
  image bounds checks remain. Grossly invalid clear-depth projections reject.
- Current depths below 1 retain the original geometric depth test and tolerance.
  This is not a widened world-depth threshold or a general clamp to [0,1].
- XY correspondence, camera motion, native-hand composition, stereo transforms,
  and spatial fallback are unchanged. No new constants or renderer information
  are invented.

Review found no blocking scope/performance regression. This adds only bounded
scalar comparisons and selection in an existing shader. It adds no rendering
pass, texture allocation, readback, synchronization, or second-eye world shading.
More accepted history can avoid subsequent fill work, but an FPS improvement
has not been measured. The existing stereo dispatches still run.

Depth 1 is a clear/unrepresented-depth sentinel, not a proven sky material ID.
Depthless UI/transparency or quantized far geometry may share it. The change
does not solve their missing surface information, nor large camera/projection
errors outside the tight bound. Exact sky history can also age animated clouds;
that is separate from falsely rejecting valid background correspondence.

## Reproducible replay evidence

`tests/artifacts/v19-sky-reject/production-hardware/gpu-metrics.json` records
the original captured shader reproducing all four recorded after-history RGBA
stages with zero mismatches on the fully recorded interior. The patched
production helper gains 315,487 / 392,374 / 407,789 / 0 clear-depth history pixels.
For all four samples: zero previously accepted pixels lost, zero changes to
previously accepted RGBA, zero non-sky RGBA changes, and zero XY-motion changes.

WARP replay also preserves the candidate's non-sky/accepted/XY invariants, but
its original shader does not reproduce hardware sky rounding exactly. Do not
present WARP or CPU original-to-capture differences as capture corruption.

Replay previews labeled `partial-final-hypothesis` insert only newly validated
same-eye clear-depth history into the recorded final frame. They are not a
complete replay of stereo/final composition and are not a native-world goal.
No quality score or claim of a perfect warp follows from these previews.

Independent diagnostic inputs and reports:

- `tests/afw_hand_trail_audit.py` and `tests/artifacts/v19-handtrail-audit.json`.
- `tests/artifacts/v19-handtrail-independent/analyze.py` and `summary.json`:
  recorded stage ownership, clear-depth counts, footprint estimates, fallback
  coordinates, and explicitly approximate CPU rejection reasons.
- `tests/artifacts/v19-sky-reject/`: numeric audit and hardware/WARP GPU replay.

## Remaining validation

The next live test must first confirm candidate activation, then compare hands
against sky while stationary and moving, including head turning. Preserve the
working native-hand motion and brightness behavior. UI duplication, parallax
history, vertical overlap seams, non-sky disocclusion and AFW+DLSS interaction
remain separate work; this change does not claim to fix them.

## Build, deployment, and next live test

The user confirmed the captured v19 run had no hand-brightness flashing, but the
offset hand-shaped background distortion remained both sides as before. This is
v19 feedback, not a live result for the following v20 deployment.

- Isolated OC Release build passed. The broad development build was not deployed.
- NativeHandsRuntime tests: 67,434 checks passed on hardware+debug and WARP+debug.
  The new clear-depth regression fails against the old captured helper and passes
  against the patched production helper. Cases include rounding in both directions,
  the exact bound and its next outside value, masked/foreground taps, invalid
  projections, and the unchanged geometric path.
- Production-source GPU replay matched original hardware capture exactly in all
  four fully recorded comparison regions and passed the invariants above.
- Isolated source `git diff --check` passed; unrelated dirty work is preserved.

With SkyrimVR closed, existing DLLs, INIs, and v19 logs were backed up and
hash-verified under `build_clean_vs/afw_backups/20260909-native-hands-v20-sky-history/`.
OC was then updated in both the game folder and Vortex staging. Verified SHA256:

- OC v20, both: `F5139ACCAB2536AAF1873C3D9A23FBFDB5B5AA298839FDCBC059A9A707685721`.
- Input v19, unchanged both: `BA73E92A75F023F8965422A90FDDA1AD17F9E67C084C1D046132F74A6D47E0CE`.
- INIs, unchanged both: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

The next fresh-process test uses only `AFWNativeHands.request`, with no HandTrail
or FinalColor image capture. AFW remains on and DLSS off. Hold hands against sky
while stationary first, then move hands/head slowly and try normal strafing and
turning. Remain in uninterrupted gameplay about three minutes, avoiding menus
until afterward so the 120-second candidate and recovery can finish. No exact
human movement timings are required. Check the background footprint and ensure
brightness/motion remain stable. Actual v20 in-game quality and performance are
not yet validated. No commits or pushes were made.

## Completed v20 visual run: 2026-09-09 evening

Report: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-85756-2457359921/performance.txt`.
The user saw the old distortion initially, then no distortion once the candidate
activated. Hands and arms looked perfect, and previously duplicated small HUD
elements also looked correct. Artifacts returned after the timed candidate ended.
This validates the reported scenes/motions, not every UI surface or parallax case.
The combined candidate includes native hands and history-first ownership as well
as the v20 clear-depth correction; this A/B does not isolate the cause of the HUD
improvement to the scalar depth test alone.

Input phase receipts match the visual transition:

- Warmup 19:50:45.719; baseline 19:50:55.728.
- Successful gameplay-bound technique attachment 19:50:55.902, errors=0.
- Candidate 19:51:03.724; Fog issued=true from 19:51:03.732.
- Recovery baseline 19:53:03.730: exactly 120.006 seconds active.
- Finished 19:53:11.728. No trial abort; the later menu opened at 19:54:01.551.

The OC log confirms `historyFirst=1`, same-eye native tuples, cross-eye body off,
and world skipping on through the candidate. The report records 9,000 candidate
frames, 52,970 original player/coverage draws, 9,000 coverage resolves, 18,000 hand
visibility resolves, and zero missing player depth/material clears, OC rejections,
or coverage failures. Conservative classifier rejections are not asserted to be
complete visibility certification. No image capture was armed for this run.

| Phase | GPU mean (ms) | GPU median (ms) | GPU p95 (ms) | GPU samples |
| --- | ---: | ---: | ---: | ---: |
| Before baseline | 9.07781 | 8.97638 | 10.197 | 290 |
| Candidate | 9.75204 | 9.71645 | 11.262 | 4,589 |
| Recovery baseline | 10.2926 | 10.2881 | 11.9949 | 297 |

CPU-observed control cadence is about 13.333 ms (75 Hz) in all three phases.
Candidate GPU time lies between the two baselines; recovery differs from the
initial baseline by 1.21479 ms. Scene/view/workload differences prevent attributing
the candidate-versus-before delta to the feature. This confirms a completed
capture-free timing trial, not a controlled performance cost or gain.

The return to baseline was intentional, not a binary rollback or rendering fault.
Before continuous use, separate the runtime lifecycle from the timed diagnostic:
Input's 120-second active phase and OC's independent 150-second/18,000-frame
`MaterialLeaseBudget` both currently bound this path. Removing only the Input
timer risks continued extra Input work after OC rejects the native lease.

Recommended next implementation is explicit opt-in AFW-only continuous mode with
an independently authorized OC handshake, startup warmup/priming, suspension and
requalification on menus/resource or mode changes, fresh native history, and
sticky handling of functional observer/thread/context faults. Leave bounded
capture replies unchanged, exclude temporal upscalers until separately integrated,
and avoid continuous benchmark queries or capture files. Preserve essential
depth/player/shadow/coverage work and full-world render skipping. This is a design
recommendation, not an implemented/deployed persistent mode. No new test marker
was armed or binary/configuration changed in response to this completed run.

Subsequent authorized continuation implemented and deployed opt-in persistent
mode; see `AFW-native-hands-v21-persistent-20260909.md`. Its live test is pending.
