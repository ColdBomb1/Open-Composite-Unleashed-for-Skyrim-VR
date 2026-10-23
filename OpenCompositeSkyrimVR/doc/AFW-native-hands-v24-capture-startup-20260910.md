# V24: repair passive depth-provenance recorder startup

## V23 run result

The user's 08:39-08:41 run consumed the request but saved no frame samples.
Logs prove the persistent native-hand path was active for nearly two minutes;
test duration was adequate. Archived evidence and limitations are in
`tests/artifacts/v23-depth-provenance-startup/README.md`.

The old recorder pinned its owner on an ineligible startup call. A later render
thread could never reach capture selection or timeout reporting. A small
regression reproduced exactly the capture.txt-only failure against v23 and
passes with this correction. The live v23 log did not record the recorder's
thread ID, so the precise live exclusion is not proven. A startup domain that
never qualified was also unreported indefinitely; both failure modes are fixed.

## Changes

- Separate CPU request discovery from GPU ownership. A nonblocking atomic gate
  serializes startup bookkeeping. Only eligible, valid immediate-context frame
  control claims the GPU owner. Ownership never transfers after that claim.
- ObserveDraw, FinalDepth and Poll cannot claim ownership, including premature
  calls before request discovery. Foreign-thread GPU entry points remain inert.
- An absent marker becomes inert across all threads after one check.
- Record discovery and owner thread IDs, eligible domain descriptor, context
  type, predication, and rejection reasons in `startup.txt`.
- Save the first eligible-but-invalid domain rejection immediately, so quitting
  before the startup deadline does not lose that evidence. This is at most one
  additional small receipt write, not recurring per-frame disk I/O.
- Add a 180-second startup deadline with failure and zero-sample schedule
  receipts. Existing two-sample schedule (10/12 seconds after eligibility),
  65-second GPU lease, 16 MiB payload/sample cap, async disk payload writing,
  nonblocking GPU readback, and no-Flush rule remain unchanged.
- Publish compositor context/sequence for draw observation only after owner
  qualification. Log owner claim, selected/completed counts, and capture failure
  transitions, not every frame.

No changes to AFW warp equations, history rejection, native hand rendering,
parallax, UI/menu policy, DLSS, or world-render skipping. No extra real world-eye
render is requested. The temporary menu fallback is still not a final solution.

## Verification

- Old startup-thread regression fails against v23 and passes the new header.
- Hardware + D3D debug: 262,436 checks passed, debug clean.
- WARP + D3D debug: 262,436 checks passed, debug clean.
- Fixtures under Temp:
  `AFWDepthProvenanceTests-144860-2505536328` and
  `AFWDepthProvenanceTests-153716-2505538718`.
- New tests include premature GPU callbacks, discovery on thread A followed by
  two complete eye captures on render thread B, cross-thread absent-marker
  inertness, invalid-domain immediate receipt, startup expiry, and existing
  post-claim foreign-thread rejection.
- Source-wiring + reader + parallax + world-stage suites: 78 tests passed.
- Curated isolated OC Release build passed; only compositor code rebuilt.
- Independent review checked startup concurrency, observer exclusions, both-eye
  final-depth submission, descriptor requirements, and unchanged rendering gates.

Header mirrors SHA256:
`7AAC8BA8C900D2909DCC66F6A21413E865018E404193837FF390498B51653EF4`.

## Deployment

SkyrimVR was closed. Previous DLLs and INIs from game/Vortex were backed up and
hash-verified under:
`build_clean_vs/afw_backups/20260910-native-hands-v24-capture-startup/`.

Only `openvr_api.dll` was replaced, in both game and Vortex staging, from the
curated `build_capture_review` output. Hashes verified:

- OC v24: `DB6D215A9EBE6283A5A916DFC8D451D27134C3C2AA47168C919812F3BDB8FE7F`
- Input v23 unchanged: `0A81FFE76239AB887A3809E5E206E5AD88B1CC018FF31D2B8CA7266C0FEEB7AF`
- INIs unchanged: `2940DA0B691DD00471B5901F89003B1CBDE2E8E64FD27D42B3D190C76D035CF3`

AFW/render skip/native scene depth/native hands remain on. DLSS/DLAA/FSR/ASW
remain off. No commit, push, Community Shaders or parallax configuration changes.

## Next test

Arm only `NativeDepthProvenance.request` before launch. Load the affected
parallax-ground scene, keep hands visible lower-middle against that ground,
hold still about 90 seconds, then quit and report completion. Exact timing is
unnecessary; avoid menus until quitting. No haptic/visual trigger is added.

Next inspection must check `startup.txt`, selected/completed logs, both sample
manifests and `schedule.txt` before calling the reader or claiming success.
Do not treat a consumed request as a completed capture, and do not infer a
depth conversion from a capture that has no producer data.
