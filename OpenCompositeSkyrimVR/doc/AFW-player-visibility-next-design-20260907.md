# Player visibility follow-up and native-layer design

## Decision

Continued offline work on `Temporal-20260906-185916`. The first history-player
experiment is not ready for deployment. A more selective variant removes one
moving-frame regression, but cannot recover the current pose of player surfaces
invisible to the currently rendered eye. No game files, capture settings,
runtime shaders or DLLs were changed during this follow-up. Capture remains off.

Recommend a bounded **native player-layer prototype** before further tuning of
history-preservation thresholds. Preserve AFW's world render suppression;
obtain actual target-eye player color, depth, motion and coverage. Treat HUD as
a separate layer contract, not as part of the lighting-player mask. This is a
design proposal, not implemented native-layer support or a performance claim.

## What the new measurements establish

`tests/afw_history_visibility_audit.py` categorizes pixels changed by the earlier
history experiment. Native mask/color are used only to score and label errors;
they never decide shader output.

- Frame-006: 4,404 changed pixels outside the native hand mask project outside
  the current other eye. They account for about 82% of the added exterior-band
  error. A further 1,227 outside pixels were incorrectly preserved by the
  current-player depth-agreement branch.
- Frame-007: 1,421 outside pixels are in that agreement branch. No changed
  eye-exclusive pixels are outside the native hand mask in this frame.
- No changed pixels in this fixture were preserved due to occlusion by world
  geometry. This fixture does not validate that case in a real scene.
- Frame-006's source player motion median is approximately (1.32, -0.50) pixels;
  current other-eye player motion median is (-5.86, 27.61). Frame-007's values
  are (-5.86, 27.61) and (-0.43, 69.98), respectively. These are distributions
  over different visible surfaces/frusta, **not directly interchangeable UV
  vectors or exact measurements of one tracked hand point**. They nevertheless
  show a large motion change missing from previous-frame extrapolation.

The recorded head pose barely changes while the body image changes at locomotion
onset. A hand held still by the user can still have changing rendered body/IK
geometry. Do not infer a stationary screen-space hand from joystick/head state.

### Visible-current-player ownership ablation

`--history-player-unknown-only` leaves visible current player surfaces to the
existing body pass, retaining history only when the other eye cannot observe
the hypothesized surface (outside its view or occluded). This removes the
depth-agreement branch rather than changing its tolerance.

| Frame | Baseline hand MAE | New hand MAE | Baseline exterior-band MAE | New exterior-band MAE |
| --- | ---: | ---: | ---: | ---: |
| 000 | 12.103 | 1.488 | 5.956 | 6.015 |
| 001 | 2.551 | 2.341 | 6.083 | 6.083 |
| 002 | 11.847 | 1.276 | 5.341 | 5.341 |
| 003 | 1.530 | 1.303 | 5.194 | 5.194 |
| 004 | 11.744 | 1.149 | 4.521 | 4.523 |
| 005 | 2.498 | 2.151 | 12.993 | 12.993 |
| 006 | 13.702 | 4.689 | 26.148 | 28.282 |
| 007 | 4.465 | 4.420 | 18.762 | 18.762 |

RGB scale is 0–255; exterior band is the same 24-pixel scoring ROI as the prior
audit. Frame-007's regression is removed. Frame-006 still regresses because
of eye-exclusive historical coverage. **Do not ship this as a completed fix.**

## Depth coherence: a separate real problem

Fixed the *offline* `--coherent-depth` injection so it:

1. Writes depth after either semantic or legacy body color resolution, not
   just inside the legacy bilinear branch. Rejected color gathers retain the
   previous stage's depth.
2. Supports recorded point-world scatter as well as the unshipped filtered
   world gather. Writes at the same destination and winning depth as color.
3. Uses projected target-camera depth, encoded in the existing convention.

Native reference comparison, fraction with absolute raw depth error > 0.001:

| Frame / final color owner | Earlier metadata | Matching-pass depth |
| --- | ---: | ---: |
| 000 player | 8.41% | 4.14% |
| 006 player | 95.55% | 4.49% |
| 007 player | 95.57% | 5.37% |
| 000 world | 0.94% | 1.30% |
| 006 world | 48.39% | 1.11% |
| 007 world | 31.15% | 1.19% |

The test uses the unknown-only color candidate for both sides. Color variation
is below 0.00004 RGB/255 (point-scatter ordering), and motion is bit-identical.
Thus this exposes stale metadata even where final color looks plausible. It
does **not** establish a DLSS fix: late-pass motion remains from the base warp.
Stationary world-depth error slightly worsens; forward visibility/coverage and
depth interpolation are not fully solved. Do not deploy depth-only changes as
a complete temporal-input contract.

Output: `build_clean_vs/afw_eval/semantic-composite-20260906/`, variants
`unknown_only` (all eight) and `coherent` (000, 006, 007).
`history-visibility-audit.json` includes categories, motion distributions and
depth metrics. `semantic-audit.json` contains color scoring.

Release replay builds; 64 GPU visibility-policy cases pass (both policies,
stereo directions and V flips). Existing GPU player routing and composite
fixtures pass. These fixtures do not make the failed moving capture acceptable.

## Why more accurate inputs are warranted

If a player surface was visible in the previous target eye but is outside the
current other eye, its current deformation is not observed in either available
color/depth input. Prior motion is a prediction, not a current observation.
Different new poses can produce the same available inputs in that region.
No visibility threshold can uniquely recover those arbitrary unobserved poses.

Current other-eye motion can improve correspondence where the same surface is
visible, but cannot simply be copied across eyes: both motion endpoints need
the appropriate eye, depth and time transforms. Extending nearby motion across
hidden joints/forearms would introduce another model assumption.

## Verified integration points and constraints

- `AFWBodyProbe.h::Geometry` walks live ancestry to the current player's first-
  and third-person roots. This includes the VRIK player tree without guessing
  an index-buffer identity; player scope ends in RestoreGeometry. This existing
  identity is a suitable starting point for an opt-in player-only path.
- `Main.cpp::Hook_DrawIndexedInstanced_SKSE` currently reduces eligible main
  stereo draws to one instance for the left real eye. Retaining a native player
  eye must exempt its exact draws from this reduction.
- `dx11compositor.cpp::ApplyAFWScissors` independently clips main rendering to
  the real eye. A narrowly scoped, context/sequence-checked override is also
  needed, restoring the original game's rasterizer and scissor semantics after
  each player draw. Bypassing only the SKSE instance rule is insufficient.
- Existing observations include player sleeves shaded with depth-write ZERO
  and comparison EQUAL. They require the correct current depth prepass. The
  lighting ancestry callback alone is not proven to cover that prepass.
- The current mask collector replays a replacement pixel shader to identify
  depth-matching lighting coverage. It is not a player color/alpha layer and
  does not reproduce arbitrary original discard, stencil or transparent HUD.
- `SetFPReplayPtr` is currently a no-op. Old FP replay data is not a ready-made
  supported foreground-rendering path and must not be revived by assuming its
  buffer identities/state are sufficient.

## Bounded prototype plan / acceptance gates

First establish opaque player-only rendering, with HUD separate:

1. Observe/validate player depth-prepass and lighting ownership and ordering.
   Record exact original draw arguments, current frame/eye, depth identity,
   pass family and raster state. Do not use recycled resource IDs or widen the
   whole-world skip scope. No Community Shaders changes are required in the
   intended OpenComposite/SKSE integration.
2. Define a versioned producer/consumer layer contract with per-eye current
   color, target-view depth, actual backward motion, coverage/alpha, render
   size, jitter, frame ID, color space and readiness. Missing/incomplete is not
   ReadyEmpty. Fail closed; do not publish an uncleared or stale skipped-eye
   target as a native foreground layer.
3. Render only proven player geometry in both eyes, preserving its prerequisite
   depth/material work. Choose the isolation/composite point based on observed
   render ordering: correct lighting, original PS discard, scene occlusion and
   postprocessing must survive. Merely unscissoring hands against stale world
   depth is not correct. Never use the full native oracle as the runtime layer.
4. Reconstruct world independently; exclude player/HUD contamination from its
   history and repair sources. Removing an old hand still needs valid newly
   exposed world data. Native player rendering alone does not solve background
   disocclusion or the persistent world overlap seam.
5. Composite player color/depth/motion/coverage as one owner before the chosen
   temporal-upscaler input. Separate DLSS quality verification remains required;
   raw native player pixels must not be mixed with an incompatible already-
   upscaled/jittered world grid. UI needs its intended depth/alpha/order and can
   warrant a separate post-upscale composite.
6. Verify both eye parities, first/third-person player roots, sleeves, rapid
   hand acceleration, locomotion start/stop, hand/world occlusion and menus;
   confirm unrelated draws and game D3D state are unchanged. Benchmark actual
   in-game cost with AFW world skipping still active. Do not promise that the
   extra player/prepass/material work is free.

No additional user capture is armed yet. The next live capture should validate
the selected native-layer producer, not repeat the same warp threshold test.
