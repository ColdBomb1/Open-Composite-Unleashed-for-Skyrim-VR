# AFW compositing investigation and semantic oracle capture — September 6

Follow-up: the requested run produced a valid eight-frame semantic capture.
Capture is now disabled again; DLLs are unchanged. See
[the semantic compositing audit](AFW-semantic-composite-audit-20260906.md)
for stage isolation, the offline candidate and its moving-hand regression.

## Result and decision

The user reports stable primary hands but offset ghost silhouettes, duplicated
gameplay HUD, and a vertical stereo-overlap boundary. These are not yet fixed.
The current-other-eye world color pass overwrites much of the overlap, rather
than repairing only independently validated holes. It can transport UI using
the depth of scenery underneath it. The lighting-player mask does not label
transparent compass/wrist UI, so perfect player coverage alone cannot fix this.

An offline depth-only repair experiment keeps the base same-eye color when its
depth agrees within 2% with projected other-eye depth, and otherwise allows
replacement. This is a provisional tolerance, not calibrated visibility proof;
base depth is itself reconstructed and need not represent current geometry.

Hardware D3D11 composite tests execute the embedded shaders in both stereo
directions with asymmetric frusta, a current hand, displaced old hand coverage,
different world shading, and unmasked transparent HUD:

- Blanket replacement changes 399 matching-world pixels and copies 12 HUD pixels.
- Repair preserves the matching world, clears the supported stale silhouette,
  and retains the current hand in the analytic fixture.
- When geometry changes behind the HUD, repair still copies all 12 HUD pixels.
  This expected limitation is explicitly tested, not described as a fixed HUD.

Real-capture RGB MAE against native reference (0–255):

| Capture | Baseline | Offline repair |
| --- | ---: | ---: |
| Temporal-20260905-083624 frame-000, stationary | 3.99222 | 3.57901 |
| Same sequence frame-006, moving | 9.99614 | 10.0659 |
| Capture-20260903-012354-eye0, old hand/NPC fixture | 7.03324 | 9.60257 |

For stationary frame-000, mean excess RGB discontinuity across columns 459/460
in the first 250 rows falls from 10.820 to 0.036 (native step is 0.454667).
However, the older hand/NPC capture regresses substantially. The temporal
capture also contains old invalid semantic masks, so it cannot establish
correctness of the current player route. Nine identical replays of the
candidate show no output variation; that is not a temporal-motion quality test.

**The repair experiment is NOT deployed.** Outputs remain in
`build_clean_vs/afw_eval/composite-repair-20260906/`. Run it explicitly with
`OCUAFWRuntimeReplay capture output [ASWProvider.cpp] --repair-world-test`.
`--synthetic-composite-test ASWProvider.cpp` exercises its regression fixture.
Do not combine it with `--point-world`, which rewrites the color entry point.

## Capture infrastructure deployed instead

Before this change, forced-full-native oracle frames disabled the semantic
collector together with raster skipping. The recorder could not produce a
trustworthy native goal plus the current three-view player-mask contract.

- Added optional `OCUAFWPlayerFrameControlV1`, a 16-byte sequence-tagged control
  message independent of the existing shared bridge and mask-resolve ABI.
  Native-eye bits are 0/off, 1/left, 2/right, 3/both. Publish before bridge sequence.
- Native capture/recovery frames explicitly collect both rendered eyes. Normal
  AFW collects only the real eye. A sealed frame permits both matching eye crops
  without clearing or relabeling coverage; next-frame control prevents carryover.
- Sequence mismatch uses the legacy control rather than accepting stale bits;
  unsupported size/version/eye bits are rejected. Collection-mode transitions
  log sequence, acknowledged eye bits, export connection and raster-skip state.
- Full snapshots require valid previous-same-eye, native-target and current-other
  semantic masks. Allocated textures alone cannot establish validity.
- Recorder v9 revision 3 records `playerMaskContract: lighting-player-v1` and
  explicit `upscalerExpected`. AFW-only records no stale NGX data and is capped
  at eight consecutive frames: four immediately before locomotion and four at
  its onset. Existing RAM/disk caps still apply. DLSS capture remains supported;
  unsupported DLAA/FSR modes are refused rather than mislabeled.
- Native target color remains a withheld reference, never a warp input.

Runtime warp shaders, stereo calibration, stable player route, render-skip
algorithm and DLSS algorithm are unchanged in this step. This is capture-only
infrastructure, not a visual-quality deployment or representative performance run.

Verification: Release OC/replay/SKSE builds pass; hardware semantic routing and
composite tests pass; producer tests pass on WARP and hardware, including dual
native crops, seal, single-eye return, stale control rejection, unchanged scene
color/depth and PS/OM bindings. Python capture-validator suite: 19 tests pass.
Live correctness of the new capture must still be verified after the user run.

## Deployment and capture protocol

OC built from `build_capture_review_source/OpenCompositeSkyrimVR` using
`build_capture_review`; the main tree's unrelated filtered-world/depth experiments
are not shipped. Focused infrastructure hunks are mirrored into main.

Skyrim was closed. Previous game files, separately divergent Vortex files, and
logs are saved under `build_clean_vs/afw_backups/20260906-composite-capture-v3/`.
Both game and Vortex now contain the same DLL pair and current game INI. Vortex
previously had an older OC DLL and abbreviated INI. Game settings were preserved
except `aswCaptureEnabled=false` changed to `true`.

Verified SHA256 (build, game and Vortex DLLs agree):

- openvr_api.dll: `26980D474EACF9164E210D79FFDCD3B1444B0388B9231FA41506294C01F2ECD3`
- OpenCompositeInput.dll: `29AF6ED2953A4D489712C59AE7937E014D035D943886F5AF5C7FC4655E285E95`
- opencomposite.ini: `119EB08588C4FCD10D9F8F20F9903D47636F106E6D87DAAECD515F188CE6E29B`

AFW/skip on; DLSS/DLAA/FSR/native-AA/ASW/experimental-ASW off; debug 0. No
BodyPair/BodyProbe request is armed. Capture flag starts one burst per process;
turn it off after collecting the requested run, including the Vortex copy.

User protocol: load and position promptly with hands, wrist HUD and compass
visible against textured scenery. Hold head/hands still for approximately 15
seconds, strafe for about two seconds, stop and wait about 15 seconds, then quit.
Exact timing is unnecessary: ten-second gameplay warmup plus locomotion onset
triggers the burst. Allocation or saving may hitch; eight frames do not record
the entire two-second strafe. Capture times out 60 seconds after warmup eligibility
if there is no complete burst. Repeated launches rearm while the INI flag is true.

Afterward validate the sequence, all mask flags/crops, native frame IDs and
PlayerCapture/PlayerMask logs before scoring. Replay base-only, base+world and
base+world+body with the recorded shaders to locate the ghosts in the actual
semantic capture. Use the withheld native target for evaluation only.

## Remaining design work

Depth-only decisions cannot distinguish transparent HUD from the world below it.
CommonLib's VR color-target enum includes PROJECTEDMENU, HUDMENU, FADERUI and
WORLDUI0..6; these are investigation leads, not verified full-eye HUD layers.
Correct UI reconstruction needs actual draw/source ownership, alpha, eye-specific
placement and render order (or separate native HUD compositing). An atlas alone
does not provide those. No Community Shaders modifications are required by the
current changes. No commit or push was made in this step.
