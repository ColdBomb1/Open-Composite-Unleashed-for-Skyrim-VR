# V93 peripheral color guard and confidence transition

Status: implementation and offline validation complete; headset validation pending.
Deployment receipt, when present: `tests/artifacts/v93-peripheral-color/deployment.json`.

The user accepted V92 without new visual problems and asked to address residual
peripheral seams during locomotion. The existing V68 policy excluded only the
outer 1% of history color. Current alternate-eye gather/scatter could still use
its full color border, and history/current selection was abrupt. An edge glow
moving inward with reprojection is consistent with that policy. These captures
do not identify which game post-processing effect produced the glow.

## Change

- Exclude the outer 2% of the shorter texture dimension from BOTH reprojected
  world-color sources: history and the current alternate eye. At 2578 square,
  this is 52 pixels per side, including bilinear taps and spatial fill donors.
- Feather historical preference across the next 1% (26 pixels) where both
  sources provide depth-validated color. Normalize confidence from both source
  coordinates. A moving surface retains the existing current-color preference
  without temporal blending. Hand masks and depth-layer rejection still apply.
- Apply the same current-source exclusion in dense and queued scatter repair.
  Preserve binary coverage and the existing conservative repair queue.
- For pixels still unresolved after reconstruction, use a bounded denser donor
  search with the existing depth, hand and source-border exclusions. Peripheral
  and sky gaps can search farther into safe history. This is approximate spatial
  fill, not recovered native detail; neither source sees all newly exposed world.

The displayed field of view is not cropped. Native hands and per-eye UI retain
their full extent. The established pre-UI world capture and V92 immutable snapshot
ownership are unchanged. No new render pass, texture, native-eye rendering or
shader-compilation delay is introduced. Source-color suppression is distinct
from native scene depth coverage, which stays full size.

The policy uses previously unused native-history guide fields: mode -3,
guideFovTanUp = guard pixels, guideFovTanDown = feather pixels. The compact stereo
constant buffer uses float 40 (full-buffer guideFovTanLeft) for current color
guard. The full 512-byte CPU constant buffer ABI is unchanged. Legacy modes keep
their previous policy.

## Offline validation

Authoritative final evidence has `ready` in its name under
`tests/artifacts/v93-peripheral-color/`. Earlier `final`, `densefill` and other
trial folders are retained development evidence, not the installed candidate.

- `OCUAFWPeripheralColorTests`: 24 cases, 340,370 checks each on hardware and WARP
  debug devices. Covers both motion directions and axes, poisoned source borders,
  gradual static transitions, moving surfaces, sky, depth mismatch, source hand
  rejection, native edge hands, narrow sky donors, and dense/queued equivalence.
  The frozen V92 provider fails the new poisoned-border test, as expected.
- Existing ViewEdge, MovingHistory and CurrentWorldGather regression executables
  passed on hardware and WARP (98,817 / 38,432 / 61,446 checks per device).
- Eight real 2578-square captures replayed on hardware and WARP. All 2,525,428
  native hand pixels preserve RGB/depth/motion exactly per device. No black
  clear-depth sky pixels before or after. The eight views include four V64
  rotation captures and four V66 captures; only the last V66 sample has meaningful
  locomotion. Do not describe these as four independent locomotion tests.
- Changing the suppressed target world color does not change reconstructed world.
  The 24 existing FLOAT/UNORM debug warnings per four-frame replay are isolated
  known capture-format warnings; new warning types still fail the harness.
- A diagnostic-only provider tags unresolved pixels with alpha zero and produces
  exactly the same RGB as the production provider. In eight hardware captures,
  326 pixels remain unresolved: 325 already black in V92 and one newly unresolved
  pixel at (604,634) in V64 sample 2. V66 has no unresolved pixels. Many other RGB
  black pixels are valid dark samples, not coverage failures. See
  `ready-coverage-audit.json`; the diagnostic provider is never deployed.
- Release build succeeds. All 11 embedded shaders match runtime release
  compilation byte-for-byte (458,508 bytes) and create on hardware and WARP.

Replay RGB differences from V92 are not quality scores: no current native world
oracle was captured. Hardware and WARP outputs are not asserted byte-identical
to each other. Headset motion is still needed to judge visible seam continuity
and any increased edge stretching where both views lack coverage.

## Performance scope

Final standalone hardware replay, V90 queue in both compared paths, 24 samples
per mode per capture (ABBA ordering; all samples retained):

| V66 sample | V92 ms | V93 ms | Added ms |
| --- | ---: | ---: | ---: |
| 0 | 0.390192 | 0.421696 | 0.031504 |
| 1 | 0.387632 | 0.424182 | 0.036550 |
| 2 | 0.407004 | 0.398244 | -0.008760 |
| 3 | 0.427008 | 0.475248 | 0.048240 |

Mean of these per-capture median deltas: +0.026884 ms. This is an offline warp
kernel comparison, not an in-game total or FPS result. No new V93 native-versus-AFW
claim is made. For context only, the accepted V92 live session measured native
10.486833 ms total versus V92 8.527945 ms, a 1.958888 ms (18.68%) reduction; see
`AFW-v92-live-results-20260928.md` for drift and mixed repair execution caveats.
Do not subtract the offline delta from those separate-session live timings.

## Deployment and next test

Backend-only update with V92 rollback saved beside the artifact. V88 Input,
game/Vortex shaders, configuration and Community Shaders settings remain
hash-checked. No benchmark or capture request marker is armed: normal AFW use.

Load the outdoor scene, strafe in both directions and turn with the thumbstick
for about a minute, keeping some ground or buildings near the view edges. Also
briefly check hands, a moving NPC and a menu. Report whether the peripheral line
is gone and whether any new edge smearing, holes, sky or UI problems appear.
