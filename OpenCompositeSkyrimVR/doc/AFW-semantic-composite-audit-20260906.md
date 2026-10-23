# AFW semantic capture: world overwrite and player visibility

Follow-up: [September 7 visibility, metadata and native-layer design](AFW-player-visibility-next-design-20260907.md).

## Status

The requested capture succeeded. A compositor ordering/visibility bug is now
reproduced with valid semantic masks. An offline candidate substantially reduces
missing hand interiors, but regresses the moving hand-edge band. **Do not deploy
this candidate.** Ghost hands, duplicated gameplay HUD and the overlap seam are
not declared fixed. No runtime shaders or DLLs were changed in this step.

## Validated recording

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/Temporal-20260906-185916`.
Recorder v9 revision 3, eight consecutive 2578-square frames, generations
948–955, alternating output eyes 1/0. Four frames precede locomotion and four
start at its onset. All three input/reference roles have valid color, depth,
motion vectors, camera vectors and lighting-player masks. Previous-same-eye
generation is target generation minus one. Native target is freshly rendered
and withheld from all synthesis shader bindings. No upscaler data is expected.

`afw_validate_temporal_capture.py` passes. Logs show explicit both-eye native
collection during capture and a return to single-real-eye raster skipping
after capture completes. Capture was disabled in both game and Vortex INIs.
Both now hash `597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`.
The deployed DLL hashes remain those recorded in the capture-setup document.

Baseline replay using the recorded shaders matches recorded runtime color with
RGB MAE at most approximately 0.000166 on a 0–255 scale. Tiny point-scatter
variation is not evidence of stability over time. The forced-native recording
has roughly 53 ms source-to-target intervals and is not a performance sample
of normal AFW operation. Wrist bars/compass are not clearly visible here; this
recording cannot establish live HUD correctness.

## Stage isolation

For frame-000, mean absolute RGB error inside the native semantic player mask:

| Stage | Error, 0–255 |
| --- | ---: |
| Base temporal warp (world/body scatter disabled) | 1.297 |
| Base plus world replacement | 30.801 |
| Baseline including final body reconstruction | 12.103 |
| Offline history-player visibility experiment | 1.467 |

The base warp has an almost intact stationary right hand/forearm. The world
pass replaces part of it with background. The final body pass restores only
part of the damage: some target-eye player surface is outside the current
other eye's FOV. The recorded masks visibly track the hands/sleeves, so a
uniform mask offset does not explain this particular failure.

This is not simply other-eye *hand color* leaking through the world mask.
Excluding player samples at the source does not prevent background samples
from overwriting valid player color at the destination. Nor can current-other
body reconstruction recover surfaces it cannot see.

The final body's ownership bit covers only that late pass, not all valid
player color retained from the base. `body_missing` in the audit therefore
means native player pixels not covered by the late body pass, **not** a count
of missing pixels in the final image.

## Offline experiment and rejection criteria

`tests/AFWHistoryPlayerExperiment.h` instruments the selected base history
sample and semantic ownership. World replacement is rejected only when a
candidate would overwrite that player sample and the current other eye either
supports it or cannot observe it. Projection uses the inverse rigid stereo
pose, asymmetric frusta and source texture flips. Current-other depth and
player mask provide visibility evidence. Native target supplies scoring ROIs
only, never reconstruction inputs.

The 2% nearer-world and 5% correspondence tolerances are provisional. The base
depth is not proven to be current target-camera geometry. Preserving unknown
history is useful for eye-exclusive stationary hands but risks stale moving
silhouettes. This experiment does not repair color/depth/MV coherence or
alpha coverage and does not solve transparent HUD provenance.

Mean absolute RGB error, 0–255. Exterior band is a 24-pixel square dilation
of the native player mask, excluding the player mask itself:

| Frame | Eye | Baseline hand | Test hand | Baseline exterior band | Test exterior band |
| --- | ---: | ---: | ---: | ---: | ---: |
| 000 | 1 | 12.103 | 1.467 | 5.956 | 6.023 |
| 001 | 0 | 2.551 | 2.323 | 6.083 | 6.103 |
| 002 | 1 | 11.847 | 1.263 | 5.341 | 5.346 |
| 003 | 0 | 1.530 | 1.292 | 5.194 | 5.195 |
| 004 | 1 | 11.744 | 1.141 | 4.521 | 4.524 |
| 005 | 0 | 2.498 | 2.112 | 12.993 | 13.051 |
| 006 | 1 | 13.702 | 4.609 | 26.148 | 28.743 |
| 007 | 0 | 4.465 | 4.413 | 18.762 | 19.628 |

Hand interiors improve, but frame-006/007 edge bands regress. Frame-007 total
error also rises slightly (8.489 to 8.504). Thus it fails the moving-hand
acceptance criterion even though the stationary comparison looks much better.
Combining it with the earlier depth-only world-repair experiment is worse in
frame-005 (total error 7.030 baseline to 9.609 combined) and frame-006
(14.557 to 15.155). Blanket same-depth preservation is also not ready to ship.

## Reproduction and verification

Build `OCUAFWRuntimeReplay` in `build_clean_vs`, Release. For each frame, run
the replay with no provider argument so it uses the recorded shaders:

```text
OCUAFWRuntimeReplay <capture/frame-000> <output/baseline>
OCUAFWRuntimeReplay <capture/frame-000> <output/base> --no-world-scatter --no-body-resolve
OCUAFWRuntimeReplay <capture/frame-000> <output/world> --no-body-resolve
OCUAFWRuntimeReplay <capture/frame-000> <output/validate_player> --validate-history-player-test
```

Results and diagnostic images:
`build_clean_vs/afw_eval/semantic-composite-20260906/`.
`tests/afw_semantic_composite_audit.py <capture-root> <replay-root>` regenerates
mask overlays, stage contact sheets, native/baseline/test crops and
`semantic-audit.json`. Source capture files are not modified.

Release replay builds. Hardware D3D11 semantic player-routing and composite
regression fixtures pass. New history-player fixture passes 32 cases covering
both stereo directions and V flips, asymmetric FOV, supported/removed/occluded
player surfaces, eye-exclusive coverage, closer world and absent mask evidence.
These synthetic passes do not override the real moving-frame regression.

## Next implementation work

Use current visibility and temporal correspondence jointly: preserve valid
same-eye player samples, replace them where current geometry supports a new
surface, and explicitly identify unresolved coverage instead of treating
unknown history as known-good. Update color and its depth/motion/provenance
together when ownership changes. Keep native target strictly scoring-only.

For HUD, investigate an actual isolated native layer or verified draw coverage,
alpha and eye-specific placement. The lighting-player mask does not supply
that information. Current capture is sufficient for further hand work; do not
request a repeat merely to retune the same unvalidated depth thresholds.

An alternative worth investigating is retaining native player/HUD draws in
both eyes while skipping only world rendering. This needs verified render
ordering, depth, alpha and postprocessing integration; it is not implemented
and must not be emulated by feeding the full native goal to the warp.
