# Local-player ownership validation — September 5, 2026

## Why this precedes the visibility-first warp change

The retained Temporal-20260905-083624 masks label almost all non-clear scene
depth as first-person. The latest ordinary AFW-alone run gives an independent
resource-identity check: the adopted `000001EB1569D3A0` depth texture is named
`kMAIN_COPY` in the SKSE target inventory. It is not a dedicated hand target.
The other adopted same-sized resource remains unidentified. Resource dimensions
cannot establish object ownership.

The old SKSE alternative is also unsuitable as an oracle: it caches first-person
ancestry and falls back to index-buffer byte size. Its shared per-draw flag is
set but never cleared. In the ordinary run, first-person setup detection remains
at 13 while total lighting setups pass 150,000. The player may instead render
through a third-person tree (e.g. VRIK); that is a hypothesis to validate, not an
established explanation for every missing draw.

## Implemented this turn

An independent, opt-in **capture-only** probe in the SKSE plugin:

- Re-walk current lighting geometry ancestry to the player's live first-person
  **or third-person** root, refreshed once per frame. No cached geometry identity,
  depth-distance cutoff, motion-vector heuristic or IB-size matching.
- Observe all six already-hooked D3D11 draw entry points. Reissue the exact actual
  draw arguments, including the AFW-reduced instance count.
- Restrict to the published main depth resource. Re-render only an R8_UINT mask,
  using original geometry/raster state and depth EQUAL with zero depth writes.
  Preserve scene color/depth, PS class instances, blend state and OM bindings.
- Reject unsupported non-depth-writing, MSAA/array, stream-output and pixel-UAV
  cases rather than silently calling them verified coverage.
- Clear at the AFW control-sequence boundary, not at arbitrary shader batches or
  postprocessing depth clears. Scope ends on every geometry restore and setup.
- Capture three complete previous-frame masks at approximately 10/15/20 seconds
  after gameplay starts. One staging texture at a time; event-query polling and
  nonblocking Map, no explicit GPU flush or forced wait. Files are written on the
  render thread after readiness; a small I/O delay is still possible.
- Disable after the third readback, with a 35-second gameplay timeout. The
  one-shot request is moved into the capture directory so later runs do not arm
  themselves again.

The production bridge mask, AFW color/depth/MV choices and DLSS histories are
**not changed**. The existing shared draw-scope flag is now cleared at setup and
restore; the unrelated legacy mask/IB/replay route is otherwise preserved.
No bridge ABI or Community Shaders change is required.

## Validation

`OCUAFWBodyProbeTests` is an excluded standalone CMake executable using D3D11
WARP, with minimal scene-node stubs (not Skyrim runtime data). It passes:

- first- and third-person ancestry acceptance;
- NPC rejection and reparented-address rejection;
- exact raster silhouette coverage on a triangle fixture;
- bitwise unchanged scene color/depth;
- restored PS/RTV/DSV bindings;
- frame clear, scope termination and non-main-target rejection;
- unsupported depth-state rejection without altering the original state.

The SKSE Release build succeeds with existing warnings in Main.cpp. These tests
do not prove the game's vertex layouts, draw coverage, mod coexistence or timing.

## Next live test

Use AFW alone (DLSS off), leave both hands visible, and include an NPC/tree in
the view. After the save loads:

1. Hold still for 12 seconds.
2. Move the hands for roughly 6 seconds, keeping the head/character still.
3. Strafe for roughly 7 seconds, then quit.

There is no required head-motion trigger and no expected large capture hitch.
The user is not testing a new visual fix in this run.

Output: `SkyrimVR/AFWCaptures/BodyIdentity-<timestamp>-<pid>/sample-N.pgm` and
matching `.txt` metadata (frame sequence, authoritative eye, accepted/unsupported
draw counts and separate player-root setup counts). The masks are double-wide,
unwarped render-target coordinates. Under suppression, only actually rendered
eyes have legitimate coverage; absence in the skipped eye is not automatically
a classifier failure. At 5156x2578, three masks total approximately 40 MB.

## Limits and next decision

These are local-player **draw coverage** masks, not an exact final visibility
oracle: later occluders, non-depth-writing/transparent materials, alpha coverage,
lighting-hook bypasses and model-root modifications still need review. No mask
is consumed by the warp until its shape is checked. A full native target is not
captured by this small probe and no new temporal sequence is armed.

If coverage validates, replace the ambiguous production selector with a
versioned, frame-stamped ownership contract, including unsupported/absent
status. Then test the world visibility-first resolve and coherent color/depth/
correspondence changes. Those larger runtime changes are **not implemented or
deployed by this probe**. The border seam and AFW+DLSS parallax symptom remain
open; filtering alone did not fix the seam in previous ablations.

## Deployment / rollback

Only the game-installed `Data/SKSE/Plugins/OpenCompositeInput.dll` is updated.
Neither older Vortex package copy is overwritten (both differ from the formerly
installed manual build). A Vortex redeployment may replace this test plugin.

Backup: `build_clean_vs/afw_backups/20260905-body-identity-probe/OpenCompositeInput.dll`.
Previous SKSE SHA256: `7C6E1EF0A9DDCD32104E4D3200D1083B0EB8A13957153CE3AAA053223375AF01`.
Deployed SKSE SHA256 (verified):
`90363FCCAC3571233B8549253619E93BCBF0BDAB9FF54EAA587DBAB828ECBD1D`.

The root `SkyrimVR/openvr_api.dll` and `opencomposite.ini` were absent during
deployment verification, despite being present in the last runtime log. They
were NOT recreated or changed. The Vortex source
`mods/open_composite_fsr3/openvr_api.dll` still has the expected DLSS-contract
SHA256 `8C79FFB778CD5D7A2A6D962414FB15F9D2C3F5CC77B97CED60B08AEA3B762AEA`.
Asked the user whether launch/deployment normally restores these root files;
do not assume this is a new rendering/build problem or overwrite mod deployment.

### Subsequent user-requested folder resync (19:11)

The user explicitly requested redeployment after the folder became out of sync.
The root DLL had returned as an older build (SHA256
`A6AC29055D3E41F6B7B8EF731B52D55FCC628BED262B0F678DF119BECB411B58`),
and the root INI had DLSS enabled with no AFW settings. Skyrim was closed.

Backed up both game DLLs, the INI and the armed request under
`build_clean_vs/afw_backups/20260905-191122-resync-body-probe/`.
Redeployed the verified OpenComposite and SKSE probe builds listed above, and
verified both installed hashes. Updated only test-related INI settings: AFW and
render skip on, DLSS off, restored validated AFW scales/rejection and ASW rotation
scale, debug mode zero and full capture disabled. Other settings were preserved;
the resulting INI matches the Vortex `open_composite_fsr3` configuration.
The small `AFWBodyProbe.request` remains armed. Standalone probe tests pass.

## First live results and revision 2

The user reported two launches, with a mistake in the first run. Only the first
launch captured: `BodyIdentity-20260905-191622-116712`, with samples saved at
19:16:45, 19:16:50 and 19:16:55. All three 5156x2578 masks contain **zero**
nonzero pixels. Each metadata file reports 0 first-person setups, 14
third-person-player setups, 0 accepted draws and 0 unsupported draws. The
resource existed from an earlier frame, so its existence is not proof of current
draw coverage. These are not usable quality/hand-mask oracles.

The second log begins at 19:17:55 and contains no BodyProbe messages. No second
capture directory or outstanding request exists. The first launch consumed the
one-shot request; the second did not record. DLL hashes and AFW-only settings
were still correct. All retained captures are preserved.

Do not infer the empty mask's cause from these counters alone. The old probe did
not distinguish no scoped draw calls, missing main identity, deferred context
or non-main depth rejection. Setup ancestry matching is not proof of native
draw-hook coverage. The second run's legacy topology counters also show many
more setup invocations than observed draw calls; hook coverage/batching is a
candidate, not established as the cause.

Revision 2 adds those missing per-frame counters and up to 64 bounded target
observations (after setup and at scoped draw), saved in `sample-N-targets.csv`.
The observations include geometry/context identity, depth/main-depth identity,
dimensions, format and sample count. Production eligibility stays unchanged:
non-main depth is still rejected and no heuristic is relaxed. Frames with zero
accepted draws now save metadata only, rather than large empty mask images.
The standalone tests now also verify outside-scope, non-main and missing-identity
accounting. Release build and tests pass.

Deployed only the revised SKSE DLL, verified SHA256:
`F72FE4926042B431B38B66DEF2BB382F7BFB3C0CFC06D76248D059B635C3B971`.
The previous DLL and the second-run logs were backed up in the timestamped
`build_clean_vs/afw_backups/*-body-probe-v2/` directory. The next launch is re-armed
with `AFWBodyProbe.request`. OpenComposite, INI and warp shaders remain unchanged.

## Second live result and draw-entry coverage correction (revision 3)

`BodyIdentity-20260905-193148-115020` completed all three metadata samples at
19:32:11, :16 and :21. Sequences 1309/1684/2059, render eyes 1/0/1:

- Each has 0 first-person and **14 live third-person-player setups**.
- Every observed setup uses the published main depth: `000002144F146220`,
  5156x2578, format 44, one sample, immediate context `00000210A9D4E518`.
- Total hooked draw calls per sample: **2 / 4 / 4**, player-scoped calls **0**.
- Missing identity, deferred-context, non-main and unsupported rejections: all 0.
- No usable PGM was produced. This is missing draw-hook/scope coverage, not a
  depth-target or rejection-threshold failure for these samples.

### Reproduction outside the game

Extended `OCUAFWBodyProbeTests` to exercise real public D3D11 calls, with both
WARP and `--hardware` backends. On this machine's d3d11.dll 10.0.26100.8972:

- `SetMultithreadProtected` changes draw entry points, including by rewriting
  slots in place. A vtable address is not an immutable dispatch identity.
- Binding an index buffer changes the indexed-draw entry point too. An initial
  vtable-slot-patching attempt **failed** this test and was replaced, not shipped.
- Hooking only the functions observed at plugin initialization is insufficient
  to cover these valid runtime dispatch variants.

This proves a coverage failure mechanism locally, but the precise variants
used for Skyrim's player draws must still be confirmed in the next capture.

### Revision 3 implementation

`AFWDrawObserver.h` discovers current public draw entry points at player geometry
setup and immediately before restore, after the renderer has bound IA state.
It uses bounded MinHook function-body hooks for newly observed variants (maximum
eight sets of six). It does not repeatedly patch mutable vtable slots, guess an
index count, draw the whole IB, or call undocumented driver entry points.
The first draw of a newly discovered restore-time variant may be missed; later
draws use its hook well before the ten-second sample window.

Existing SKSE inline hooks are retained. A thread-local nesting guard prevents
both duplicate capture through chained hooks and recursive mask replay. All six
draw signatures forward their original arguments, including indirect argument
buffers/offsets. Only the intended immediate context invokes the new callback.
On completion, new owned hooks are disabled where their patch remains intact;
old hooks and retained trampolines are preserved. Unknown later code patches are
not overwritten. Hook setup may briefly pause rendering during discovery; this
is not a performance test.

Per-sample metadata includes discovery/attach failures; `-draw-entries.csv`
records observed public addresses. Target CSVs also include depth enable/write/
function and DSV flags, so a newly reached but rejected draw can be diagnosed
without another counter-only build. Main-depth and depth-write eligibility are
unchanged. This remains an opt-in three-sample mask probe, not a native-color
capture and not a new production warp or ownership contract.

Tests pass on both backends: six real draw entry points, thread-protection and
IA-state dispatch changes, pre-existing inline-hook coexistence, one logical
capture per draw, no replay recursion, exact triangle mask coverage, unchanged
scene color/depth, scope rejection, and removal without disabling the old hook.
Release builds pass with existing Main.cpp warnings.

Deployed only `Data/SKSE/Plugins/OpenCompositeInput.dll`, verified SHA256
`AEB7C654992ADCF16E274DF7217F258BE154D389827253C7B7BC503E28772A17`.
Revision 2 DLL and both run logs are preserved under
`build_clean_vs/afw_backups/20260905-195311-body-probe-v3/`.
Re-armed `AFWBodyProbe.request` for the same 12-second hold / 6-second hand
movement / 7-second strafe test. OpenComposite DLL and AFW-only INI are unchanged.

## Revision 3 live result: actual player draw coverage obtained

Capture: `BodyIdentity-20260905-195841-90788`. Saved at 19:59:04, :09 and :14.
The one-shot request was consumed, all three samples completed, and the probe
disabled itself. No new request has been armed after this run.

| Sample | Sequence | Render eye | Observed calls | Player calls | Accepted | Rejected | Rendered-eye coverage |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | 1316 | right | 5473 | 24 | 18 | 6 | 7.90265% |
| 1 | 1691 | left | 5478 | 24 | 18 | 6 | 5.72504% |
| 2 | 2066 | right | 5578 | 25 | 19 | 6 | 5.18436% |

All samples have 14 live third-person-player setups, zero first-person setups,
two discovered public draw-entry variants, and **zero attachment failures**.
Every player draw observation uses the published main depth, 5156x2578,
single-sampled. No missing identity, deferred-context or non-main rejection.

The six rejected draws in every sample have depth enabled, write ZERO,
comparison EQUAL. Every accepted draw has write ALL, comparison LESS_EQUAL.
Thus the counted rejections are accounted for by the existing non-depth-writing
exclusion; they are not unexplained missing hooks. We have not established what
those passes contribute visually or that they are redundant.

`tests/afw_body_probe_audit.py` validates dimensions and binary values, summarizes
per-eye occupancy and target states, and emits nearest-neighbor diagnostic PNGs
plus `mask-audit.json` into the capture directory. Original PGMs/metadata remain
unchanged. Visual inspection shows recognizable hand/arm silhouettes in each
sample, without the broad scene coverage seen in the old production depth-mask
selector. The skipped-eye half is entirely zero in all three samples and agrees
with the recorded render eye. This is expected under alternating-eye suppression,
not a need to fill that half or silently reuse its previous mask.

Compared with revision 2's 2–4 observed calls and zero player-scoped calls,
revision 3's ~5500 observed calls and 24–25 player-scoped calls validate the
draw-entry discovery correction in this live run. This does **not** establish
that unrelated performance changes in older runs had the same cause.

### Next validation boundary

The identification path is now supported by actual in-game silhouettes, but
this run still has no native color/final-depth reference. Do not claim exact
edge alignment, complete player coverage, correct late-occluder visibility or
a visual warp fix from these masks alone. In particular, a stationary or moving
phase cannot be inferred precisely from a sparse sample's timestamp alone.

Next capture should pair ownership, native color and final depth from the same
rendered eye and sequence, retaining native mask resolution/rect/jitter metadata.
Before production use, the ownership handoff must distinguish unavailable,
partial and valid-empty coverage and reject stale or wrong-eye data. Validate
against the reference before replacing the current ambiguous mask source.
The production AFW/DLSS resolve and deployed DLLs were not changed in this review.

## Revision 4: same-frame native pairing (next live run armed)

The user authorized continuing. Added a separate `AFWBodyPair.request` mode and
optional, versioned same-process export `OCUAFWCaptureBodyPairV1`. The production
720-byte render-target bridge ABI is unchanged. OpenComposite calls the export
on the authoritative rendered eye immediately before AFW CacheFrame, using the
**original submitted texture**, its actual bounds, and the main-depth R32_FLOAT
extraction at that boundary. Neither the current-eye scatter output nor OC's
upscaled output is used as the reference. A missing export leaves rendering alone.

SKSE accepts only matching sequence, rendered eye, immediate context, main-depth
identity, and full half-width main-depth rectangle. Input dimensions, formats,
device identity, subresources and rectangles are checked before any copy. Mixed
resolutions, unsupported formats, stale data and the skipped eye are not silently
repaired or relabeled as valid. This is intentionally an AFW-only validation run.

The mask replay additionally writes raster device depth into its own R32_FLOAT
target, with the same depth-EQUAL/zero-write test and state restoration. This
allows a later occluder to appear as disagreement between player draw depth and
final main depth, instead of forcing an unsupported claim of final visibility.
Non-depth-writing player passes remain excluded and counted. Coverage metadata
explicitly describes a partial depth-writing-player-geometry contract.

Each `BodyPair-<timestamp>-<pid>/sample-N` bundle contains:

- `-mask.pgm`: cropped rendered-eye binary player draw coverage;
- `-player-depth.f32`: same replay's raster device depth (little-endian float32);
- `-native-color.bin`: tightly packed, unmodified submitted color bytes;
- `-native-depth.f32`: same-sequence main depth at Submit, little-endian float32;
- `-pair.txt`: completion marker and version, sequence, eye, original resource
  sizes/formats, crop rectangles, bytes/pixel, OpenVR color-space enum, vertical
  flip, OC-managed jitter/enable flag and renderer RSS view-projection matrix;
- the existing `.txt`, target-state CSV and draw-entry CSV diagnostics.

No extra real eye render or full temporal/native-oracle burst is requested. This
reference is for **mask alignment in the rendered eye**, not yet a native goal
for evaluating the skipped-eye warp. Submit color may contain upstream game/mod
postprocessing; the recorded OC jitter does not assert knowledge of all such
temporal effects. Exact final coverage, alpha-tested materials, other shader
families and all late occluders remain live validation questions.

There is at most one in-flight bundle, capped at 256 MiB of raw plane data.
GPU copies/event queries are queued without Flush; readiness and Map are polled
nonblocking. Row bytes are copied to bounded CPU buffers, then disk writes run
on one async CPU worker. A completion marker is written only after all four
planes close successfully. Allocation/copy costs may still cause a brief hitch;
this is not a normal-performance benchmark. At 2578 square with 8-bit RGBA color,
three bundles total about 260 MB (decimal). The probe stops after three saves,
with the existing 35-second gameplay deadline for a missing/unsupported path.

### Verification and offline analysis

Extended `OCUAFWBodyProbeTests`; both WARP and `--hardware` pass. In addition to
the existing six-hook/coexistence/unchanged-scene tests, the fixture verifies:

- exact player depth corresponding to the mask;
- stale sequence, skipped eye, different depth identity, bad rectangles,
  unsupported depth format, mixed resolution and unknown ABI rejection;
- one pending bundle (no duplicate submissions);
- exact cropped native color, mask and both depth snapshots despite later scene
  writes/mask clears, including stripped row pitch;
- background writer completion and phase metadata;
- a deliberately later occluder retained separately in final depth.

`tests/afw_body_pair_audit.py` decodes raw planes and produces native previews,
ownership overlays and comparison PNGs without altering capture inputs. Green
means player/final device-depth agreement within an **analysis-only** tolerance;
red is player depth behind final depth; magenta is in front or invalid. It is not
a production visibility rule. The fixture correctly reports 91 agreeing pixels
and exactly one deliberately occluded pixel. Preview color transfer assumptions
are recorded; raw values remain available for quantitative work.

### Deployment and next test

Both Release builds pass. The OC build uses the previously deployed isolated
`build_capture_review_source` tree plus only this callback/header addition, not
the working tree's undeployed warp shader/filtered-scatter candidates. The same
callback change is retained in the main source tree. No Community Shaders edit.

Skyrim was closed. Backed up both installed DLLs, unchanged INI and both last-run
logs to `build_clean_vs/afw_backups/20260905-202034-body-pair-v4/`.
Installed hashes verified:

- OpenComposite: `0A551D42301CA6FBF344140C9AF1531D5F59AFC24B121E2F45DB3F4F19562E79`.
- SKSE: `39829205CF05758D89DFFC30543113B8D48C1CE1937354C5F2A711453B874485`.
- INI unchanged: `597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`.

The AFW-only settings remain active: AFW/render skip/MVs on, DLSS/DLAA/FSR/ASW
off, full `aswCaptureEnabled=false`, debug mode zero. Armed only
`SkyrimVR/AFWBodyPair.request`; the old mask-only request is absent.

After loading: hold still with both hands visible and an NPC/tree behind them
for 12 seconds; move hands for 6 seconds; strafe for 8 seconds; hold for 5 seconds,
then quit. Samples target 10/15/20 seconds; no head-motion trigger or felt hitch
is required. Next review must inspect paired masks versus native color/depth
before enabling a new production ownership source or changing warp behavior.

## Revision 4 live result: aligned bare arms, incomplete clothing coverage

Capture: `BodyPair-20260905-202947-133852`. All three paired bundles completed
and the probe disabled itself. No pair rejection, attachment failure, missing
main identity or non-main target. Samples 1294, 1668 and 2042 all happen to be
the right rendered eye, cropped from 5156x2578 to 2578x2578. Their captured masks
contain 464439, 538656 and 267773 pixels (6.99%, 8.10%, 4.03%). Every covered
pixel agrees with final depth within the analysis tolerance, with no invalid
or front/behind mismatches. OC jitter is zero, color is DXGI28/OpenVR gamma.

**Depth agreement does not prove mask completeness.** Visually inspected all
three native/mask comparison PNGs. The mask tracks bare hands/forearms and does
not include the background or NPC, but most of the clearly visible sleeves
remain unmasked in samples 1 and 2. Sample 2 is a particularly clear example.
These are useful poses; exact adherence to the suggested movement timings is
not necessary for same-frame coverage validation. No precise motion phase or
velocity is inferred from the timer.

Each sample records 14 third-person-player geometry setups and 24 player draws:
18 write-ALL/LESS_EQUAL, six write-ZERO/EQUAL. The latter are excluded by the
strict probe, but no-write does not imply transparent: an opaque surface can
shade against an existing depth prepass. These six draws (three geometry
addresses) are a plausible source of the missing sleeves, **not yet proven**.
Do not replace the production mask with the incomplete strict mask or infer a
complete body mask from a union before checking its native overlay.

## Revision 5: separate no-write EQUAL candidate capture

Extended the paired diagnostic only. A live-player draw on the exact main depth
with depth enabled, write ZERO and comparison EQUAL now goes to a **separate**
R8_UINT candidate mask and R32_FLOAT raster-depth target. Strict depth-writing
coverage is unchanged; neither plane is published to the production warp.
No-depth draws, other no-write comparisons, non-player ancestry, non-main depth,
unsupported subresources, stream output and pixel-UAV cases remain excluded.
The replay still uses exact draw arguments, original vertex/raster state and a
read-only EQUAL depth test, with OM/PS/blend/depth-state restoration.

This is still draw coverage, not a visibility oracle. The replacement PS does
not reproduce original pixel discard, alpha or stencil logic. Candidate metadata
states that limitation explicitly; matching final depth alone cannot resolve
every coplanar/alpha-tested case. The existing strict mask has similar limits.
No changes were made to AFW warping, DLSS, Community Shaders or their tuning.

Pair file format revision 2 retains the original four planes at indices 0-3
and appends `-readonly-mask.pgm` and `-readonly-player-depth.f32` (planes 4-5).
The same version-1 optional callback ABI still works; the OpenComposite DLL
needs no update. All six snapshots share sequence, eye, dimensions and copy
boundary. The 256 MiB per-bundle ceiling, single pending readback/writer and
nonblocking polling are retained. At 2578 square and RGBA8 color this writes
about 359 MB total for three bundles, versus 260 MB previously. Additional GPU
targets/readback and copies exist only during the opt-in diagnostic. Capture
can still cause a hitch and is not suitable for performance measurements.

`afw_body_pair_audit.py` reads both file revisions. Revision 2 comparisons show
native, strict mask (green) and candidate mask (cyan) separately, with red for
behind-final-depth and magenta for invalid/front. JSON reports candidate-only
and overlap coverage without calling either complete ownership.

### Verification and deployment

Release plugin/test builds pass (existing Main.cpp warnings only). Standalone
tests pass on D3D11 WARP and hardware, including strict/candidate separation,
no-write LESS_EQUAL rejection, EQUAL rejection both in front of and behind
scene depth, NPC rejection, restored state, untouched native color/depth, mask
and depth frame clears, six-plane cropped snapshot integrity after later clears,
and async completion/provenance metadata. Existing draw-hook/coexistence tests
also pass. The revision-2 fixture audit reports 91 depth matches and one deliberate
late occluder in both planes, as expected. Revision-1 live audit remains readable.

Skyrim was closed for tests/deployment. Backed up revision-4 SKSE, unchanged INI
and both run logs to `build_clean_vs/afw_backups/20260905-204353-body-pair-v5/`.
Installed only `Data/SKSE/Plugins/OpenCompositeInput.dll`; SHA256 verified:
`5A90442EF097DCCF2867389399DA023154E9C4A0F24F7D5E09ADE67D4D917726`.
OpenComposite remains `0A551D42301CA6FBF344140C9AF1531D5F59AFC24B121E2F45DB3F4F19562E79`;
INI remains `597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`.

Armed only `AFWBodyPair.request`. For the next run, keep hands **and sleeves**
visible against the scene for about 25 seconds, gently moving the hands as
comfortable. No exact phases, strafing or head-motion trigger are required.
Samples remain approximately 10/15/20 seconds after gameplay starts. Next check
is whether candidate-only pixels actually cover the missing sleeves without
including unrelated surfaces. Production integration remains deliberately pending.

## Revision 5 live result (September 6): excluded passes recover the sleeves

Capture: `BodyPair-20260906-050457-124232`. The request was consumed; samples
completed at 05:05:20, :25 and :30, then the probe disabled itself. All three
are left rendered-eye pairs at 2578x2578 with matching sequence, main-depth
identity and rectangles. Each has 14 third-person-player setups, 24 scoped draws,
18 strict depth-writing draws and six separately captured no-write EQUAL draws.
Zero unsupported draws, pair rejections, attachment failures, missing main-depth
identities or non-main-depth rejections. No new request has been armed.

| Sample | Sequence | Strict pixels | Candidate pixels | Candidate-only pixels |
| --- | --- | --- | --- | --- |
| 0 | 1304 | 330261 | 336123 | 5862 |
| 1 | 1676 | 354075 | 693029 | 338954 |
| 2 | 2048 | 439309 | 733157 | 293848 |

In all three samples the candidate contains all strict pixels, and all covered
pixels in each plane agree with final depth within the existing analysis-only
tolerance. No front/behind or invalid-depth classifications. OC jitter is zero;
native color is DXGI28/OpenVR gamma. This remains an AFW-only dataset, not a
validation of alignment under DLSS jitter or mixed render/output resolutions.

Visually inspected **all three** native/strict/candidate comparison PNGs. The
candidate-only area in samples 1 and 2 covers the previously omitted sleeves,
while both masks follow the hands and exposed forearms. Sample 1 also has a
nearby NPC behind the hand, visible through the finger gap and unmasked. The
scene remains unmasked in these views. Sample 0 has little sleeve visible and
correspondingly little additional area. Thus the six no-write EQUAL player
passes really do supply the missing clothing coverage in this run; the earlier
blanket depth-write requirement was incomplete. It would be incorrect to treat
every no-write draw as transparent or to apply that requirement unchanged to
the production player-ownership source.

This validates the observed hands/arms/sleeves, not every equipment type, shader
family, alpha-tested material, late occluder or valid-empty state. Do not claim
universal completeness or a fixed production warp from this capture. No native
skipped-eye oracle was generated, and production AFW/DLSS are unchanged.

### Next implementation boundary

The current BodyPair callback is explicitly capture-only; simply publishing
one of its texture pointers to the old bridge would bypass the verified timing
contract and cease working after the probe's three samples. The old
`CachePreFPDepth` entry point checks format/size and chooses the cache slot after
`CacheFrame`, but has no producer sequence/eye/coverage-status contract. A
per-frame player mask therefore needs a separate versioned production handoff:

- explicit producer sequence, rendered eye, depth identity, dimensions/rect and
  lifecycle/coverage status (unavailable, partial, valid-empty must not collapse);
- render-lifetime collection independent of the one-shot capture timer/writer;
- final visibility resolution from matching player raster depth and main depth,
  retaining the known alpha/stencil and other-shader coverage limitations;
- copy into the same eye/generation as its native color/depth, with stale,
  wrong-eye, wrong-resource and mismatched-resolution rejection;
- no fallback to the already-invalidated depth-target-size body classification;
- regression tests for frame transitions, empty coverage, both eye parities and
  native scene/state preservation before any production deployment.

The new mask is input validation work, not a substitute for correcting the warp's
source selection, visibility, color/depth/MV consistency or upscaler phase. Those
remain separate steps. This turn only audited the capture and recorded these
findings; no DLL/config changes, production activation or rearming occurred.

## Runtime integration v1 (September 6, 05:36): deployed for isolated AFW test

User authorized continuing after revision-5 coverage validation. Replaced AFW's
depth-derived player-mask input with the live player-lighting collector; no warp
shader, pose/MV calculation, DLSS implementation, render-skip rule or INI setting
was changed in this step. No Community Shaders change or dependency was added.

### Handoff and lifetime

- New optional synchronous SKSE export `OCUAFWResolvePlayerMaskV1`, with a separate
  version/size-checked request/result ABI (both 56 bytes). Existing 720-byte bridge
  and capture-only ABI are unchanged. Request carries sequence, native rendered
  eye, original main-depth identity, full-resolution R32 final depth and exact
  eye-half rectangle in **render-depth** pixels.
- Runtime collection is independent of one-shot capture completion/deadline. It
  is enabled by the existing gameplay `afwRenderSkipEnabled` control; therefore
  this first integration targets AFW render-skip mode. A forced-full-native
  diagnostic frame or AFW-with-skipping-disabled does not publish this runtime
  mask yet. Future oracle-capture work must account for that limitation, not
  silently compare a different input path.
- Every new sequence clears coverage. Disable/menu transitions invalidate the
  frame; re-enabling cannot resurrect it. First/third-person ancestry is walked
  live. Observers remain installed but inert while disabled (the prior one-shot
  detach could not safely resume observing). Detailed target observations and
  readback/writer activity remain opt-in capture-only.
- Resolve checks immediate context, sequence, native eye, original depth identity,
  actual main-target dimensions, full R32 depth description/device and exact
  rectangle. A submitted frame is sealed against late geometry callbacks.
- `Unavailable`, `Partial`, `Ready`, `ReadyEmpty` are distinct. ReadyEmpty requires
  a healthy observed main-lighting setup, live player roots and no player draws.
  A player setup without observed accepted draws, unsupported draws, missing
  identity or observer failure is not an empty mask. Partial packets are rejected.
  Failure bits: 1 missing roots, 2 missing main setup, 4 unsupported draw,
  8 observer attachment failure, 16 missing identity, 32 deferred-context draw,
  64 player setup without accepted draw. Status is scoped to player LIGHTING
  coverage; it does not assert universal material completeness.
- GPU-only union of strict and no-write EQUAL coverage is checked against final
  main depth at the same texel. No dilation, scatter, filtering or readback.
  Nonfinite/clear depths fail; tolerance is `2^-23` in device depth, bounding
  R24 quantization/float conversion, not the looser `1e-6` analysis threshold or
  a world-distance cutoff. All three revision-5 samples retain all their covered
  pixels: maximum observed error is `3.3527612686157227e-8`.
- Result owns one COM reference, released by OC on every return path. OC validates
  the response and copies only that eye rectangle immediately after its successful
  native `CacheFrame`, using the existing generation/slot selection. Other output
  texels are undefined and never consumed. Invalid or skipped-eye data clears the
  mask-cache flag; it never falls back to the known-invalid pre-FP depth mask.
  Existing MV-residual fallback remains available when semantic coverage is absent.
- Rate-limited OC `AFW PlayerMask v1` logs identify activation, sequence, eye,
  status, usable flag, HRESULT, strict/prepassed draw counts and failure flags.

### Verification and limits

Release builds pass. `OCUAFWBodyProbeTests` passes on WARP and hardware with the
runtime path added: both eye crops, strict-only and prepassed-only coverage,
late-depth occluder removal, valid-empty/no-player transitions, unavailable and
partial rejection, stale/wrong-eye/wrong-identity/wrong-region/version/format
rejection, enable/disable/menu transitions, cached-generation survival, and
runtime continuation after capture completion. Tests verify unchanged native
color/depth and final-depth input, restored native PS/OM, and non-null saved CS
SRV/constant-buffer bindings. Previous six-entry observer/runtime table-switch,
legacy-hook coexistence, scope/ancestry and asynchronous paired-capture tests
remain green. DLL export presence verified with llvm-objdump.

This is NOT yet a live quality/performance validation. Original material PS
discard/alpha/stencil and non-lighting player shaders remain known limitations;
the three captures only establish observed skin/sleeve coverage. Existing stereo
source-selection, temporal/spatial warp heuristics and mixed-resolution DLSS
phase issues are intentionally untouched.

### Deployment / next run

Skyrim was closed. Backed up both installed DLLs, INI and both SKSE logs to
`build_clean_vs/afw_backups/20260906-053641-player-mask-v1/`.
Built OC from the isolated **deployed** source tree, not the main tree's unshipped
warp/scatter experiments. Mirrored only the compositor handoff and contract into
that tree. SHA256 after installation:

- `openvr_api.dll`: `E54665FF8144DC7C44B3AE48A98EEDC5065561429A5A15EEEC6296216BF03A7D`
- `Data/SKSE/Plugins/OpenCompositeInput.dll`: `5B439B2A42CC58E6A7F1C4B1F0BD0FE8861BF4E23051FF38CC3A16103B8CC4F3`
- unchanged `opencomposite.ini`: `597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`

AFW-only, DLSS/DLAA/FSR/ASW off, capture disabled; no request file armed.
Next: normal untimed play, moving hands against scenery while stationary,
strafing past an NPC/tree, stopping/starting, and lowering/raising hands out of
view. Check hand holes/flashing, surrounding-world wobble and GPU cost. On run
completion first verify runtime mask activation/acceptance for both native-eye
parities in logs before attributing visual differences to this change. Preserve
the old captures. No commit or push was made in this step.

Follow-up: [AFW-player-routing-20260906.md](AFW-player-routing-20260906.md)
records the subsequent shader integration, synthetic regressions and v2 test
deployment. Runtime v1 mask publication itself was left unchanged.
