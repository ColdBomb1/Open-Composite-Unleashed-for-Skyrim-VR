# AFW overnight investigation — 2026-09-05

## Status and safety boundary

The installed, user-confirmed hand fix is unchanged. No game launch, capture
arming, Vortex deployment, or ImageMagick use occurred during this investigation.
Checkpoint: `c975817` (`Improve AFW render suppression and disocclusion`).

Installed `openvr_api.dll` SHA256:
`00DF86B6E64365DEAFDC9AF23D5537C74223069E1BF8F4945A45F4BF5E32EA17`.

The current **un-deployed candidate** changes world-color reconstruction and
avoids redundant first-person mask conversion. It does not change the body-depth
or body-resolve shaders, locomotion/yaw math, DLSS history selection, reactive
mask settings, or FSR dispatch. Release build succeeded. Candidate SHA256:
`A9638D8FD58A79EA4D868F9F923C019A0DD32F2CD035E4F36A863492BC7AB870`.

Build output: `build_clean_vs/bin/Release/vrclient_x64.dll`.
Frozen copy: `build_clean_vs/afw_candidates/20260905-layered-world/openvr_api.dll`.
Do not replace either installed DLL until the user wants an in-headset test.

## What changed

1. `dx11compositor.cpp`: track the generation of the copied double-wide
   first-person depth texture. Convert it to the R8 geometry mask once per copy,
   and reuse it for the other eye. New copy, source replacement and mask
   reallocation invalidate the conversion. This removes duplicate work without
   changing mask pixels. Savings have not been measured in-game.
2. `ASWProvider.cpp`, stereo `CSColor`: resolve once per target pixel, using the
   depth winner to reconstruct a continuous source coordinate. The old pass
   repeated source/body classification and wrote the source pixel's point color
   to a rounded destination. That quantized texture motion. The new pass filters
   four source color taps within the selected depth layer, excluding identified
   first-person taps. The existing depth winner and body overlay are preserved.

The filter uses a 1% relative source-depth tolerance; if no tap meets it, it uses
the closest-depth non-body tap. This is an explicit remaining approximation,
not newly available geometric truth. A plain bilinear variant was rejected
because it improved whole-image error while making silhouette error worse.

## Trustworthy replay before tuning

Added `tests/AFWRuntimeReplay.cpp`. Unlike the legacy experiment tool, this runs
the actual embedded runtime base, world-depth, world-color, body-depth and
body-resolve shaders. It supports the exact saved shader/constant bundle or the
current provider source. The native goal is **never bound as a shader input**;
it is read only for scoring. Debug/native-oracle mode is forcibly disabled.

Replaying the two complete September 4 transition snapshots with their original
shaders reproduces captured color with RGB MAE 0 to about 0.000001/255. This is an
important check: tests of the older backward shader alone were not reproducing
the final deployed stereo/body composition.

Capture compatibility is explicit:

- `Transition-20260904-163854/motion-onset` and `motion-stop` contain exact world
  and body constants. Their old `targetBodyMvAvailable=2` meant motion active;
  it did **not** mean an exact mask exists. Replay migrates that old meaning to
  the current independent motion flag and uses the recorded MV fallback.
- September 3 captures lack stereo constants; replay reconstructs them from
  the captured transforms/FOV and labels the assumption that body motion is
  active. These are controlled comparisons, not exact runtime reconstruction.
- These captures predate the final first-person depth mask. They cannot prove
  new live hand-mask correctness. The body implementation is left unchanged,
  and body-winner color is compared bitwise in the old-data tests.
- `Capture-20260903-010109-eye1/native_target_depth.afwtex` is entirely 1.0.
  Its depth is not a valid geometry oracle. The metrics tool detects and skips
  constant-depth oracle tests. Its native color remains usable with caution.

Outputs and JSON summaries are retained under `build_clean_vs/afw_eval/`.
Names `*-point` are the old world-color pass with identical current base/body
code; `*-filtered` is rejected plain bilinear; `*-layered` is the candidate.
`*-fast` disables ownership diagnostics to better approximate runtime cost.

## Results

RGB errors are mean absolute channel error on a 0–255 scale; lower is better.
Native color is withheld from reconstruction. No capture-specific shader tuning
was used. The depth-edge ROI is a diagnostic native-depth jump dilated 3 pixels,
excluding the outer 2% of the image.

| Capture | Old point world | Candidate | Depth-edge old → candidate | Body-winner pixels changed |
| --- | ---: | ---: | ---: | ---: |
| Motion onset (exact constants) | 4.95812 | 4.45935 | 9.06823 → 8.82443 | 0 / 60,978 |
| Motion stop (exact constants) | 6.38402 | 6.09257 | 13.28775 → 12.93834 | No body overlay active |
| NPC strafe 012354 (reconstructed constants) | 7.03324 | 6.58169 | 9.88569 → 9.60154 | 0 / 96,245 |
| Strafe 010109 (reconstructed constants) | 15.72939 | 15.33341 | Invalid native depth | 0 / 109,558 |

This is roughly 2.5–10.1% lower whole-image MAE. It is an incremental improvement,
not a perfect warp. Source visibility, mixed shading and outer-FOV defects remain.

Repeating identical inputs eight times produced bit-identical candidate color.
The point writer occasionally differed by a few millionths of a channel value
on average, consistent with equal-depth source-writer ties. That tiny race is
not evidence for the large movement artifacts the user previously reported.

The synthetic moving-plane test advances a textured plane by 1/16 pixel per
step. Candidate maximum error against its analytic reference is 0.5/255, with a
largest step of 1/255. This validates continuous sampling of a smooth surface;
it does **not** establish temporal stability of real disocclusions or DLSS.

Standalone GPU timing with ownership diagnostics disabled (8 timed samples):

| Capture | Old point pass pipeline | Candidate pipeline |
| --- | ---: | ---: |
| Onset | 10.6045 ms | 9.48326 ms |
| Stop | 6.66112 ms | 6.02931 ms |

These are replay pipeline costs, **not Skyrim frame times**. The older captures
use the more expensive residual body classifier; today's exact-mask path will
have different costs. The tool also copies base depth to a stable scratch read
texture to support future metadata experiments. That identical extra copy is
included in both replay timings but is not present in the runtime candidate.
GPU clocks/cache state affect short runs. Do not promise an in-game speedup.

## Rejected or deferred shortcuts

- Plain bilinear world sampling: whole-image quality improved, depth-edge error
  worsened (onset 9.06823 → 9.72207). Replaced by depth-layer-aware filtering.
- Removing the base cross-eye gather: NPC final color was bit-identical, but
  final depth was not. The fraction of world pixels with raw-depth error >.001
  increased from 1.48% to 2.00%. Keeping it avoids a hidden temporal-upscaler
  regression despite screenshots looking identical.
- Do not reset DLSS history every frame, zero motion on all near pixels, or use
  a blanket reactive mask. Those can hide wrong correspondence by discarding
  useful history and bringing back shimmering/softness.
- Do not use native target depth, color, or motion in the reconstruction. A
  tempting offline improvement using it would not survive render suppression.

## Temporal upscaling audit: highest-value next work

### Final color, depth, motion and time must describe the same surface

The base warp writes `warpMotionOutput` and `warpedDepthOutput`. The later world
and body stereo passes replace color only. `SubmitWarpedOutput` correctly sends
the *warp-depth output*, not simply source depth, to temporal AFW upscaling.
The narrower bug risk is that **late repaired color can still carry the base
warp's different surface depth and motion**.

In the valid NPC oracle, 26.8% of body-overlay pixels have raw depth differing
from native by >.001, despite much better hand color. This is a diagnostic of
metadata inconsistency in that older capture, not proof of a current visible
DLSS regression. The onset body's depth happens to agree; it is scene-dependent.

Proposed correct-data path:

1. Select a winning surface and record its provenance (eye, source frame/time,
   visibility status, source UV and depth). Resolve color and target-view depth
   from that same surface. Keep body and world layer identities separate.
2. Generate motion to the **actual preceding input of the same upscaler eye
   history**. Transform both endpoints into that eye's coordinate systems; an
   opposite-eye game MV cannot simply be copied to the target eye.
3. Use an exact camera transform including the composed head, yaw and actor
   translation. Do not use `SetClipToClipNoLoco`'s matrix for a moving world: the
   compositor separately constructs `afwCameraC2C` with `InjectLocoIntoVP` for
   the camera MV field. Losing that distinction risks the already-fixed combined
   rotation/locomotion regression.
4. For a moving object, camera reprojection alone is insufficient. Its source
   and destination surface position/motion and valid previous visibility are
   needed. Mark truly absent previous correspondence as new visibility rather
   than assigning plausible-looking but unrelated background motion.
5. Preserve the old stable depth read when writing corrected final depth. The
   current world pass binds `m_srvWarpDepth` as input; binding that same texture
   simultaneously as a depth UAV is invalid. Use an immutable snapshot or a
   separate resolve/output layout and include its bandwidth in the cost.

### Jitter and history cadence

DLSS already has the successful continuous AFW per-eye history, authoritative-eye
output reuse, recorded source jitter and frame delta. Preserve these. However,
the final image mixes previous same-eye samples with current opposite-eye
samples, while the callback supplies one jitter phase. Audit/reproject the
samples onto one declared target jitter lattice before introducing any further
temporal adjustment. Do not infer missing jitter from a screenshot.

FSR3's callback still follows the older private ASW warp-history route, supplies
zero jitter and fixed 11.1 ms, and consumes shader warp MVs. It has not received
the DLSS AFW continuous-history treatment. The intended MV history interval
needs checking before claiming FSR parity. No FSR behavior was changed here.

A single full snapshot cannot validate an upscaler's accumulated output. The
32-frame transition atlases show output/ownership evolution but do not contain
all full-resolution inputs needed to rerun DLSS/FSR history. A proper temporal
test must warm the same per-eye history and record every native/warp input in
order, all source/target jitter phases, exact frame IDs, reset causes, final
depth/MVs, visibility/reactive flags and upscaled output.

## What would make reconstruction more exact?

In priority order, prefer acquiring correct data over another motion threshold:

1. **Already available but not kept coherent:** surface-winning depth, exact
   first-person mask, source correspondence and per-eye history/jitter metadata.
   Preserve these through final composition first.
2. **Actual renderer projection/calibration:** replace the empirically fitted
   stereo translation factor 27 with a verified unit/projection conversion,
   including any special first-person depth range. Capture actual renderer
   matrices and depth conventions alongside XR poses; compare reprojection of
   known surfaces over distance, FOV, eye and resolution, not just one NPC.
3. **Target-time visibility:** a lightweight target-eye depth/ID pass could
   identify the correct surface without full target-eye shading. This requires
   a performance study: it may retain geometry costs that render suppression
   currently saves. A stencil/material/object ID route in the standalone
   bridge is preferable to making Community Shaders mandatory.
4. **Unseen background:** retain depth-tested static background layers/multiple
   historical views, or selectively render uncovered regions. A surface hidden
   in both input eyes cannot be recovered exactly by image warping. History is
   useful only with trustworthy static identity, transforms and visibility.
5. **Dynamic/transparent layers:** skinned vertex motion, alpha coverage,
   transparency ordering and view-dependent shading require separate data or
   rendering. A single front depth and RGB sample cannot represent them exactly.

For opaque, static, visible surfaces with correct depth/projection, reconstruction
can become very close. Exact native equality for every pixel is not promised:
discrete sampling, visibility changes, view-dependent shading and hidden surfaces
make that a different problem from just improving the warp equation.

## Reproduction

From `tests`, compile with the x64 Visual Studio developer environment:

```text
cl /nologo /EHsc /O2 /std:c++17 /Fo:..\build_clean_vs\AFWRuntimeReplay.obj /Fe:..\build_clean_vs\bin\Release\afw_runtime_replay.exe AFWRuntimeReplay.cpp /link d3d11.lib d3dcompiler.lib dxgi.lib
```

From the repository root, use the absolute capture directory under
`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures`:

```text
afw_runtime_replay.exe <capture> <new-output-directory> OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp --point-world
afw_runtime_replay.exe <capture> <different-output-directory> OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp
python OpenCompositeSkyrimVR/tests/afw_quality_metrics.py <capture> <baseline-output> <candidate-output>
afw_runtime_replay.exe --synthetic-world-test OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp
```

Use the executable in `OpenCompositeSkyrimVR/build_clean_vs/bin/Release`.
Replay emits color BMP/AFWTEX, final depth/MV/ownership AFWTEX and metrics JSON.
All outputs are test artifacts, not replacement captures.

Before promoting: test the candidate in-headset with AFW only, then DLSS; check
stationary hands, both motion transitions, NPC strafing, combined locomotion/yaw,
foliage and outer FOV. Compare frame time in the same fixed scene. Current offline
evidence is sufficient for a **test candidate**, not an automatic deployment.

## Follow-up: coherent depth and camera correspondence (04:00 local)

The frozen candidate and both installed DLLs remain unchanged. These experiments
modify only replay shader text and offline audit scripts. They are **not** a
second deployed or promoted candidate.

### Depth alone: real inconsistency, but not a blanket replacement yet

Replay flag `--coherent-depth` writes the final selected world/body surface's
target-view depth at the same pixel where its color is written. Base depth is
copied to an immutable SRV before the stereo passes; corrected depth uses a
separate UAV binding. No native data is used. Color, ownership and motion remain
bit-identical to the layered candidate in all three primary captures.

| Region | Base fraction with raw-depth error >.001 | Selected-surface depth |
| --- | ---: | ---: |
| NPC strafe world | 1.4765% | 0.3920% |
| NPC strafe body overlay | 26.7868% | 5.9099% |
| Motion onset world | 0.7977% | 0.9656% |
| Motion stop world | 1.5499% | 1.6721% |

The mixed result matters: same-surface consistency does not automatically mean
the selected source sample is the surface actually visible in the native target.
Depth rounding, stereo calibration and silhouette selection still need separating.
An additional `--coherent-depth-refine` variant reconstructs source depth using
the same accepted four-tap weights as color before projecting it back to target
depth. It reduced onset depth MAE relative to the first replacement, but remained
worse than the original base depth (0.00010294 versus 0.00009085). It did not
remove the transition regressions. No depth replacement was promoted.

The refined shader's extra arithmetic changed a tiny number of world color
rounding results (1,450 onset pixels / 4,468,996; RGB MAE difference ~0.000001).
All body-winner color pixels remained bit-identical. The direct depth-only
variant is the cleaner control for metadata experiments.

### Recovering the missing camera mapping from retained, non-oracle inputs

Added `tests/afw_camera_field_fit.py` and
`tests/afw_camera_metadata_audit.py`. The fit uses **only** current opposite-eye
depth and its recorded camera motion field. It solves a normalized 3x4 projection
on one deterministic spatial grid and tests a disjoint grid. Native target color,
depth and motion never participate in fitting. This diagnoses information already
present in the field; it is not a proposal to run matrix fitting every frame.

The recovered mapping is transferred into the target eye using the captured
stereo transform, assuming unchanged headset eye extrinsics between frames. Its
camera-only motion is computed from target depth and compared to the withheld
native target camera-MV field. The main region includes interior world-winner
pixels and excludes body-overlay pixels, sky-depth and the outer 2%. A separate
fixed upper 30% region checks that results are not restricted to the NPC area.

Errors below are Euclidean distances in **render-input pixels**, not color errors:

| Capture | Opposite-eye held-out fit P95 | Base warp MV vs native camera P95 | Reconstructed camera P95 | Upper-region base → reconstructed P95 |
| --- | ---: | ---: | ---: | ---: |
| Motion onset | 0.00410 | 17.1867 | 0.01120 | 2.3373 → 0.08475 |
| Motion stop | 0.00047 | 0.06733 | 0.01239 | 0.09199 → 0.00622 |
| NPC strafe 012354 | 0.01186 | 2.12517 | 0.02519 | 0.43785 → 0.00813 |
| Older head/turn 004422 | 0.00706 | 4.16432 | 0.24764 | 2.97160 → 0.16025 |

Onset median error falls from 5.18427 to 0.00357 pixels; NPC strafe median falls
from 0.21653 to 0.00745 pixels. Reusing base depth with the reconstructed camera
also removes most onset error (P95 0.00844), isolating the camera correspondence
as a major factor rather than crediting the depth experiment for everything.
For NPC strafe, coherent depth further improves camera P95 from 0.17570 to
0.02519 pixels. The older 004422 replay uses reconstructed stereo constants and
has poor color agreement; it is an additional convention check, not a new
quality-validation capture or evidence of a perfect mapping.

**Interpretation limits:** the existing warp MV can include dynamic-object
motion, while the reference here is camera-only. This comparison must not be
reported as a complete motion-vector or DLSS quality score. The upper region
helps isolate background correspondence but is not an object-ID mask. Exact
projection/jitter metadata and the previous input's history interval remain
necessary. A forced rigid approximation to the fitted matrix actually worsens
onset held-out P95 from 0.0041 to 0.1598 pixels: do not discard the renderer's
projection/calibration terms just because an idealized rigid matrix seems simpler.

### Concrete next implementation boundary

The compositor already constructs the desired `afwCameraC2C` with the AFW
locomotion injection and uses it in `GenerateCameraMVs`. That exact matrix should
be retained with its cache generation instead of later reconstructing it from
head pose or `SetClipToClipNoLoco`. `SetClipToClipWithLoco` is separately gated by
the FSR locomotion setting and is not a substitute for this AFW-specific matrix.

Before using it to replace final metadata:

1. Record exact source/target generation IDs, current/previous renderer matrices,
   AFW camera matrix, depth convention and jitter phases, including the actual
   preceding input in the same upscaler-eye history. Do not infer the phase from
   the older capture's screenshots or one frame-time scalar.
2. Resolve color and depth from one surface/provenance record. For static world
   pixels, compute camera correspondence in the target-eye history coordinates.
3. For animated geometry, retain its independent motion and previous visibility.
   Transport its endpoints between eye spaces; do not overwrite its motion with
   camera-only motion or copy an opposite-eye UV vector without conversion.
4. Preserve the first-person mask and body layer. A body-fixed hand is not a
   static-world point, even when its controller pose is stationary. The camera
   audit intentionally excludes this layer and authorizes no change to it.
5. Test the composed metadata on a sequence through the existing continuous
   DLSS history, then separately audit FSR's history interval and jitter path.
   Include onset, stop, combined yaw/locomotion, foliage, hands and reveal edges.

This is a promising correct-information path, not another rotation-strength
adjustment. It has not yet been fed through DLSS or FSR, and the retained single
snapshots cannot establish accumulated-image stability.

Reproduce the additional experiments with:

```text
afw_runtime_replay.exe <capture> <output> OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp --coherent-depth
python -B OpenCompositeSkyrimVR/tests/afw_camera_field_fit.py <capture>
python -B OpenCompositeSkyrimVR/tests/afw_camera_metadata_audit.py <capture> <layered-output> <coherent-depth-output>
```

Set `OPENBLAS_NUM_THREADS=1` for the numerical audit. Older capture formats without
the 496-byte stereo constants are rejected explicitly. Audit output reports the
fixed-extrinsic assumption and its camera-only scope.

## Follow-up: GPU camera-metadata proof and cost (05:00 local)

Extended the standalone replay with `--camera-metadata <matrix.bin>`. The matrix
is exported from the opposite-eye-only fit **before any native oracle is loaded**.
An isolated GPU pass reconstructs camera correspondence from final depth after
world/body color composition. It writes only interior-valid world winners
(ownership bit 2, not body bit 8), leaving body-overlay and unresolved/history
regions alone. This tests shader implementation and cost, not object motion.

The pass reads final depth and ownership as SRVs only after all their UAVs have
been unbound. Its sole UAV is the motion texture. It cannot change color or depth.
The current candidate's layer filter, hand classification and body resolve remain
untouched. No runtime provider/compositor source was changed in this follow-up.

| Capture | Baseline camera-reference P95 | GPU camera-reference P95 | Isolated extra GPU pass |
| --- | ---: | ---: | ---: |
| Motion onset, 2114² | 17.18667 px | 0.01723 px | 0.3625 ms |
| Motion stop, 2114² | 0.06733 px | 0.01260 px | 0.2611 ms |
| NPC strafe 012354, 2578² | 2.12517 px | 0.03964 px | 0.4239 ms |
| Older head/turn 004422, 2578² | 4.16432 px | 0.24497 px | 0.4383 ms |

All four comparisons against the corresponding `*-coherent-depth` control:

- Color, depth and ownership are bit-identical.
- Zero body-overlay motion pixels changed; zero unresolved/history-region motion
  pixels changed. These older captures still use the residual body classifier,
  so this is not a new test of the deployed exact first-person mask.
- Eight repeated runs retain identical color. The added motion pass has one
  writer per selected destination pixel, with no scatter or interlocked writes.

The GPU writes the existing RG16F motion format. CPU/GPU differences include
floating-point computation and storage rounding; CPU double-precision estimates
must not be quoted as if they were measured GPU vectors. The audit reports both
the unquantized CPU comparison and a CPU-half-storage comparison. In the NPC
capture, GPU versus CPU-half P95 is about 0.03934 input pixels. This remains an
implementation/precision difference, not a measured visible DLSS artifact.

### Algebraic optimization tested, no speedup claim

`--camera-metadata-projective` precomposes ray reconstruction, inverse depth and
the previous camera projection into a direct homogeneous mapping of
`(u, v, rawDepth, 1)`. It avoids materializing a view-space point and its linear
depth division. It uses exactly the same inputs and assumptions, not a new fit.

Onset and NPC P95 remain 0.01723 and 0.03964 pixels, respectively. Color/depth/
ownership remain bit-identical and protected motion remains unchanged. Isolated
pass timing was 0.3574 and 0.4639 ms, versus 0.3625 and 0.4239 ms for the ordinary
form. This small, inconsistent difference does **not** support a performance
improvement claim. The simpler algebra may help future matrix integration, but
there is no reason to choose it as a demonstrated speed optimization yet.

### Why this stays an offline experiment

1. A real animated surface still needs its own previous position/visibility.
   Camera-only motion across all world winners would discard that information;
   the test explicitly does not establish dynamic-object MV correctness.
2. The runtime normally disables ownership diagnostics. These timings measure
   the additional pass after ownership already exists; they do **not** include
   the cost of enabling production ownership writes. A final implementation
   should preferably carry a small provenance/layer record or fuse metadata into
   the winning-surface resolve, then measure the complete overhead.
3. The direct depth replacement still has the mixed transition results above.
   Passing a camera-field test does not resolve the native-visibility problem.
4. Captures contain no recorded jitter phases or complete upscaler input sequence.
   The existing `SetSlotJitter` → DLSS source-jitter path is present, but neither
   base nor stereo warp constants carry the multiple source phases needed to
   audit phase alignment. No guessed jitter shift, history reset or blanket
   reactive mask was added.

Reproduction (export uses no native target input):

```text
python -B OpenCompositeSkyrimVR/tests/afw_camera_metadata_audit.py <capture> --export-target-camera <matrix.bin>
afw_runtime_replay.exe <capture> <output> OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp --coherent-depth --camera-metadata <matrix.bin>
python -B OpenCompositeSkyrimVR/tests/afw_camera_metadata_audit.py <capture> <layered-output> <output>
```

The tool rejects camera-metadata tests with `--no-diagnostics` and unsupported
flipped target textures instead of silently touching protected pixels. Results
are under `afw_eval/*-camera-metadata` and `*-camera-projective`.

Regression verification: the original onset shaders still reproduce captured
color to RGB MAE 0.000000522/255; the analytic subpixel-plane test still passes
at maximum error 0.5/255 and largest 1/16-pixel step 1/255. Replay compilation and
`git diff --check` passed. Both installed DLL hashes and the frozen candidate hash
remain the values recorded at the top of this note.

### Capture-backed next step proposed at 05:00 (completed below)

The mixed final-depth results can still be investigated without a new recording:
test a perspective-correct local inverse-depth surface reconstruction at the world
winner, rather than averaging linear depth at a rounded projection. Keep the
body path fixed, reject taps from other layers, and check all three primary
native-depth oracles and silhouette regions. This may separate depth sampling
error from genuine visibility/calibration limits. If it does not generalize,
further temporal-upscaler validation requires the exact matrices, phases and
sequence described above; do not keep tuning single screenshots indefinitely.

## Follow-up: perspective-correct world depth (06:00 local)

Tested the remaining local-surface hypothesis in the offline replay only. The
world color winner now has an optional inverse-depth tangent-plane calculation:
use its four same-layer source samples, form the perspective-correct local plane,
then intersect that plane with the destination pixel's ray transformed into the
source view. This avoids treating the rounded source texel's depth as the depth
of the destination pixel. No native target data enters this calculation.

Both variants leave the body color path unchanged and restore the original
stable body depth wherever the body resolve wins:

- `--world-plane-depth` writes the reconstructed world depth when supported,
  otherwise the original packed world-winner depth.
- `--world-plane-depth-supported` writes only supported plane intersections;
  unsupported world winners retain their base depth. Support requires all four
  in-bounds samples to satisfy the existing 1% same-layer test, a finite positive
  intersection, and agreement with the same source layer. No new threshold was
  fitted to the native target.

### Analytic test: calculation works, visibility remains separate

The 64-by-32 slanted-plane test uses a known plane and 17 horizontal subpixel
positions, spaced 1/16 pixel apart. Maximum raw-depth error fell from
`4.73238e-6` for the rounded world winner to `6.35145e-7` for the reconstructed
plane, about 7.45 times lower. The existing color/subpixel test still passes at
maximum error 0.5/255 and largest step 1/255.

### Retained captures: interiors improve, motion-onset edges still regress

The table uses the more conservative supported-only variant. Depth errors are
raw-depth MAE, not meters. Edge masks come from the native depth oracle for
scoring only; they never guide reconstruction.

| Capture | World non-edge MAE, baseline → plane | World edge MAE, baseline → plane | Edge pixels with error > 0.001 |
| --- | ---: | ---: | ---: |
| Motion onset | 2.95961e-6 → 1.19726e-6 | 7.19124e-4 → 7.49005e-4 | 6.4824% → 6.7748% |
| Motion stop | 8.94743e-6 → 2.99393e-6 | 6.24078e-4 → 6.20047e-4 | 6.6466% → 6.6347% |
| NPC strafe 012354 | 1.92993e-4 → 1.30415e-5 | 3.72988e-3 → 1.46668e-3 | 14.7307% → 7.1609% |

Writing all world-winner depth was less conservative: onset edge MAE rose to
`8.23890e-4` and its >0.001 fraction to 7.8408%; stop edge MAE also rose to
`6.46261e-4`. NPC results improved substantially, but that does not offset the
independent transition regression. Neither variant is promoted into runtime.

For both variants, all three captures retain identical ownership and motion
textures. Zero body-overlay color or depth pixels change (60,978 protected onset
pixels and 96,245 NPC pixels; the stop capture has no body-overlay winners).
Compiler arithmetic differences changed a small number of world-color pixels
by one 8-bit level, without a meaningful RGB-error change. These remain tests of
the captures' old residual body classification, not a substitute for recording
the deployed exact first-person masks.

The useful conclusion is narrower than a final-depth fix: a correct local plane
can reduce surface-interior sampling error, but it cannot establish which
surface is actually visible at a silhouette or resolve unrecorded sampling
phases. Further threshold sweeps against these snapshots would not validate
temporal stability, dynamic-object correspondence, or DLSS history behavior.

Reproduction:

```text
afw_runtime_replay.exe --synthetic-world-plane-test OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp
afw_runtime_replay.exe <capture> <output> OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp --world-plane-depth-supported
python -B OpenCompositeSkyrimVR/tests/afw_quality_metrics.py <capture> <layered-output> <output>
```

Outputs are under `afw_eval/{onset,stop,npc}-world-plane-depth` and
`afw_eval/{onset,stop,npc}-plane-supported`. The metrics tool now reports
`world_depth_edges` and `world_interior_nonedge` separately. No in-game speedup
is claimed from this metadata-only experiment.

## Overnight stopping point

The filtered-world candidate remains frozen and offline. The camera-metadata
proof and local-plane variants remain replay experiments, not deployed fixes.
The installed SkyrimVR/Vortex DLLs and the confirmed-good hand fix are preserved.

The remaining prioritized stability and visibility work now needs a new full
temporal recording: exact first-person masks, per-source frame IDs and jitter,
actual renderer camera matrices (including locomotion), source/target depth and
camera/object motion, final winning-surface provenance, and the inputs/outputs
of the temporal upscaler across motion onset, sustained motion and motion stop.
Record native comparison frames separately as scoring oracles. Single pairs and
the tiny transition atlases cannot establish absence of shimmer or history
instability. This is the recording-dependent stopping condition for the overnight
follow-up; it is not a claim that the warp is perfect or that all useful future
approaches have been exhausted.

Final verification: both synthetic tests passed after the last replay build;
`git diff --check` passed. SHA-256 checks reconfirmed both installed DLLs and the
frozen candidate match the hashes above. The overnight heartbeat was paused at
this recording-dependent stopping point. No game run, capture arming, deployment
or ImageMagick invocation was performed.
