# Native hands v10: same-eye world history first

## Why this test

User clarified the remaining side silhouettes are hand-shaped **distorted
background**, not duplicate hand-colored images. They are present with the
head, player and controllers stationary, with an opposite-side patch per eye.
Native hands themselves were stable except for a reported head-turn symptom.
Do not conflate the persistent background patches with locomotion strength.

The v9 run `NativeMaterial-144668-2341485359` really used native composition:
8954 candidate frames, 8954 snapshots, 17908 visibility resolves, 53913 original
player and coverage draws each, zero coverage failures/missing depth/clear/OC
rejections. OC's current log is `Documents/My Games/Skyrim VR/SKSE/OCUnleashedSKSE.log`,
NOT the stale AppData OpenComposite log. Candidate 11:39:42–11:41:42, then recovery.

GPU means: baseline 10.429 ms, candidate 11.756 ms, recovery 10.703 ms. This
is +1.05–1.33 ms for the whole candidate with different user movement, NOT an
isolated hand cost. Final private-byte fields are zero after resources release;
they are not a peak-memory measurement. v9 has no native-goal image capture.

## Confirmed code/test issue

v9's other-eye world pass overwrote all covered world pixels, including valid
same-eye history. Its masked hand therefore left a patch of historical color
surrounded by cross-eye color. In addition, the history path could treat an
unwarped same-ray fallback as valid during head motion. A new textured fixture
executing BOTH actual world scatter passes failed on v9 with:
`opposite eye overwrote valid same-eye textured history`.

This establishes a source-priority defect, not proof that it explains every
remaining gameplay artifact, including the UI and outer-eye seam.

## Scoped implementation

Only the visible native-hands route, with no temporal upscaler, uses the new
world path. The exact native hand tuple copy from v9 is unchanged.

- Read existing retained current target-eye scene depth, and map the target
  surface to previous same-eye coordinates with the already available RSS
  current-to-previous camera matrix, including locomotion and stick/head turn.
- Require adjacent cache generations, matching previous/current VP endpoints,
  finite matrix metadata and unflipped 1:1 native input. Otherwise keep v9's
  fallback and log `historyFirst=0`; do not pretend a stale matrix is current.
- Gather four previous-same-eye color taps, rejecting hand-covered, out-of-bounds,
  nonfinite or depth-inconsistent taps. Standard-Z tolerance is two D24 steps
  plus approximately 1% relative view depth. At least half the bilinear footprint
  must survive. Unknown is internal alpha zero, accepted history alpha one.
- The existing stereo **depth** pass reads that ownership. It only assigns
  winners in unknown pixels. It does not write color concurrently, so the
  ownership decision cannot race a color writer. The following color pass cannot
  overwrite protected history because its atomic depth remains UINT_MAX there.
- Reuse the existing final native-hand composition; spatial fallback remains
  only for holes neither usable view supplies. No extra texture, pass, full
  world-color render, GPU readback or wait is added. The native route bypasses
  the old expensive local stereo gather in CSMain.

Camera/depth correspondence is appropriate for static opaque world geometry.
Depth agreement alone cannot certify animation, view-dependent shading,
transparency or HUD content. Current opposite-eye fill remains approximate and
retains its legacy stereo calibration. Moving NPCs need explicit regression
checking. This is not a claim of a perfect warp or solved temporal upscaling.

## Separate performance correction

v9 logged repeated full-SBS `FPDepth: Captured FP DS` and `Copy texture` creation.
The old same-dimensions non-main-depth heuristic was treating retained private
depth/shadow targets as first-person depth and repeatedly reallocating/copying
them. No AFW consumer uses that legacy copy anymore. Its only live consumer is
experimental ASW's SetFPDepthTex. Restrict capture/copy to that exact ASW gate;
leave the OM hook and AFW main-target/raster scoping intact. Experimental ASW
behavior is unchanged. Measure the next run; do not promise a particular saving.

## Verification

- 26946 pixel checks, exact embedded shaders, hardware and WARP D3D debug.
  Main and isolated deployment sources pass; warp/native shader text matches.
- Both eye parities, stationary and +/- camera translation, asymmetric other-eye
  placement, textured backgrounds, historical/current hand masks, newly appearing
  foreground depth, genuine-hole fill, and unchanged native hand tuples.
- Independent CPU reference for fractional bilinear lookup and +/- projective
  yaw (varying homogeneous W), hand/depth rejection, NaN/out-of-range depth,
  zero/negative W and invalid matrices. No D3D warnings/errors after correcting
  a missing sampler binding in the test harness.
- Existing v9 fallback hand cases still run; 44 Python audit tests pass.
- Isolated OC Release build succeeds. This is synthetic validation, not a new
  native-goal gameplay replay; a user test is still required.

## Deployment and next run

Deployed isolated OC to both game and Vortex, verified SHA256:
`83D4FAE52C74975FA48E667B2E7409B4ABC6658B715B60ACE9E1F9CAB52150FF`.
OpenCompositeInput is intentionally unchanged from v9, game/Vortex SHA256:
`F1DED6E5603206FD19DA60D725E0B2B338D4FB2E9DC50E9E468F8D4272D9AEB7`.
Both INIs unchanged (AFW on, DLSS/DLAA/FSR and ASW capture off), SHA256:
`CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

v9 DLLs, game/Vortex INIs, current OC/Input logs and v9 performance report are
backed up in `build_clean_vs/afw_backups/20260908-native-hands-v10-history-first/`.
No Community Shaders changes, capture deletion, unrelated source deployment,
staging, commit or push. Only the isolated OC binary changes.

Arm `AFWNativeHands.request`. Existing Input v9 schedule/report remains in use:
10 seconds warmup, 8 baseline, 120 native-hands candidate, 8 recovery, Finished.
The Input report still says `native_hands_v9_visible`; distinguish v10 by OC's
`AFW NativeHands v10: COMPOSITED ... historyFirst=1` and deployed binary hash.

After loading, wait about 20 seconds. First inspect raised hands while completely
stationary, then turn the headset, move controllers and strafe past an NPC.
The new candidate lasts two minutes and then returns to baseline. Quit after
roughly three minutes. No exact movement timings or large capture hitch expected.
Check both parities' historyFirst receipts, native visibility failure counts,
absence of legacy FPDepth reallocations, and whole-trial GPU cost next turn.

## User result and run receipt

Run `NativeMaterial-60868-2347782937` exercised the candidate for 9000 frames:
54018 original player draws and matching coverage draws, 9000 coverage resolves
and snapshots, 18000 final visibility resolves. No coverage, depth, material
clear or OC rejection failures. Both eyes logged `historyFirst=1`. The obsolete
FPDepth copy/reallocation logs are absent.

GPU means were baseline 9.69015 ms, candidate 9.94703 ms and recovery 9.82542 ms.
That is +0.12–0.26 ms for the whole candidate vs surrounding phases, not an
isolated timing or controlled scene comparison. Final released byte counters
are not peak memory.

User reports stationary hands, thumbstick rotation and locomotion are good,
but headset turning and controller movement produce **extra hand-colored
images/trails** while active. Those trails disappear on return to baseline.
This differs from the earlier stationary hand-shaped distorted-background
patches; do not claim the moving-hand issue solved or undo successful world
history placement without evidence. Actual SkyrimPrefs has TAA and FXAA off,
and OC temporal upscalers are off. There are no diagnostic image planes in
this run, so it cannot establish which composition stage creates the trail.

Follow-up: `AFW-native-hands-v11-20260908.md`.
