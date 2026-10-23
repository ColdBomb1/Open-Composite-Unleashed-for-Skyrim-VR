# Native material v1 run: captures complete, player path not executed

## Evidence

User completed the requested stationary/hand-motion run. Capture directory:
`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-41876-2291676281`.
Both bundles saved, sequences 3384 and 3982, source eye 0 in both. Each has
30 correctly sized planes / 145,447,440 bytes. Original files are untouched.

The trial completed all phases, but `player_issued=0` and
`benchmark_player_draws=0`. There were 43,300 player candidates, 32,439
classifier/OC rejections, 62 unsupported draw kinds, no missing-depth failures
and 10,799 missing-material-clear failures. Per-eye candidate draw counts and
clear-value-valid flags are zero in both captures. Do not interpret the saved
zero clear values as actual game clear colors.

This is NOT a successful native-hand producer, final-shading comparison or
player-path performance measurement. The previous report did not identify
which MRT was missing, distinguish classifier/OC rejection categories, or
record observer capacity/predication status. The exact live clear failure is
therefore unknown from this run. Do not remove the initialization prerequisite
or infer a clear from black pixels in the final material crop.

Retained depth did execute: 333,129 draws in the B interval. Mean timestamp
spans A/B/A were 10.4833 / 9.82986 / 10.2004 ms (297/297/296 samples).
These noisy elapsed spans cannot establish the cost of the unexecuted player
path. The old depth-only `gpu_cost_comparison_available=1` is not sufficient.
No AFW speedup is claimed from this comparison.

## Offline audit

New `tests/afw_native_material_audit.py` explicitly accepts candidate roles,
checks all payload sizes and labels previews as captured inputs, NOT generated
warps or native omitted-eye goals. The existing native oracle audit continues
to reject candidates by default. Role-validation negative tests prevent
relabeling candidates as two native eyes.

Output: `build_clean_vs/afw_native_material_20260907/` contains audit.json and
sample-1/2-candidate-inputs.png. Preview inspection shows the real-eye material
silhouette and empty omitted-eye albedo/mask crops; submitted imagery can still
contain hands from other existing stages. It must not be attributed to the new
route (zero original callbacks), nor treated as material/final-shading equality.

## v2 correction and next test

Found a deterministic ClearTracker bookkeeping bug: on an unsupported or
predicated clear it released the resource identity. A repeated unsupported
clear of that SAME resource then allocated another entry, eventually producing
a false 64-entry overflow. v2 retains strong identities with separate validity
and rejection reasons. A later unsupported clear still invalidates earlier
valid evidence, and previous-frame/context evidence is still rejected. A
supported later clear can now restore that resource without capacity leakage.
This bug is proven in a regression fixture; it is NOT yet established as the
cause of this live run's missing clears.

v2 also records:

- Observed/accepted/predicated/unsupported/overflow counts and hook entry count.
- An eight-bit current-frame valid-clear mask per eligible player draw, with a
  bounded histogram and up to eight first-occurrence receipts. Each receipt
  identifies sequence/context/capacity and the missing MRT/resource/reason.
- Classifier rejection categories separately from OC callback rejections.
- Automatic abort after the B interval if no player draw executed. It returns
  to ordinary AFW and saves only the small report; no two large empty candidate
  captures are then taken. If draws execute, the existing capture schedule stays.

No clear defaults are fabricated, gates relaxed, shaders changed or extra
rendering passes added. OC's material export and world-render skipping are
unchanged. The displayed native-layer repair remains OFF. Only the Input DLL
requires redeployment for this correction; isolated OC stays at the v1 hash.
Main-tree ClearTracker changes are SKSE-only; the isolated OC's older unused
ClearTracker definition is not a reason to deploy unrelated main-tree binaries.

Verification: hardware and WARP D3D debug native-material tests each pass
36,477 checks, two exact original callbacks, no D3D warnings. New tests cover
100 repeated invalid clears without capacity leakage, per-MRT missing-mask
reporting, invalid alpha evidence, and zero-draw abort/report/no-heavy-capture.
Material audit Python suite passes seven tests. Release Input build succeeds
with existing unrelated warnings. This correction still needs a live run.

Next user run: same outdoor save, one hand comfortably visible near center/
lower-center; roughly stationary 40 seconds, gently move hand 10 seconds,
wait 15 seconds and quit. Exact timing is unnecessary; if the gate still fails,
the diagnostic portion stops automatically around 26 seconds. DLSS stays OFF.

## Deployed / armed

Input v2 deployed to game and Vortex; matching SHA256 verified:
`A003D9B829D7E7D49D4F7E2D96E376FA8C076FEED302AF451CA5BD270680EAC5`.
OC unchanged in both locations:
`60956BFEF18826A7D4F821E5B0D97F9A4518998A5F8948DBDCC4BCB318044275`.
INI unchanged in both locations:
`CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.
Prior DLLs, INI, Input log and performance report are backed up under
`build_clean_vs/afw_backups/20260907-native-material-v2/`.
Sole game-root request is `AFWNativeMaterial.request`. No git commit or push.
Python stereo/Burley regression suites also passed (9 and 3 tests); diff check
passed. Next action is the user run, not another offline-only checkpoint.

## v2 completed: exact missing prerequisite identified

Latest capture directory:
`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-80816-2297053062`.
No material bundle was taken: the zero-draw abort correctly stopped the trial
after the B interval and saved the small performance/per-buffer report.

All 3,607 otherwise-eligible draws had clear mask **253 / 0xFD**: original
clears for MRT0 and MRT2..7, but **no observed clear for MRT1 (RG motion)**.
The receipt confirms matching sequence/context and 13 tracked resources.
50,970 clear observations were accepted, with zero predicated/unsupported
clears and zero overflows. The v2 bookkeeping bug was NOT the live blocker.
There were 10,812 layout rejections, 12 target rejections, 23 unsupported draw
kinds, zero missing-depth failures, and zero OC material calls/rejections.
Player-issued and benchmark-player-draw counts are both zero.

Retained depth executed 330,039 draws during B; A/B GPU timestamp-span means
were 9.88829 / 9.53714 ms, 296 samples each. This still measures no native-player
path, and is not evidence of its cost or a speedup. No displayed-hand repair
was enabled or validated by this run.

## v3 narrow shading policy

Do not require an observed MRT1 clear for this **shading-only candidate**.
Keep all seven shading clears and every other existing ancestry, epoch,
resource-layout, original-shader, depth, no-blend and write-mask check.
The installed `Data/Shaders/Lighting.hlsl` assigns `MotionVectors.xy` on its
returning player-lighting path. `Classify` requires the RG16 target and both
RG channels writable, without blending. The original player draw supplies
motion only on its surviving coverage; background and alpha-discard pixels
are untouched. This source inspection is not runtime bytecode reflection or
proof of the motion-vector temporal endpoints.

No extra clear, copy, full-screen pass, world color draw, or CS modification is
added. No zero motion value is invented. Outside-player motion remains
**uncertified** and cannot be promoted to a current world temporal field.
The main header comment now describes this policy; only Input owns/enforces
the changed clear prerequisite. The OC binary/export is unchanged.

Metadata distinguishes required mask 253, observed mask, required-clear
verification, all-eight verification, and unvalidated background motion.
Clear values are published only after successful OC callbacks, and only for
observed slots. Unobserved MRT1 no longer appears as a fabricated zero clear.
The candidate auditor checks these certificates and retains explicit legacy
unknowns. Candidate captures remain NOT native omitted-eye goals.

Verification: native-material D3D debug fixtures pass 69,394 checks each on
hardware and WARP, four original callbacks, no warnings. Both eye parities
were tested with and without observed MV clears: exact original material/RG
pixels inside hands; nonzero dirty motion unchanged outside and in cutout
holes; preserved alpha; no new clear; restored AFW raster/scissor. Missing
each required shading clear rejects without a callback. RG-only partial
writes and blended motion reject. The zero-draw early abort remains covered.
The Python material/candidate/stereo/Burley suites pass 24 tests. Release
Input builds successfully with existing unrelated warnings.

Next run repeats the same stationary/hand-motion protocol. If callbacks now
execute, inspect actual native material coverage, downstream shading and the
A/B/A cost before enabling any displayed native-layer repair. If not, use the
next exact classifier/OC rejection rather than weakening other gates.

### v3 deployed / armed

Input v3 deployed to game and Vortex with matching verified SHA256:
`106C81B05682A08E5EF3ECCA864FF3A086576C9284CEEF7942CFFB258D160F21`.
Both OC DLLs and both INIs retain the v2-section hashes above. Prior files,
Input log and v2 performance report are backed up under
`build_clean_vs/afw_backups/20260907-native-material-v3/`.
The sole request is `AFWNativeMaterial.request`. No commit/push, production
native-layer enablement, or Community Shaders modification was performed.
User test needed: same save, one visible hand, roughly stationary 40 seconds,
gentle hand motion 10 seconds, then wait 15 seconds and quit. Exact timing is
not required. The next result must establish actual callbacks before any
claim of native-hand quality or measured player-path cost.

## v3 completed: original material draws now execute

Run: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-141704-2298145250`.
Both bundles complete: sequences 3408 and 4006, 30 planes / 145,447,440 bytes
each. Both happened to have source eye 0. Each selected frame issued six player
material draws and retained 560 scene-depth draws. Candidate role and required
clear certificates pass the offline auditor; there is no native omitted-eye goal.

The benchmark issued 3,600 original player draws; the whole trial issued 10,788.
No missing depth/required clear, OC callback rejection, clear overflow or
unsupported/predicated clear occurred. All 89,742 clear observations were
accepted. Every eligible material draw had mask 253: all seven shading clears,
but no MRT1 motion clear, as expected under v3's shading-only contract.

A/B/A GPU timestamp-span means: 10.0545 / 9.81865 / 10.0483 ms; 297 samples
per phase. P95: 11.3326 / 11.3254 / 11.3968 ms. Retained depth issued 333,319
draws during B. This single noisy run shows no obvious incremental cost increase,
NOT a demonstrated speedup or a free player path. Control cadence remained near
13.33 ms. The displayed native-layer consumer remains OFF.

### Stereo consistency, not same-eye ground truth

Output: `build_clean_vs/afw_native_material_v3_20260907/`.
`afw_native_material_stereo_check.py` uses the existing camera/depth-aware
backward gather, fixed 0.01 view-depth tolerance and 1.5-pixel reciprocal check.
Origin scales 1/0/-1 are controls, not fitted corrections. Target color does not
generate the gather. Nonzero omitted-eye albedo selects a diagnostic region;
it is NOT semantic player ownership. Retained depth is not certified native
equality. Crops exclude substantial support, especially for close hands.

On supported three-pixel material interiors, original-encoded RGB MAE:

| Sequence | Selected / supported pixels | Submitted | Pre-SSS MRT0 | Albedo MRT3 | Masks MRT6 |
| --- | --- | --- | --- | --- | --- |
| 3408 | 120371 / 69875 | 0.005528 | 0.189297 | 0.003232 | 0.000222 |
| 4006 | 191661 / 63154 | 0.007296 | 0.179617 | 0.000952 | 0.000119 |

Albedo/masks agree closely, but substantial pre-SSS color disagreement is much
smaller at Submit. This is NOT proof of a lighting fault: materials, skin/deferred
processing, view dependence and later history can differ. Submitted images alone
cannot establish native-material/final-shading correctness. Both eyes already
contained submitted hands in v1 when this path issued zero callbacks, so final
hand appearance must not be attributed exclusively to the new path.

## v4 stage capture (2026-09-08)

Keep v3's drawing/clear gates and A/B/A schedule unchanged. On ONLY the two
diagnostic frames, also copy both eye ROIs immediately after each original SSS
dispatch (one or two) and the original deferred composite. No extra dispatch,
shader replacement, resource rebind, artificial clear or world color render.
Second capture waits for the opposite real-eye parity automatically; renderer
selection itself is unchanged. There is no user frame-accurate timing task.

Recognized installed shader labels must use the observed 8x8x1 full-SBS dispatch
domain. Require unpredicated mip-zero, single-subresource color UAV0 in the
expected dimensions/formats; deferred output identity must match original MRT0.
Before/after CS/output identities must agree. Missing/partial/indirect/wrong-order
or unexpected extra recognized passes abort rather than certify stale output.
These checks describe the installed-source contract, not reflected bytecode.

Metadata: `stage_capture_version=1`, original-output marker, per-stage labels/
dispatch dimensions, and final SSS/deferred counts. Planes are
`eye{0,1}-post-sss-{1[,2]}` and `eye{0,1}-post-deferred`. Candidate remains
NOT native goal. Typical added payload is 16-24 MiB per bundle at four bytes
per pixel; the existing hard 192 MiB ceiling, two bundles, single flight and
one-plane-per-frame asynchronous readback remain. Copies occur after all
performance windows. This experiment does not solve HUD/outer-seam/history or
world repair ownership, and does not certify background motion for DLSS.

Verification: Release Input build succeeds with existing unrelated warnings.
Original-dispatch stage tests pass 360,842 checks on hardware debug (one SSS)
and 393,614 on WARP debug (two SSS); no D3D warnings. Tests verify exact pre-pass
bytes, post-pass pixels, original dispatch count, unchanged bindings, both-parity
selection, incomplete/partial/wrong-target/changed-shader/extra-pass rejection.
Legacy candidate/native oracle tests pass 278,947 / 278,946 checks. Native-material
hardware/WARP debug each pass 69,394 checks. Python material/candidate/stereo/
Burley suites pass 26 tests; the stage auditor also validates both actual emitted
C++ stage fixtures. Existing v3 bundles still audit successfully.

NativeSceneDepth hardware/WARP debug tests also pass 18,587 checks each. These
include compute-observer nested-entry, exactly-once before/after, zero/foreign/
paused dispatch, binding replacement and conflicting-hook rejection tests.
Existing BodyProbe regression executable also passes. `git diff --check` passes.

### v4 deployed / armed

Input ONLY redeployed to game and Vortex; verified build/game/Vortex SHA256:
`AE76782D4D6C56BBB691CF9DF24AC26081FE360274C4286BC71CC9A962932CEF`.
Both OC copies remain `60956BFEF18826A7D4F821E5B0D97F9A4518998A5F8948DBDCC4BCB318044275`;
both INIs remain `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.
Prior Input DLLs, INIs, v3 Input log and performance report backed up under
`build_clean_vs/afw_backups/20260908-native-material-v4/`. Original captures kept.
Sole game-root request: `AFWNativeMaterial.request`. Game was closed for deployment.
No git commit, staging, push, production native-layer enablement or CS changes.

Next user run: same outdoor save, BOTH hands comfortably near center/lower-center
(not filling the image), roughly still 40 seconds, gently move hands 10 seconds,
wait 15 seconds and quit. No locomotion or joystick rotation needed; no exact
timing or felt hitch required. Capture handles parity selection automatically.
Next analysis: verify v4 completion and original-stage contract, compare omitted
hand material/pre-SSS/post-SSS/post-deferred/submitted data on supported stereo
regions for each parity, and recheck measured cost. Do not promote the candidate
to a production native layer or claim an exact native match based on this alone.

## v4 completed: discrepancy already exists before SSS

Run: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-141308-2306404890`.
Two complete 34-plane / 162,224,656-byte bundles: sequence 3345 source eye 0,
sequence 3944 source eye 1. Both record exactly one original SSS and one original
deferred composite, each dispatch `(645,323,1)` over the 5156x2578 material grid.
Stage output identities/domains and seven-clear certificates pass. Six retained
player material draws per capture. No capture failures.

The benchmark issued 3,600 original player draws; whole trial 10,776. No missing
depth/required material clear, OC rejection, predicated/unsupported clear or clear
overflow. All 89,139 observed clears accepted. Required observed mask 253.
44 unsupported player-scope draw shapes safely used the original AFW route.

A/B/A: GPU means 10.1174 / 9.87281 / 10.0423 ms; P95 11.2138 / 11.2189 /
11.2251 ms; 297 samples per phase, cadence near 13.33 ms. B retained 326,772
scene-depth draws. Again no obvious incremental GPU cost increase in this run,
not proof of a speedup, free retained depth/player shading, or all-scene cost.
The displayed native-layer consumer remains OFF.

Analysis: `build_clean_vs/afw_native_material_v4_20260908/`. The stereo checker
now includes the original post-dispatch stages and labeled comparison cards.
Sequence 3345 has **zero supported stereo material pixels**: the two 1024 crops
miss useful cross-eye hand overlap. Its valid capture is not a failed shader,
and there is no meaningful equality score for that bundle.

Sequence 3944 has 72,595 supported three-pixel interior pixels out of 324,273
selected. Same-time stereo original-encoded channel MAE, not native-goal error:

| Stage | MAE |
| --- | --- |
| Pre-SSS lit MRT0 | 0.242524078 |
| Post original SSS | 0.242147498 |
| Post original deferred composite | 0.245161627 |
| Original albedo MRT3 | 0.000849550 |
| Original material masks MRT6 | 0.000115659 |
| Submitted color | 0.113772511 |

Visible omitted-eye candidate hands are bright while corresponding native-eye
hands are dark already in the pre-SSS color. The difference survives SSS and
deferred composite; appearance changes again later. Therefore SSS alone cannot
explain this discrepancy. Albedo/masks agree closely on supported interiors.
Do not promote final submitted appearance to exclusive evidence of this producer:
the existing pipeline also contributes final hand pixels.

Added a two-D24-step material-to-submit depth-stability diagnostic. All 72,595
supported sample-2 interiors survive, and its submitted score remains unchanged.
This does not certify semantic/time correspondence, but changed depth does not
explain this sample's supported submitted disagreement. No color fitting,
cross-eye target-color fallback, or generated warp was used by this analysis.

### Leading dependency hypothesis (not proven)

Installed `Lighting.hlsl` samples the screen-space shadow mask at PS t14/s14;
`VPOSOffset` is PS b0 c2, descriptor flags are PS b4, and dynamic-resolution
transforms come from b12. Directional shadow x modifies direct lighting before
MRT0 is written. The earlier material-boundary trace already observed a full-SBS
RGBA8 slot-zero shadow target in the main-depth raster domain, later bound at
PS t14. OC's AFW raster clipping follows the main DSV, not just eight-MRT color.
The retained-depth path and player-material exception do not exempt that earlier
color-producing shadow pass. Missing/stale shadow inputs are consequently a
plausible cause, not yet measured. Other original lighting dependencies remain
possible. No installed CS source, shader, configuration or DLL has been changed.

## v5 lighting-input capture

Keep v3 drawing gates, seven actual shading clears, A/B/A windows and displayed
native-layer consumer OFF. World color remains skipped. Only the two diagnostic
frames after the benchmark change what is copied:

- At the **first accepted original player callback**, before its original draw,
  copy the full PS t14 RGBA8 texture. Require the actual full-SBS mip-zero single
  2D view, a pixel shader without class instances, sampler 14, no predicate.
- Record every accepted player draw's original arguments, shader identity/label,
  bound PS resource identities/layouts, sampler 14, and all bound PS constant
  bytes with D3D11.1 ranges. Maximum eight draws; changed t14 identity rejects.
  Same resource identity does **not** certify unchanged texels for later draws:
  metadata explicitly certifies texture contents only at draw 0.
- Before original SSS, copy main D24 depth and MRT0/2/3/6 bands from each eye,
  with original CS constants. Bands span the full eye width, from 45% to 85%
  vertically. This removes the previous horizontal hand/crop overlap failure.
  Vertical/out-of-view/occluded regions remain unknown, not filled.
- Do not copy later submitted colors, MVs, SSS depth or post-dispatch outputs in
  this focused mode. Validate both original Submit identities/sequences before
  sealing. The specialized offline auditor rejects claiming these as native goals
  or treating them as complete v3/v4 stage bundles.

At current 2578x2578 eye resolution, textures total 191,390,720 bytes per bundle
(182.52 MiB). A conservative preflight reserves all 126 possible constant-buffer
allocations as well; total worst case 199,648,256 bytes remains below the existing
192 MiB hard ceiling. Higher unsupported resolutions fail before the first large
copy. Two bundles, one in flight, one asynchronous plane readback per frame; no
live wait/Flush, artificial clear, replacement shader, additional original draw,
or Community Shaders change. These copies are outside performance windows.

Verification: lighting fixtures pass 67,696 checks each on hardware debug and
WARP debug, without D3D warnings. First-draw t14 bytes remain exact despite a
later test update to the same resource; original bindings and per-draw constants
are preserved. Wrong/missing texture, missing shader/sampler, predication,
resource changes, and ninth-draw capture fail without certifying a partial bundle.
Opposite source-eye selection and full-width band/budget tests pass. Both emitted
lighting fixtures pass Python structural validation. Existing original-stage
hardware 360,843 / WARP two-SSS 393,615 checks pass; legacy candidate/native
278,948 / 278,947; native-material hardware/WARP each 69,394; native-scene-depth
hardware/WARP each 18,587; BodyProbe regression passes. Python audit suites:
37 passing tests. Release Input builds with existing unrelated Main.cpp warnings.

Next test: same outdoor save and unchanged resolution/settings. Keep both hands
visible in the central/lower view, comfortably away from the camera. Stay still
for about 60 seconds, then quit. No locomotion, joystick turns, deliberate hand
motion, exact timing or felt hitch needed. The capture selects both parities.
Next analysis must inspect actual t14 contents, original VPOS/permutation/light
constants and same-stage material consistency before deciding whether to retain
a missing shadow producer. Do not restore full world color or claim a hand fix.

### v5 deployed / armed

Input ONLY updated in game and Vortex; build/game/Vortex SHA256 verified equal:
`2E9E8DD388EA1AF09594238A1185FC82F5FF4C62973FD22055BBBDFA4ED1FB86`.
Both OC copies remain `60956BFEF18826A7D4F821E5B0D97F9A4518998A5F8948DBDCC4BCB318044275`;
both INIs remain `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.
AFW/renderSkip/nativeSceneDepth and GPU timing on; DLSS/DLAA/FSR/ASW off.
Previous Input DLLs, INIs, v4 log/performance backed up under
`build_clean_vs/afw_backups/20260908-native-material-v5-lighting/`.
Sole request: game-root `AFWNativeMaterial.request`. Game closed during deployment.
No git staging/commit/push or Community Shaders changes. Captures retained.

After the next completed run use `tests/afw_native_lighting_audit.py` (NOT the
v3/v4 all-stages auditor) on the new `NativeMaterial-*` folder. Inspect metadata
before assuming a PS shader actually uses t14. This capture is deliberately
specific to the observed installed eight-MRT lighting setup; it adds no intended
Community Shaders dependency to the eventual AFW production design.

## v5 completed 2026-09-08: missing shadow input observed

Capture: `AFWCaptures/NativeMaterial-144924-2308659562`.
Both bundles validate: sequence 3411/source eye 0 and 4010/source eye 1,
six original player callbacks each, 69 planes / 191,431,760 bytes each.
No missing depth/shading-clear evidence, capture failure, or OC route rejection.
Lighting audit/cards and stereo consistency results are under
`build_clean_vs/afw_native_lighting_v5_20260908/`.

At the first accepted original hand draw, the ENTIRE omitted-eye half of t14
is exactly `(1,0,0,0)` in both samples (6,646,084 pixels/half). The native-eye
half contains detailed scene shadows: directional red means 0.849551 and
0.745228 respectively. Both parities show the same missing dependency.
Original PS b4 descriptor word 4218880 (`0x406000`) includes DefShadow and
ShadowDir; b0 c2 is `(1/5156,1/2578,0,0)`, the expected full-SBS VPOS mapping.
PS b2 c13 directional color is `(1.858824,1.552941,1.388235,0)`; c48 local/shadow
light counts are zero. Slot interpretation is from installed shader source,
not reflected compiled usage. Texture contents are certified only for draw 0.

Important counterexample: this run's mostly sunlit hands already agree fairly
closely across eyes. Same-stage pre-SSS lit-color channel MAE on supported
three-pixel interiors is 0.0035521 (349,512 pixels) and 0.0025515 (254,922 pixels);
albedo MAE 0.0014577 / 0.0007475. This is NOT an improvement caused by a code
change, a native same-eye goal, or proof of complete lighting. It contrasts with
v4's shaded hands, whose lit-color MAE was 0.242524 despite close albedo. Next
test should deliberately place visible hands in shade. Don't accept a fully-lit
default as correct simply because a sunlit pose looks good.

v5 whole-candidate GPU A/B/A means: 10.5695 / 10.5659 / 10.6425 ms, 296 samples
each; p95 11.8137 / 11.9757 / 11.9214 ms. B issued 244,306 depth and 3,600 original
player draws. Cadence ~13.33 ms throughout (75 Hz cap). No measurable increase
in this run, not a claim of free rendering, a speedup, or performance in all scenes.

## v6: retain the original missing shadow-mask producer

New request-gated `AFWNativeShadow.h` / `OCUAFWNativeShadowDrawV1` route. No
production native-layer consumer, full world-color restoration, replacement
shader, new original draw, artificial clear, cross-eye color copying or CS edits.

- Learn the current full-SBS RGBA8 PS t14 resource at each classified original
  eight-MRT player-material reader, independently in Input and OC. Hold strong
  resource references; never persist an ID across process runs or infer by size
  alone. Missing/invalid reader binding invalidates it.
- Retain only direct original Utility writes whose sole RTV0 is exactly that
  reader resource, in the immediately following frame BEFORE its first player
  reader. Full current main-depth identity, active sequence and bounded lease
  must match. A/B baseline, recovery, expiry and invalid domains remain clipped.
- Require original current unpredicated full shadow clear and current retained
  scene depth in Input. OC independently checks the live learned identity,
  target/layout, original PS, read-only depth/stencil, color writes, no predicate,
  no UAV/SO side effects. Original blending/alpha discard/geometry/instances and
  viewport remain unchanged. Existing scoped raster restoration removes only
  AFW clipping for that original callback, then restores it.
- No resources are copied by the new draw route. Strong resource references are
  released when the candidate lease is inactive. Graphics queries are gated to
  the request's B/diagnostic phases and plausible producer scope/resource.
- Preserve the established A/B/A windows before the two lighting captures.
  This compares the WHOLE depth+shadow+hand candidate with ordinary AFW, not an
  isolated shadow cost. Report producer counts, reader observations, rejection
  reasons/representative draw state, clear/depth failures and OC rejections.
  Abort before expensive captures if the benchmark retained no shadow draws.
- The capture still snapshots exact first-reader t14 and original per-draw
  constants, then material bands. Added per-frame shadow draw/resource receipts;
  the auditor requires both-eye receipts to agree with captured t14. A draw
  count does not certify correct shadow texels or native image equality.

Verification: combined native-material/shadow tests pass 135,075 checks each on
hardware debug and WARP debug without D3D warnings. Eight original shadow
callbacks (four direct draw forms, both AFW eye parities) exactly match native
draw pixels, including discard holes; depth and unrelated color targets remain
unchanged. Tests cover unlearned/stale/changed/post-reader resources, wrong frame,
missing depth/clears, unsupported indirect draws, invalid state and ABI,
predication, UAV side effects, OC refusal and restoring AFW raster/scissors.
Original lighting fixtures pass 67,696 checks each on hardware/WARP and Python
structural validation; depth tests 18,587 each. Python audit suites: 39 tests.
The stereo checker now accepts validated lighting-only bundles without
fabricating absent submitted stages/depth; v4 regression reproduces prior scores
exactly, including 72,595 supported sample-2 interiors and 0.242524 MRT0 MAE.
Input and isolated-live OC Release builds succeed (existing Input warnings only).

Next run: same outdoor save/resolution/settings. Prefer visible hands actually
in shade rather than only a shaded background. Settle promptly, then keep both
hands visible and hold still about 60 seconds before quitting. No precise user
timings or button press. Evaluate actual shadow coverage and original hand
lighting in BOTH parities, plus benchmark cost, before promoting any consumer.

### v6 deployed / armed

Both binaries updated in game AND Vortex with matching build hashes:

- Input: `0AA2516B4C06A07C0713C4F6E761D00DD810D00DAF01B0CE6EBB49422DAE2317`.
- OC (isolated live build, NOT the broader main worktree build):
  `11FC14A3C67DCC84D013E68B40FD512590CB8BEE01B0977C0782863EC8CDF433`.
- Both INIs unchanged: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Prior binaries, INIs, Input log and v5 performance report backed up under
`build_clean_vs/afw_backups/20260908-native-material-v6-shadow/`.
Sole request: game-root `AFWNativeMaterial.request`. Game closed throughout
deployment; v6 shadow export verified in OC's built export table. AFW/renderSkip/
nativeSceneDepth and GPU timing on; DLSS/DLAA/FSR/ASW off. No CS or unrelated
settings changes, no staging/commit/push; all previous captures retained.

After the run: inspect new `NativeMaterial-*` performance/abort report first.
Require positive benchmark shadow/player draw counts, current clear/depth
evidence, bounded rejection counters and both complete opposite-parity bundles.
Run `afw_native_lighting_audit.py`, then `afw_native_material_stereo_check.py`
(now supports lighting-only captures). Verify omitted t14 has appropriate
nondefault shadow data over supported hands and that original lit color agrees
where albedo/correspondence support agrees. Do not substitute a sunlit success,
zero-valued error on no support, or unchanged displayed hands for this evidence.
If the producer is rejected, use `shadow_classify_*`/receipts before loosening any
gate. Even success validates a lighting dependency, not the completed AFW warp.

## v6 completed 2026-09-08: shaded original hand lighting agrees

Capture: `AFWCaptures/NativeMaterial-140056-2311186046`.
Two complete bundles: sequence 3376/source eye 0 and 3973/source eye 1;
six original material callbacks and one original shadow callback in each captured
frame. Each has 69 planes / 191,431,760 bytes. Lighting/stereo analysis and cards:
`build_clean_vs/afw_native_lighting_v6_20260908/`.

Both full t14 halves now contain detailed scene shadows, including the omitted
half. Red-channel means by eye: 0.354849/0.350180 and 0.357145/0.351217.
Hands were visibly in shade; both pre-SSS lit-color views are appropriately dark.
Supported three-pixel material interiors: 349,022 / 330,091 pixels; lit MRT0
channel MAE 0.000473676 / 0.000466613 in original encoded units. Albedo MAE
0.00199774 / 0.00189422; masks 0.000202464 / 0.000174850. These are SAME-STAGE
stereo consistency scores, not a generated warp or same-eye native goal. Do not
quote a v4/v5 improvement ratio across different poses, lighting and support.

Candidate retained 1,792 original shadow callbacks and 10,764 player callbacks
(599/3,600 in the benchmark). All shadow candidates issued; no missing shadow
depth/clear, unsupported state or OC rejection. All 10,764 player readers were
accepted. The actual shadow draw was IndexedInstanced, six indices/two instances,
depth disabled, stencil enabled with KEEP operations (no effective stencil write).
No actual shading-clear/depth failures; unobserved background motion remains
uncertified. Original world color still skipped; native-layer consumer OFF.

Whole-candidate A/B/A GPU means: 10.3302 / 10.1064 / 10.2477 ms;
318/297/297 samples; p95 11.5528 / 11.3469 / 11.4719 ms. Cadence ~13.33 ms.
No measured GPU increase in this run. This is NOT an isolated shadow-cost
measurement, proof of a speedup/free rendering, or a result for every scene.

## v7: follow the working lighting through original downstream stages

Keep v6's rendering candidate unchanged. Input now arms a stage capture rather
than repeating the first-reader lighting-input capture. Preserve the same bounded
A/B/A windows, two opposite-parity samples at approximately 36/44 seconds, one
bundle in flight, asynchronous one-plane-per-frame readback and automatic expiry.

`StageCrop` uses full eye width and at most 1024-square pixels per eye, centered
at 65% of image height. At 2578 square it is y=[1472,1878), x=[0,2578) per eye:
the old central X crop lost all stereo support for one v4 sample. This trades
vertical extent for horizontal support without increasing the old crop budget.
All eight material planes, derived SSS depth, post-original-SSS outputs (max two),
post-original-deferred output, original Submit color/depth/MV use the SAME domain.
Full original D24 remains a mandatory full-subresource copy. No resizing or fill.

Preflight before any large copy conservatively includes two RGBA16F SSS outputs,
RGBA16F Submit color, actual original formats and fourteen 64-KiB CS constants.
At the observed formats/resolution the upper bound is 196,433,024 bytes, below
the unchanged 192-MiB cap; actual one-SSS payload is about 162 MB. Higher unsafe
domains fail before copying. This capture does not copy the large t14 snapshot
or per-draw PS constants again; retain the v6 evidence and v7 shadow draw/resource
receipts. It adds no geometry draws or full-world-color render.

Explicit metadata: Submit is NOT an isolated player layer and the omitted eye
is NOT a native goal. Later world-dependent shading, legacy repair contamination,
opaque/alpha ownership and exposed-world handling still need evaluation before
production integration. HUD/outer-eye seams are not certified fixed by this test.

Offline checker now normalizes original Submit crop coordinates for single-eye
versus SBS resources and vertical flips before comparing domains. Previously it
compared raw rects directly; flipped asymmetric crops would fail despite correct
metadata. Raw image bytes remain untouched. Shared shadow-receipt validation
rejects missing/zero/mismatched producer counts or reader identities without
claiming those counters prove correct shadow texels.

Verification: nontrivial 4096x768 SBS wide-crop fixtures pass 102,762,695 checks
on hardware debug (two SSS stages) and 94,374,083 on WARP debug (one SSS),
including exact source-byte crop checks, original dispatch outputs, flipped
Submit metadata, stage identity/order failures and state preservation. Small
wide/two-SSS WARP fixture: 393,671; legacy stage hardware: 360,898; lighting
hardware: 67,751. Native material/shadow: 135,075 each hardware/WARP; depth:
18,587 hardware. No D3D warnings. Python audit suites: 42 tests. Wide-stage
fixtures pass Python structural checks. v4 offline regression retains exactly
72,595 supported sample-2 pixels and all previous scores. Input Release builds
with existing unrelated Main.cpp warnings only.

Next run: same settings/resolution, shaded hands visible around two-thirds down
the view, not extremely close to the camera. Settle promptly and hold the pose
roughly 60 seconds, then quit. No strafing, joystick turn, exact timing or felt
hitch needed. Afterward inspect performance/failures first, run
`afw_native_material_audit.py` and `afw_native_material_stereo_check.py` on the
new folder. Require both parities and positive shadow/material receipts. Compare
MRT0 -> SSS -> deferred on supported interiors, then separately assess submitted
depth-stable pixels. Do not promote the native-layer consumer from low pre-SSS
error alone or ask for another identical capture without a concrete missing input.

### v7 deployed / armed

Input build/game/Vortex SHA256 all match:
`D9965C176D0D07A043598F3F287FFA0CE236FC3866F2BF6BD10FFA174F88974B`.
Both OC copies unchanged at
`11FC14A3C67DCC84D013E68B40FD512590CB8BEE01B0977C0782863EC8CDF433`;
both INIs unchanged at
`CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.
AFW/renderSkip/nativeSceneDepth/GPU timing on; DLSS/DLAA/FSR/ASW off.
v6 Input DLLs, INIs, Input log and performance backed up under
`build_clean_vs/afw_backups/20260908-native-material-v7-stages/`.
Sole request `AFWNativeMaterial.request` verified in game root. Game closed at
deployment. No CS writes, unrelated settings changes, git staging/commit/push,
or capture deletion. The request retains the candidate only for bounded trial
phases; it does not enable a production native-player compositor.

## v7 completed: shaded original outputs through Submit (2026-09-08)

Capture: `AFWCaptures/NativeMaterial-105196-2312640937`. Both bundles complete,
162,026,224 bytes each, no failure marker. Sequences 3349 (real eye 1) and 3948
(real eye 0), six original player material draws and one original shadow-mask
draw each. Original SSS/deferred/Submit snapshots share the wide lower-band
domain. Both required game-clear masks are 0xFD; background motion is still
uncertified. Analysis: `build_clean_vs/afw_native_material_v7_20260908/`.

Same-stage stereo-gather supported interiors: 142,267 / 144,170 pixels. MRT0
MAE 0.000314893 / 0.000353974; albedo 0.000716053 / 0.000805108;
post-SSS 0.000550446 / 0.000600151; post-deferred 0.000559246 / 0.000608393.
Submitted color MAE 0.0120836 / 0.0125987 in its own encoded units. All these
supported interiors also pass the two-D24-step material-to-Submit depth check.
These are NOT same-eye native-goal errors. Do not compare HDR linear and
post-tonemap encoded MAE as if they shared a transfer function, or certify
final shading/visibility from stereo consistency alone.

A/B/A GPU means: 10.0956 / 9.9462 / 10.0373 ms; medians 9.94304 / 9.8089 /
9.93587; 296 timestamp samples each. No measured cost increase in this run,
NOT proof of zero cost, a speedup, or isolated shadow cost. Cadence ~13.33 ms
is display capped and is not the GPU-cost measurement.

Conclusion: the missing original shadow dependency was substantive; original
hand shading now remains closely matched through SSS/deferred in this pose.
Do not request another identical shading-only capture. Next missing datum is
actual original shader write coverage, including discard, opaque black pixels
and current depth testing. Nonzero albedo is an analysis selector, not ownership.

## v8 prepared: original-PS private write coverage

`AFWNativeCoverage.h` defines a separate bounded diagnostic route. After an
accepted original native-player material draw, it issues ONE additional original
draw into private R11G11B10 MRT0 cleared to NaN. Original shader/geometry/viewport,
sample mask, shader discard and read-only EQUAL depth test are unchanged. The
other seven original MRTs remain bound with writes disabled; original depth and
stencil are never written. Writable-depth, stencil, predicated, blended, aliased,
side-effecting, mismatched-domain and unsupported draws fail closed. OC requires
the existing bounded native-material lease and uses original OM/RS/scissor
trampolines; public setters would incorrectly reapply AFW clipping.

Finite RGB writes (including black) resolve to 255; untouched/nonfinite pixels
to zero. A private command list preserves all immediate D3D state, including
ranged constant buffers. This is original shader write coverage, NOT a final
visibility guarantee: later depth/color overwrites, alpha-blended hands/UI and
motion endpoints remain separate concerns. No new production consumer is on.
Old hand/HUD pixels in world history still require exclusion; this mask alone
does not erase ghost silhouettes or fix the outer-eye seam.

Reusable private storage is 5 bytes/full-SBS-pixel (~66.46 MB at 2578 square),
hard capped at 128 MiB. One private clear, accepted player-only extra draws and
one full-grid coverage resolve per candidate frame. No full world-color render,
new scene-depth copy, live readback, Flush or GPU wait. RetainB includes these
draws/clear/resolve in its measured GPU path, not just in capture frames. Failed
coverage aborts diagnostics after the already-issued original draw, never
falls back into a duplicate game draw. Benchmark requires positive resolve count
and one private draw per accepted original material draw.

The unchanged 192 MiB capture cap includes two new R8 coverage crops; maximum
preflight at current formats/resolution is 198,526,360 bytes. Two captures near
36/44 s, opposite parities, with original per-eye material/color/depth/motion,
stage snapshots and original shader write coverage. Coverage sequence/domain/
draw receipts are explicit, and invalid/missing coverage cannot complete a bundle.

Verification: NativeMaterial/Shadow/Coverage GPU tests pass 139,243 checks on
hardware debug and WARP debug. Coverage exactly matches an independent original
albedo-write reference, with black regions, shader cutouts, foreground depth
occlusion, both AFW parities, and unchanged original MRT/depth/stencil. Stale,
late-after-resolve, predicated, writable-depth and original-target alias rejection
tested; one clear per frame, no repeated resolve, exact state restoration.
Nontrivial 4096x768 wide/two-SSS coverage capture fixtures pass 104,859,878 checks
on both hardware and WARP debug, including exact crop bytes and five missing/
invalid coverage cases. Python suites: 44 tests. Input and isolated OC Release
builds succeed; existing unrelated Input warnings only. No CS changes.

Next test: same AFW-only settings and location. Keep hands/forearms visible
around the lower-middle of the view, hold still about 40 seconds, then gently
rotate/open/close the hands for about 20 seconds without locomotion/joystick
turning. Exact timing is unnecessary; two parities capture automatically. The
static period preserves A/B/A cost comparison, and the later capture checks
original coverage in a changed hand pose. Inspect small performance/failure
reports first; only then run the native-material audit/coverage contract checks.
Do not claim a visual fix from this diagnostic, nor enable the native layer
until color/depth/motion and source-history exclusion have been validated.

### v8 deployed / armed

Input build/game/Vortex SHA256:
`D39F8561CAEBF2B6F7CEEEFAD6C078ABF83D10916EB8BB568E9BD28742EF10F1`.
Isolated OC build/game/Vortex SHA256:
`A655875C919B7375F8676CCAED2C93C123EB19E2A4F29268724A21863BD9E0F2`.
Both INIs unchanged:
`CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.
Game was closed. Verified new `OCUAFWNativeCoverageDrawV1` plus existing material/
shadow/depth exports in the isolated OC binary. Previous v7 game/Vortex DLLs,
INIs, Input log and performance report backed up under
`build_clean_vs/afw_backups/20260908-native-material-v8-coverage/`.
Only `AFWNativeMaterial.request` armed. No CS writes, capture deletion, unrelated
config edits, staging, commit or push. Main and isolated OC coverage source
changes are mirrored; do not deploy the broad unrelated main OC build.
