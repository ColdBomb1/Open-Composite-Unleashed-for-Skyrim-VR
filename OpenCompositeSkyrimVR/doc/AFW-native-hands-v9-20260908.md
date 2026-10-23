# AFW native hands v9: visible, AFW-only trial

## v8 result

Capture `NativeMaterial-114888-2336337031` completed both parities, totaling
328,239,120 bytes. The four cropped coverage counts were 155781, 159442,
159809 and 163598. The retained-eye coverage exactly matched nonzero MRT3/MRT6
pixels in these samples. No covered pixel changed depth between the pre-SSS
boundary and submission beyond two D24 steps. The overlay aligns with the
captured forearms; the crop does not establish coverage for all lifted fingers.

10782 original player draws and 10782 private coverage draws, 1795 shadow draws,
zero coverage failures. The benchmark included 3600 player/coverage draws and
600 resolves. GPU means: baseline 10.4165 ms, candidate 10.5922 ms, recovery
10.2042 ms. Approximately +0.18 to +0.39 ms for the whole retained-depth,
shadow, player and original-PS coverage path, not isolated mask cost. Scene
variation limits that comparison; v9 composition cost is not measured yet.

Audit outputs: `build_clean_vs/afw_native_material_v8_20260908/`.

## Visible route

This is deliberately a separate post-Submit contract, NOT a claim that the
pre-temporal `AFWNativeLayerContract.h` is ready for DLSS. It requires an
unflipped 1:1 color/depth grid, current sequence/domain/eye identity, native
motion data and no OC temporal upscaler. Unsupported inputs use the old route.

1. Retain the v8 original opaque player materials/shadow/depth work, while
   continuing to skip the omitted eye's world-color rendering.
2. Resolve original pixel-shader write coverage at the validated material
   boundary and privately snapshot depth there.
3. At each eye's Submit, accept only covered pixels whose depth still agrees.
   A private deferred command list preserves caller GPU state. Cache the mask
   with the same eye's existing current color/depth/motion cache.
4. Exclude original hand texels from the historical world's bilinear footprint
   and from the current other-eye world reprojection. Disable the two cross-eye
   body passes when the exact native route is available.
5. After world reprojection, copy current target-eye hand color/depth/motion at
   the SAME pixel. No hand splat, filtering, mask dilation or stereo remapping.

If no usable view saw background exposed by a hand, exact recovery is impossible
from those samples. A bounded hand-free spatial search fills unknown pixels
after current-world coverage; it is explicitly approximate. This may still
show disocclusion artifacts and is not a certification of world-fill quality.

Costs: one original-depth snapshot and one full-eye visibility resolve per
Submit, plus one composition pass replacing the two cross-eye body passes.
The visibility resources add 5 bytes/full-SBS-pixel (~66.46 MB at 2578 square),
in addition to v8's 5 bytes/pixel coverage resources; combined cap 256 MiB.
No additional world-color render, large readback, Flush or GPU wait. The
existing asynchronous GPU timer measures the complete trial path.

Limitations: alpha/HUD can alter final color without changing depth; no HUD
coverage or temporal-upscaler motion-endpoint contract is established here.
The observed material boundary is presently the existing SSS shader dispatch;
this build does not change Community Shaders, but a configuration without that
observed boundary cannot activate the new route. General non-CS boundary
discovery is still required. No-player-draw frames also fall back rather than
claiming a certified empty native layer. UI ghosts and outer-eye seams are
separate remaining issues, not promised fixed by v9.

## Verification before deployment

- NativeMaterial/coverage/visibility: 143356 checks on hardware and WARP with
  D3D debug validation, including final-depth occlusion, NaN, stale sequence,
  wrong eye rect and exact ranged-CB state restoration.
- NativeSceneDepth/schedule: 21530 checks on both debug devices, including
  original depth pixels and the bounded 146-second visible schedule.
- Exact embedded runtime hand shaders: 4004 pixel checks on hardware and WARP;
  both eye layouts, stationary/fractional sampling, old-hand exclusion, exact
  native color/depth/MV tuples and non-multiple-of-eight dimensions. Isolated
  deployment source also passed on hardware. Synthetic fixtures are not a
  withheld native gameplay reference and do not validate full stereo fill.
- 44 Python audit tests pass. Input and isolated OC Release builds succeed.

## User trial

`AFWNativeHands.request` is consumed once per process. AFW on, DLSS/DLAA/FSR off.
From eligible loaded gameplay: 10s warmup, 8s baseline, 120s visible native
candidate, 8s recovery, then finished (146s total). Retained-material authorization
also has an independent 150s/18000-frame upper bound starting at first acceptance.
It never authorizes full world-color rendering or full-native oracle frames.

Wait about 20 seconds after loading, then inspect hands while stationary,
moving the controllers, strafing and starting/stopping. No exact timing needed.
Stay in gameplay for roughly three minutes before quitting so the small
performance report is written. No large capture is armed; no capture hitch is
expected. Check Input's performance report and OC's `AFW NativeHands v9: Submit`
and `COMPOSITED` receipts before judging effectiveness. A native-ready mask
alone is not evidence that the visible compositor ran.

Success criterion for this test: current hands remain intact and stable without
the old side silhouettes, and total AFW cost remains acceptable. Do not call
all AFW disocclusion or DLSS interaction finished based on that outcome.

## Deployment receipt

Input build/game/Vortex SHA256:
`F1DED6E5603206FD19DA60D725E0B2B338D4FB2E9DC50E9E468F8D4272D9AEB7`.
Isolated OC build/game/Vortex SHA256:
`5D22F907DC8F0F64B3D5289AF3E628E53E4E39A45C372072FAEC0F5AFB278A8F`.
Game and Vortex INIs unchanged, SHA256:
`CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.
The previous v8 binaries, both INIs, Input log and performance report are
backed up under `build_clean_vs/afw_backups/20260908-native-hands-v9-visible/`.
Skyrim was closed. Both destination hashes verified against build binaries.
Only `AFWNativeHands.request` armed. No Community Shaders edits, unrelated
configuration edits, capture deletions, staging, commit or push.
