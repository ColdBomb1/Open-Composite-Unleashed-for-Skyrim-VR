# V32: prevent spatial fill from resurrecting rejected NPC edges

**Live update:** the user completed the run and reports "I think it looked much
better". V32 remains installed. All four passive samples completed and passed
the stage-preservation checks. The capture request was consumed and not rearmed.
This is accepted improvement, not exhaustive NPC quality certification.

V31 did not complete NPC quality acceptance. The user clarified that the main
artifact is duplicated NPC texture at the outer edge. It occurs with NPC motion
or player locomotion/strafing; head movement and thumbstick rotation seem fine.
The current-run screenshot and logs are preserved in
`tests/artifacts/v32-npc-history-edge/`. The logs confirm history-first native
composition and continued world skipping. Screenshot FPS is not a controlled
performance measurement.

## Reproduced defect and correction

`SampleValidatedNativeWorld` rejects previous foreground color where current
depth reveals background. V31 adds a current-eye lookup for those holes, but
some surfaces remain hidden or unavailable in the other eye. The final
`CSNativeHands` spatial fallback then uses `SampleHandFreeHistory`, which used
to exclude only historical hands. It could select the very NPC foreground that
the earlier depth check rejected, extending or duplicating the old silhouette.

The new regression reproduces this with an old red actor against blue background,
current background depth, and no usable current-other-eye background. V31 fails
with `spatial fallback resurrected an old NPC edge on current background`.

V32 filters each spatial-history tap against a conservative minimum depth for
the current world surface, transformed into the historical depth domain by the
existing current-to-previous camera matrix. Nearer historical foreground cannot
fill newly revealed background. Bilinear taps are filtered individually so a
fractional strafe lookup cannot blend rejected foreground back in. Clear sky
requires historical clear sky. Nonfinite or invalid data cannot authorize a
sample. Farther background can still provide an explicitly approximate fill.
If no compatible sample exists within the bounded search, the existing unknown
output is retained instead of declaring unrelated foreground valid.

The new restriction applies only to the history-first native world fallback.
Current hand coverage, the legacy path, successful history/current-eye samples,
UI composition and world render suppression are unchanged. No pass, resource or
full-world eye render is added. Incremental live GPU cost remains unmeasured.

This proves one duplication mechanism, not that it is the only live cause.
Depth-consistent stale animation in accepted history and stereo-fill ownership
remain candidates. The current source is not yet motion-compensated for NPC
animation in its history-first branch. Do not call this complete NPC support.

## Tests and deployment

Exact production shader tests pass 61,446 checks on hardware and WARP with the
D3D debug layer. They include the v31 current-world cases, displaced foreground,
fractional strafe, clear sky and a changed historical depth domain. Existing
hand/history/sky regressions pass 67,434 checks per backend. Curated OC Release
build passed; ASWProvider.cpp is identical in broad and curated trees.
An isolated patch and v31 provider source are preserved with the logs.

V32 was installed and hash-verified in game and Vortex with SkyrimVR closed:
`17C14C0AE186ABA42631FF0224E2E655A3AC3CC9168812E0428F97F1DE7A38F7`.
Input remains v30; INI and CS settings are unchanged. Backup:
`build_clean_vs/afw_backups/20260911-040457-npc-history-edge-v32/`.
Full receipt: `tests/artifacts/v32-npc-history-edge/deployed.json`.

## Next run: distinguish the stages

The existing `NativeParallaxAudit.request` is armed. It passively captures four
1280-square eye crops of history/current inputs and outputs after initial
reconstruction (including v31 gather), stereo fill, and final spatial/native
composition. It does not disable skipping or take Input diagnostic ownership.
Samples alternate eyes at approximately 10/12 and 35/37 seconds after the native
runtime becomes eligible; no exact human timing is needed. Heavy capture frames
are diagnostic, not a performance benchmark.

After loading, keep the NPC near the center of view. Watch a moving NPC without
walking for about 40 seconds, then strafe past for about 30 seconds and quit.
Compare the captured stages and, if necessary, replay the retained v31 shader
on the same inputs before changing more reconstruction policy. Live V32 quality
and which stage dominates the reported duplicate edge remain pending.

## Completed live run

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/ParallaxAudit-75996-2573592265/`.
Frozen logs, original crop previews, copied manifests/schedule and audit results:
`tests/artifacts/v32-live-improved/`. Samples cover eyes 0,1,0,1 at generations
2819, 2968, 4693 and 4844. All four samples completed without capture timeout.

All four have zero current native-hand tuple mismatches, zero accepted initial
world pixels overwritten by stereo fill, and zero accepted stereo pixels
overwritten by final composition. Stereo fills add 6,672 / 8,576 / 6,994 / 3,886
accepted world pixels; the final fallback adds 3,063 / 4,652 / 4,088 / 3,814.
These are whole-crop stage counts, not NPC-specific quality scores. The initial
stage includes v31's current-eye gather as well as historical sampling.

Visual inspection includes the walking guard in the early pair and the NPCs at
greater distance in the later pair. The retained target crops contain hands
over nearly flat skipped-world color; reconstructed stages restore the world.
Runtime receipts continue `historyFirst=1` and `world skipping ON`, including
through the capture interval. Later Journal receipts show `composed=1 skip=1`.
This supports retained world suppression rather than full stereo rendering as
the explanation for the improvement.

The user report provides the live perceptual improvement result. These sparse
cropped frames do not prove the absence of every duplicate edge or isolate the
old/new fallback's contribution numerically; no registered native reference or
same-input v31 replay was scored. No controlled incremental GPU cost was
measured. No further code, binary or settings changes were made after this run.
Installed OC hash still matches the v32 receipt above.
