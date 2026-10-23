# V103: compact source allocation and offline reconstruction work

The next live test changes the source allocation. It does not deploy a new warp
or claim an end-to-end speed increase. Deployment is complete only when
`tests/artifacts/v103-reconstruction-quality/deployment.json` exists and its
installed hashes match. The rollback is accepted V93 backend, V88 Input in game
and Vortex, and the exact prior INI including its DLSS preference.

## Remove unused source padding without reducing coverage

The V96-V102 source reserves 150% of display width and 108% of height before
fitting the headset views. V103 first uses valid latched runtime views, or one
early view-space query when a valid runtime time exists. It plans the common
alternating-eye allocation from those projections. It retains:

- The original 5/27 metre minimum depth (0.185185 m).
- The original angular pixel density and native display FOV.
- The two-percent color exclusion and bilinear footprint.
- Equal allocations for both eyes, integer display crops and app-scale handling.

Four extra pixels per side absorb small differences between the early query
and the first game projection. The latter still runs the existing full `Fit`
coverage check. If early valid views are unavailable, the old conservative
reservation is used for that process; it is never resized after allocation.
No cached headset profile or fixed startup delay is introduced. View queries
run outside the canvas mutex. All changes are gated by `afwSourceCanvasTest`.

For the existing headset fixture at 2492 square display recommendation, source
storage changes from 3738x2692 to 3508x2619: 8.70% fewer source pixels. At 3560,
5340x3845 becomes 5006x3736: 8.91% fewer. These are source-area calculations, not
GPU-time reductions. Actual runtime dimensions and whether compact allocation
was selected will be recorded. Existing native-pair captures cannot verify new
startup allocation or postprocessing at the new source boundary.

`OCUAFWFinishedEyeFrustumTests` passes 207,511 checks, including independent near
and distant rays, asymmetric/canted projections, several IPDs, half-size and
app-scaled targets, exact crop mapping and the previous 3830x2758 crash case.
The source recorder passes 89,592 hardware/WARP checks with no D3D warnings.
The Release backend builds and reuses all eleven cached production shaders.

## Reconstruction work completed using V102 data

All evidence below is in `tests/artifacts/v103-reconstruction-quality/`; none of
these reconstruction changes is installed by the V103 capture deployment.

The optional player repair uses the retained geometry's depth to find a nearby
known color on a continuous player surface. It tests the entire path, does not
change depth or silhouette, and labels estimated color with alpha 64. Estimates
never become donors. Search is limited to sixteen steps per axis (diagonals can
reach 22.6 pixels). It remains an approximation across unknown material detail.

On the actual reconstructed world/player composite, native-player unknowns fall
from 12,335 to 893. Of 11,442 estimated player pixels, 11,430 match reference
depth within the report's tolerance and 300 differ by over 30 in at least one
RGB channel. Six estimated pixels lie outside the native player mask because
retained shape and native rasterization are not exact. Existing known color
and all player depth remain unchanged. This is not headset quality acceptance.

`OCUAFWGeometryGapRepairTests` passes 19,123 checks on each device: finger gaps,
unrelated depth, NaNs, black donors, estimates excluded as donors, finite search,
offset crops, world occlusion, unchanged known pixels and no world inpainting.
Actual captured-stream replay passes hardware/WARP with no D3D warnings.
All sixteen poisoned-input outputs remain byte-identical; original meshes,
shaders and bones are withheld and native target inputs are unavailable.
Hardware/WARP composite coverage is identical in these four cases; common-color
MAE is below 0.0044/255. See `player-only-report`, `player-verification`, and
`player-composite-device-comparison.json`.

Three world experiments were not promoted:

- Opposite-pair spatial filling recovered 70,194 matching-depth world pixels but
  114,726 wrong-depth pixels. Its active shader code was removed; the proposal is
  preserved in `rejected-world-fill` and `repair-report-r1`.
- A current-pixel footprint fallback added 14,197 matching-depth pixels and
  23,638 wrong-depth pixels; it also damaged 22,282 previously correct pixels.
  `current-footprint-shaders` is a rejected artifact, not the active fixture.
- A third-frame history recovered 94,635 matching-depth pixels and 19,805
  wrong-depth pixels while preserving newest known samples. It still leaves
  258,792 unknown world pixels. The CPU merge uses only reconstructed inputs,
  labels older pixels alpha 96, and applies no elapsed-age gate. Captured ages
  are 66.7 and 146.7 ms. It is diagnostic evidence, not a runtime cache policy.

The active world shader retains strict current-real history visibility and its
two-percent border exclusion. Source-only world disocclusion remains unresolved.
The diagnostic player shader reports rejection reasons; compiling its alternate
branch slightly changes floating-point classifications, so its absolute counts
must not replace the normal shader's coverage scores.

`benchmark-source` measures the existing world replay on resident GPU textures:
current-only versus current plus history camera motion/reprojection/resolve.
Those paths produce different outputs. Recorded full-path medians are roughly
0.99-1.24 ms at 2554 square output, excluding source rendering, hand geometry,
ownership, capture, UI, copies and submission. Phase timings show clock/order
variation, so these are rough component-cost observations only. The helper's
`savedMs` is not an optimization or game-frame saving. No native/V93/new runtime
performance comparison exists for this architecture yet.

## Headset test and follow-up

Use `tests/deploy_afw_v103.ps1`; it verifies accepted baseline hashes and rollback
copies, exact previously validated V102 Input/config, new tests and the actual
production config parser before installing. Both capture markers select the
same two four-frame windows, approximately 8 and 22 seconds after gameplay is
eligible. No new shader cache reset is requested.

Launch normally and load the usual outdoor save. Keep hands/weapon visible and
stay in place for about 15 seconds, then move hands and strafe/turn for another
20-25 seconds. Quit normally. Native imagery and no phase switch are expected.
Report any changed view size, clipping, missing hand/weapon parts or crash.
This is allocation/coverage validation; capture timings are not representative.

After the run, preserve logs and captures before restoring via
`tests/restore_afw_after_v103.ps1`. Require the V103 compact reservation log and
`sourceCanvasCompact=true` metadata before calling the new allocator exercised.
Audit source and geometry joins, then replay the existing world/player chain
against CPU-only native references. Do not deploy rejected world fills or the
unbounded older-history merge. Finish world/player/UI integration and live
single-eye ownership before claiming the full pipeline. Compare settled native,
V93 and new AFW at equal displayed resolution, including every new cost.
