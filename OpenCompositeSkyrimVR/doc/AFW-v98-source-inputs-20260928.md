# V98: hand ownership and original UI geometry capture

Status: built, offline checks passed, installed for one combined native reference
run on 2026-09-28. Live results are pending. This is not a performance build or
promotion of the finished-eye prototype.

The intended architecture remains one physical source eye through world and
postprocessing, followed by partner reconstruction without fresh native partner
depth, hands, or stereo UI. V97's visibility test is insufficient for that change:
the saved V96 inputs include UI in finished color and lack semantic hand coverage
and the original geometry placing menus in the scene. Another identical V96
capture would not provide those inputs.

## What is recorded

With both `afwSourceCanvasTest` and `afwSourceInputsTest`, the native expanded
producer retains V96 R3's allocation/crop/FOV correction. Three bursts each
contain four consecutive stereo pairs. The first two require gameplay; the last
requires an open menu. They become eligible at 8, 22 and 36 seconds after the
first ready gameplay frame, and additionally require a qualified current final
world/UI boundary. The epoch starts without requiring that boundary so boundary
collection cannot deadlock itself. The recorder stops after 120 seconds.

Each eye records finished color, depth, raw per-eye-UV motion, pre-UI finished
world, assembled UI, renderer matrices and camera position. Gameplay also
requires the existing player LIGHTING ownership collector and its final-depth
visibility resolve. Coverage status, strict/prepassed/unsupported draw counts
and failure flags accompany the R8_UINT mask. This mask certifies only the
observed player-lighting contract, not every possible player material. Menus may
explicitly lack a mask because the collector suspends there; none is fabricated.
Previous VP and current/previous renderer position adjustments are also saved.

`UIProducerCapture.request` independently arms two menu frames, selected after
two seconds of menu stability and consecutive final-UI resource qualification.
The collector identifies the exact assembled UI texture from the previous
original final composite, then observes draws writing that texture with the
same main depth resource. Same-sized world targets do not match. It records:

- Original VS/PS bytecode and input-layout descriptors, retained through opt-in
  device creation hooks, with a 128 MiB process-wide metadata budget.
- Original direct draw arguments, vertex/index buffers and offsets, constant
  buffers/ranges, pipeline state and raw pixel texture inputs.
- Full world-before-UI, assembled-UI and world-after-UI snapshots at the original
  final composite. The original draw executes exactly once.

Geometry slots 0-31 and buffers up to 16 MiB are supported in this opt-in mode.
Unsupported extra shader stages, predicates, indirect draws, missing bytecode,
changed UI identity, oversized geometry or exhausted budgets stop the collector.
Raw texture omissions are recorded explicitly. This data does not yet certify
complete UI reconstruction, arbitrary materials, compute-produced UI, or all
upstream raw menu generation. No shader is rewritten by this collector.

At most one menu bundle (512 MiB payload) and one source burst are pending in
their respective collectors. GPU reads use event fences and nonblocking maps;
disk writers receive CPU bytes. These extra copies/collection and expanded
native stereo make this run unsuitable for FPS comparison. Both native eyes
remain rendered to supply references; this is not the proposed shipping policy.

## Checks and startup corrections

Release OC and Input builds passed. The final menu/producer suite passes 82,050
checks on hardware and 82,050 on WARP, including larger buffers in nonzero IA
slots, immutable pre-draw geometry/constants, raw menu images, exact resource
qualification, original blend equivalence, asynchronous completion after closing
the menu, missing-shader rejection, and unchanged bindings after failure.

The source recorder passes 54,508 checks across hardware and WARP with legacy
three-plane, six-plane gameplay and five-plane menu bundles, R8 row pitches,
eye/frame identity, depth extraction/state preservation and delayed boundary
readiness. D3D debug reports no warnings. Existing body ownership tests pass on
both drivers; UI layer tests pass 50,337 hardware and 49,756 WARP checks.

The pre-install production-DLL parser check initially blocked deployment:

- `Set-AfwTestConfigText` did not recognize an empty `[]` section, so an older
  supersample value could survive the test override. Empty sections now match,
  with preservation/idempotence regression checks.
- The logger used a translation-unit global stream before its constructor could
  run. Later construction could lose early Config logs. A stream constructed on
  first use, retained until the existing shutdown close, removes link-order
  dependence. The corrected production DLL now logs and verifies every expected
  configuration value. No game files changed on the failed precheck.

Evidence and rollback files: `tests/artifacts/v98-source-inputs/`. The old initial
parser-failure directory is retained; `deployment.json` points at the successful
parser evidence. GPU test fixtures are identified by their saved logs.

Auditors:
`tests/audit_afw_source_canvas_capture.py` supports schema 96 and 98, checks source
projection/crop plus world/UI blend identity and mask status. The separate
`audit_afw_ui_producer_capture.py` checks saved draw inputs and the final blend;
neither asserts that the mono renderer is complete. The producer auditor passes
the final synthetic hardware fixture with maximum blend error 0.1373/255.

## Initial installation (superseded by R2 below)

Installed backend SHA256:
`2964fb0d1c9c08bb6584ff608e76e921ccd48716b62c0070e0e04b0179fdb34c`.
Input in game and Vortex:
`752d27a0dbbc6c68b06cdfcbba36eee85dfbcdf7b12edc77fc9d0ff0952b7032`.
Test INI:
`b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8`.
AFW reconstruction, upscalers and VRS are off for reference collection;
supersampleRatio is 0.70. No CS shader files, engine experiment settings or
shader caches were changed. The one-shot UI producer marker is armed.

Load the usual outdoor save. For roughly 40 seconds strafe and move visible
hands/weapon; moving NPCs in view are useful when convenient. Open Journal for
about 30 seconds and gently move the head. Close Journal, allow another 10
seconds, then quit. There is no benchmark phase change or deliberately blank
eye. Brief capture hitches may occur.

After the run, inspect both `AFWCaptures/SourceInputsV98-*` and
`AFWCaptures/UIProducerV98-*`, their completion/failure records and runtime logs.
Audit the pixel/matrix/mask/geometry contracts before using them for replay.
Restore exact V93 backend, V88 Input and pre-test INI with
`tests/restore_afw_after_v98.ps1` when ending reference collection. That INI
includes the user's earlier DLSS setting. The script verifies hashes, preserves
captures and refuses to overwrite intervening changes.

## First live run and R2 correction

The September 28 run from 18:32:39 to 18:34:39 captured zero frames. Outdoor
readiness began at 18:33:13.880; Journal opened at 18:33:54.520 and remained open
until 18:34:26.113. The user performed the requested sequence. The UI request
remained unconsumed, and neither capture directory was created. This run supports
no image-quality or performance conclusion.

The capture observer incorrectly depended on production AFW runtime/technique
readiness, although this native-reference configuration intentionally disables
AFW reconstruction. R2 removes that startup dependency. An opt-in Submit witness
identifies the real render thread, immediate context, main depth identity and
sequence without activating AFW. The observer requires the next frame's sequence,
matching resources and all original draw hooks. Loading clears readiness; another
thread cannot claim an established owner. This grants no suppression permission.

The source recorder now creates a startup receipt immediately. Witness,
world/UI-boundary and waiting-state transitions leave diagnostic logs even when
no burst completes. These receipts are explicitly incomplete and are not frame
capture evidence.

R2 Release builds passed. The expanded menu/producer regression suite passes
82,063 checks on hardware and 82,063 on WARP, including native startup with AFW
inactive, stale/future sequence rejection, worker-thread rejection and loading/
reload requalification. The source capture suite passes 54,508 checks across
hardware and WARP with no D3D debug warnings. The production DLL parser verifies
all 17 test settings before installation without initializing VR.

R2 was installed at 18:42:06. Authoritative receipt:
`tests/artifacts/v98-source-inputs/deployment-r2.json`.

- Backend: `2ec46b4d33b5eaf8c3092fb8f41ad628d36a5247e047faeb8437536e03f6f7c4`.
- Input (game and Vortex): `6127548c142824b649c47d8a043d23c83a8896e3c2b8e857c7ce8149158606c1`.
- INI unchanged: `b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8`.

The failed run's logs, original deployment receipt and installed hashes are
preserved in `tests/artifacts/v98-source-inputs/run-20260928-1832-no-capture/`.
R2 binaries, test evidence and source snapshots are under the adjacent `r2/`.
Original V93/V88 and pre-test INI backups remain unchanged; the restore script
selects the R2 receipt when present and still restores those accepted baselines.

Pending: repeat the same combined outdoor 40-second / Journal 30-second / final
10-second run. Both views remain native and there is no benchmark phase change.
Audit both live capture bundles before attempting source-only hand/UI replay.
R2 has not yet been validated in the headset.

## R2 live failure and R3 correction (current installation)

The 18:53 run created both recorder directories but saved no frames. Source
capture has only `recorder-started.json`; UI producer capture consumed its marker
then wrote `menu_observer_hook_unavailable`. The user again performed the outdoor
and Journal sequence (outdoor ready 18:54:07, Journal 18:54:55-18:55:30).
Raw receipts and runtime logs are frozen under
`tests/artifacts/v98-source-inputs/run-20260928-1853-no-frames/`.

Two startup assumptions were wrong:

- Native Submit initially ran on thread 116388, then switched to gameplay thread
  59860 at sequence 805, using the same immediate context. R2 permanently bound
  the first owner and returned RPC_E_WRONG_THREAD thereafter.
- The hook result logged draw=true and scopes=true, but the combined check still
  failed. Its remaining dependency was the compute observer. Producer mode's
  dispatch callbacks immediately return without recording anything, yet failure
  of that unused observer stopped the producer and paused the separate final
  world/UI boundary observer as well. The low-level compute attachment failure
  was not logged; its precise cause is not established by this run.

R3 makes Submit authorization frame-scoped. Only a validated newer Submit can
transfer ownership; a draw/setup worker cannot claim it, and stale or foreign
same-sequence submissions cannot steal or revoke it. Context/depth identity,
next sequence and all original draw trampolines are still required. The menu
collector resets UI identity qualification after a handoff. Completed GPU copies
may drain on the new owner of the same context; incomplete selected frames stop
explicitly. A worker visiting SetupGeometry first cannot consume the renderer's
capture update attempt.

Raster producer collection no longer requests or depends on a compute callback
that does no work. Metadata explicitly reports compute_producers_observed=0.
Legacy capture retains its compute requirement. Optional producer failure no
longer pauses a healthy independent final world/UI boundary subscriber. Hook
failure logs now identify which dependency failed and are limited to transitions.
This changes collection plumbing, not Skyrim effects or rendering policy.

R3 Release build passes. Menu/producer tests pass 82,081 checks on hardware and
82,081 on WARP with the D3D debug layer. New cases exercise loading-to-gameplay
thread migration, same-frame and stale-submit rejection, sequence wrap, UI
requalification, refusal to transfer incomplete frames, and the raster/legacy
compute dependency distinction. Existing pixel/blend and frozen-input checks
remain passing. No usable live V98 source/UI data exists yet; no one-eye quality
or performance improvement is inferred from these tests.

Installed 19:04:48, receipt `tests/artifacts/v98-source-inputs/deployment-r3.json`:

- Input (game and Vortex): `97a17cd2fbf217e6bb814434bcf68152479734fac3c265e5071a4a3e82443e8e`.
- Backend and INI retain their R2 hashes and configuration parser evidence.
- The UI request is rearmed. Accepted baseline rollback files are unchanged;
  the restore script prefers the R3 receipt, then R2, then the original receipt.

Repeat the combined outdoor 40-second / Journal 30-second / final 10-second run.
No phase change or deliberately blank eye is expected. R3 live capture remains
unverified; inspect actual frames and both completion/failure records first.
