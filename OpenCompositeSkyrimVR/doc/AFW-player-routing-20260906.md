# AFW semantic player routing v2 — September 6

Follow-up: [composite investigation and corrected oracle recorder](AFW-composite-capture-20260906.md)
supersedes the capture limitation below. The warp itself remains this v2 baseline.

## Evidence and scope

After semantic mask runtime v1, the user still saw an offset ghost hand while
stationary and moving. The sampled live log showed accepted masks for both
native-eye parities (Ready, 18 strict + 6 prepassed draws, no failure flags).
That established publication, not correctness of final warp placement.

Inspection of the deployed shader found several remaining conflicts:

- The base warp did not bind semantic masks. Its player motion choice and
  displaced-player rejection still depended on depth/MV heuristics.
- A rejected displaced hand could still be selected by the fallback lerp with
  confidence 1.
- The world gather could select current-other-eye player texels.
- Semantic body reconstruction was gated by locomotion/stick turning, ignoring
  hand-only animation at rest.
- The body projector dilated the semantic mask, but used each newly included
  **background** pixel's depth. The final bilinear color sample was also
  unrestricted. Correct source coverage did not imply correct layer routing.

These are independently testable defects, not proof that every observed live
ghost was caused by them. No mask offset or stereo-scale adjustment was made.

## Changes deployed

- Base warp binds previous-same-eye/current-other-eye masks at t8/t9 with
  explicit validity flags. Confirmed player pixels use raw same-eye game MVs,
  including during locomotion and yaw, rather than cross-eye/world guidance.
- A world-motion lookup that lands on displaced player history cannot survive
  rejection via a confidence-1 fallback. This change is semantic-mask-only.
- Current-other-eye player source texels are excluded from the base world gather.
- Semantic source ownership is independent of joystick state. Current body
  reconstruction runs at rest as well as during locomotion when a mask is valid.
- Only actual labeled source pixels seed body depth projection; no semantic
  dilation that carries background depth. Existing between-sample crack joining
  is unchanged. Final body bilinear color weights reject non-player taps and
  renormalize the remaining weights; zero support leaves the prior output.
- Legacy MV fallback, fitted stereo scale 27, world projection/color pass,
  render skipping and DLSS code are unchanged. The already-existing world near
  guards are bypassed when semantic current-body reconstruction is active, as
  they previously were during locomotion. This is now also true while idle.
- Sampled `AFW PlayerRoute v2` logs report generation, output eye, history/current
  mask availability, body-resolve activation, locomotion and turn state.

WarpConstants is now 512 bytes, retaining the original 496-byte prefix; the
appended float flags and padding are captured automatically with the constants.
The replay/validator accept both sizes. Old captures with explicit unverified
depth-derived masks are refused when testing the new shader, rather than being
silently relabeled as validated semantic data. Old no-mask captures still replay.

## Verification

`OCUAFWRuntimeReplay --synthetic-player-test <ASWProvider.cpp>` executes the
actual embedded shaders on hardware D3D11, with analytically known source mask,
depth, color and stereo projection. No native target is bound or used as input.

- Both stereo directions, asymmetric frusta, reversed-V and normal source,
  joystick-idle/active inputs and valid-empty masks pass.
- Semantic body coverage: zero extra/missing projected pixels; no background
  color contamination in covered pixels for the synthetic rectangular surface.
- World pass: zero player-color leaks. Base gather with every current source
  texel marked player produces the same output as disabling that gather.
- Base history test: raw hand motion retained despite differing world/guide
  motion, and a displaced hand sampled by world motion is rejected.
- Installed pre-change shader fails these tests. On the nonempty moving stereo
  fixture it adds 36 projected pixels outside true body coverage and contaminates
  16 true-body color pixels; at rest it does not reconstruct the current body.
- Both isolated/deployed and main-tree shaders pass the new tests. Main tree's
  unrelated filtered-world experiment is still **not deployed**.
- Release OC and replay builds pass. Capture-validator suite: 15 tests pass,
  including old/new constant layouts and invalid new flags.
- Replayed `Capture-20260903-012354-eye0` with baseline and candidate: RGB MAE
  between outputs `0.000010883602` on 0–255 values; output depth and MVs are
  byte-identical. This is within the preexisting point-scatter repeat variation.
  Both give native-reference MAE 7.03324. Stereo constants for this older capture
  are reconstructed; this checks unchanged fallback behavior, not new semantic
  hand quality. GPU timings from single short runs are not a performance verdict.

## Deployment and next test

Built from `build_capture_review_source/OpenCompositeSkyrimVR`, not the main
tree. Mirrored only these focused hunks into main. Skyrim was closed. The old
OC source/header, installed DLLs, INI and logs were preserved in
`build_clean_vs/afw_backups/20260906-semantic-routing-baseline/`.

Installed SHA256:

- openvr_api.dll:
  `372EBA5865F681FA209B45008590D681B6C1C5B382F86EAE66B4AAC660F7F230`
- unchanged OpenCompositeInput.dll:
  `5B439B2A42CC58E6A7F1C4B1F0BD0FE8861BF4E23051FF38CC3A16103B8CC4F3`
- unchanged opencomposite.ini:
  `597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`

AFW-only, DLSS/DLAA/FSR/ASW off, capture off; no request armed. Normal untimed
test: move hands while stationary, begin/end strafing, pass an NPC/tree, lower
and raise hands. Check both parities, hand ghosts/holes, scenery wobble and cost.
On completion inspect PlayerMask v1 and PlayerRoute v2 logs before attributing
the visual result. No commit/push was made in this step.

Remaining limits: no new full native-goal capture with semantic masks yet.
Forced-full-native capture currently disables the runtime collector; it must be
explicitly addressed before another oracle recording. Source material/alpha/
stencil completeness, body depth visibility, stale history where the other eye
cannot see the background, overlap seam, point-world scatter ties and final
color/depth/MV consistency remain open. This is not a perfect warp, a proven
live screenshot fix, or a DLSS interaction fix.
