# Terrain isolation results and menu recovery — September 10, 2026

## User report

During the active native/history-first period, hand-shaped background distortion
disappeared and parallax no longer looked scrunched. After the first menu, the
older artifacts appeared again. Menus themselves looked correct and felt fast.

## Capture and settings verification

`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/ParallaxAudit-38412-2522229609`
completed all four samples, eyes 0/1/0/1, at 10.015/12/35/37 seconds. No capture
deadline or errors. Each payload is 83,609,314 bytes, 1280-square unscaled crop of
a 2578-square eye. All samples preceded menu opening. There is no post-menu
image capture or native full-world goal.

Terrain Blending.Enabled is still 0 after the run. The entire SettingsUser.json
hash is unchanged from the prepared test:
`410767FC38D765205F211656E649ABE6913AAFAA75A50E94E4A3A59A51456E6E`.
No setting or timer turned terrain blending back on. Its activation/disabling is
separate from the native/history-first AFW startup qualification.

Recorded warp/stereo shader hashes match all four pre-isolation v22 samples:

- warp: `ed451413696e4d158dd7191edfad9aab6878a12240de1b00214d2f55d5810ef7`
- stereo: `cb5d726ebb585b9fb326024677253b7a8432b28621477d6fee2ba7f03f3f3bb0`.

Full reports and preserved OC/Input/CS logs plus the tested settings are under
`tests/artifacts/v25-terrain-blending-off/`. Both existing world-stage and
depth/camera auditors completed successfully. Native hand tuples and stage
overwrite/coverage invariants pass in all four samples.

## Same-eye history recovered without changing warp code

Denominator: captured unmasked world pixels whose four-tap historical footprint
is inside the capture. Different runs have different hand poses/coverage, so this
is not a registered per-pixel image-quality comparison.

| Sample / eye | History accepted before | History accepted with TB off | Depth-only rejects with TB off | Median depth-complement ratio |
| --- | ---: | ---: | ---: | ---: |
| 0 / 0 | 1.766% | 99.712% | 2,977 | 0.999978 |
| 1 / 1 | 2.409% | 98.190% | 25,488 | 1.000022 |
| 2 / 0 | 3.601% | 99.590% | 838 | 0.999997 |
| 3 / 1 | 2.220% | 99.841% | 703 | 1.000000 |

Previously 1.35–1.40 million comparable pixels per sample failed history depth
agreement. That systematic failure disappears in this isolation test. The
previous near-1.625 depth relationship becomes approximately 1. Together with
the installed OFFSET_DEPTH shader and its independent +5 prediction, this
strongly identifies retained intermediate terrain-blending depth as the main
cause in the tested scene. It is not a new global depth-conversion solution or
proof that all view-dependent/parallax/UI cases are solved.

## The return to baseline was menu-triggered, not timed expiry

Chronology from Input and OC logs (local time):

- 13:51:37.138: initial warmup.
- 13:51:47.147: priming.
- 13:51:55.147: active, diagnosticOwns=false. Native COMPOSITED receipts and
  world-render skipping persist afterward, including beyond capture completion.
- 13:55:16.664: first Journal Menu opens.
- 13:55:16.671: eligible=0, active=0, rasterSkip=0.
- 13:55:26.182: Journal closes.
- 13:55:26.244: old AFW rasterSkip=1 resumes, native path still in warmup.
- 13:55:36.242: priming.
- 13:55:44.231: active again (18 seconds after restart).
- 13:55:44.716: Journal opens again, 0.485 seconds after activation.
- Further short menu closes/openings repeatedly restart qualification; the
  remaining intervals are shorter than 18 seconds before the next menu/quit.

`AFWNativeRuntimeLifecycle.h` retains the experimental 10-second warmup plus
8-second priming after every loss of eligibility. `AFWNativeMaterialTrial.h`
releases native resources on generation changes/inactive transitions. Meanwhile
the ordinary AFW path can resume world skipping after its much shorter recovery.
Thus there is a real degraded-policy interval: AFW is running, but the validated
native/history-first path is not. No runtime-fault or timed trial expiry is shown.
The logs explain the reported sequence; there are no post-menu captured pixels
with which to independently score its visual change.

Menu appearance and perceived FPS are valid observations, but do not certify
AFW render savings inside the Journal: explicit control has rasterSkip=0 while
it is open, and the native-output menu gate is still present. Paused scene cost
can differ from gameplay; no counterfactual menu performance timing was captured.
Do not claim performance-preserving AFW menu support is complete.

## Implementation priorities

1. **Correct terrain source, not a blanket compensation.** Integrate a
   current-generation, resource/grid/projection-qualified unbiased terrain-depth
   source with final depth in the existing extraction. Prefer the already
   rendered clean terrain buffer, keeping terrain blending on and ordinary
   second-eye world shading suppressed. Preserve hands, other geometry, and
   later depth writers; do not substitute the entire prepass for final depth.
   Validate producer lifetime/coverage and incremental bandwidth/GPU cost.
2. **Separate startup from recovery.** A menu invalidates cached frame/layer
   contents, but should not automatically impose experimental wall-clock delays
   on an already initialized renderer. Require fresh frame-domain/producer
   completion and both-eye tuples rather than merely shortening timers. Preserve
   immediate revocation, fault handling and context/resource-change safety.
   Avoid routing through the legacy distorted warp while the better path waits;
   any transitional full-native fallback must be bounded, not a menu-long loss
   of the intended AFW savings.
3. **Menu performance remains separate work.** Correctly owned pre-UI world and
   current same-eye UI composition is still needed before removing menu gates.
   Do not simply enable world skipping on the present final UI composite.

No production source, DLL, INI, CS setting, or capture marker changed in this
analysis turn. Terrain Blending remains disabled to preserve the tested state
pending the proper integration; this intentionally defers the earlier planned
post-diagnostic restoration. Restore only its Enabled field to 1 when deploying
the integration/control test, preserving any other CS settings. No further
capture is needed just to re-establish this menu timing or depth mismatch.
