# V53: eye reservation before depth — September 20

V52 measured native 9.900212 -> scene 6.931241 ms (29.9890% gross rendering
savings). All 48 native timing traces passed. Depth costs about 0.526 ms and
remains native. The player/depth boundary sees the previous compositor frame;
world sees its successor. An early consumer must not borrow the old eye.

V53 adds an explicit reservation owned by one native player-view token. The
backend chooses the upcoming frame and eye and returns both to Input before
depth. It leaves the previous submitted frame unchanged. The next compositor
Begin consumes the reservation once and uses its eye. World verifies that the
consumed sequence/eye matches, and player return releases the token. This is
an enabling controller change; depth suppression remains disabled pending live
handoff and shader/target qualification. No additional saving is claimed.

## Scope and failure handling

`OCUAFWEarlyEyeV1` is capability gated and restricted to the existing isolation
render thread. It adds reserve/read/release operations without changing the
existing read/select ABI. Duplicate reservations, foreign tokens, wrong ABI,
suspended state and unknown operations are rejected. A second frame advance or
suspension invalidates the reservation. Missing/extra native depth or world
calls, recursion, mismatched identities and missing release invalidate the
experiment. No depth has been removed, so failed qualification retains native
rendering. The controller does not change native camera indices, matrices,
shader code, render targets, or shared shadow maps.

Early ownership is exercised throughout the fourth diagnostic window. The
first three existing comparison/coverage windows retain the V49 rendering
policy. Shader fingerprint capture adds startup CPU work only at actual shader
creation, including cache loads; it does not compile shaders or retain bytecode.
`earlyEye=1` is opt-in and requires frame profiling. This is not production AFW
readiness or a promise that later depth suppression needs no recovery policy.

## Depth audit in the same run

On sampled native-timer frames, inspect bound VS/PS identities, Utility technique
and setup flags, main-depth identity, color target count, depth texture/view
shape/format, depth write/test state, GS presence and all six public draw kinds.
No GPU image readback or waits are added. Metadata groups are bounded to 96
per sample and overflow is explicit. Null/untagged shaders remain distinguishable.
Draw-observer nesting guards prevent counting forwarding calls twice. Current
public Utility draw entrypoints are discovered only while auditing; shader/entry
changes restart the diagnostic measurement using the existing epoch mechanism.
Utility setup/restore hooks preserve the installed chain and are checked before
each diagnostic player call. Other render threads do not share sampled state.

The audit is evidence, not shader authorization. In particular, a Utility
technique may serve shared shadow-map work. Bound records alone do not prove a
selected-eye shader's geometry, alpha-test, camera or depth-consumer contract.
Diagnostic GPU intervals now include audit-related CPU/scheduling overhead and
must not be used as clean depth timings or as savings. Keep V52's clean coarse
measurements and V53's separate untraced comparisons for their respective uses.

`tests/afw_early_eye_report.py` requires the existing full frame/benchmark report,
ordered reserve/depth/world/release records, exact GPU identity joins, a single
frame advance, balanced sample quotas and complete depth draw partitions. It
rejects missing, duplicate, out-of-order, mismatched, overflowed or mutating
receipts. It emits no depth ranking when invalid and never certifies suppression.

## Validation and deployment

Release Input/backend builds pass. Hardware and WARP debug tests each pass
9,216 per-eye pixel comparisons plus existing scope/state/timing tests, 1,000
reserved alternating frames, token/ABI/duplicate/missing-begin/interruption
cases, and actual bound D3D depth/shader audit, null-PS, aggregation, overflow
and unchanged-binding checks. All 118 Python tests pass. Integration with the
frozen V52 run uses explicitly synthetic early receipts: it joins all 48 GPU
samples and reproduces the ordinary comparisons unchanged. It is not live
V53 validation. Native entry-byte audit and old/new PE exports pass.

Five installed destinations updated: Input DLL and INI in game/Vortex owner,
and game openvr_api.dll. All 20 installed hashes verified. Shader files, shader
cache, CS DLL and rendering settings are unchanged. AFW preparation/generation
remain off; the benchmark intentionally blanks the partner during candidates.

Artifacts: `tests/artifacts/v53-early-eye/`.
V52 rollback: `build_clean_vs/afw_backups/20260920-v53-early-eye/`.
Live validation is pending. Use the same outdoor save/view for about 90 seconds
after phase switching begins, exit normally, and freeze logs. Run the new early
eye report, then use verified coverage to implement a restricted early depth
controller. No shader recompilation is expected.

Input SHA256: `6253546F0A8200CB5E08B7360432A75A69F9DA35A90885BA8B52D9FE42EFC50A`.
Backend SHA256: `519B78394A667FFD94961416A91B4BEB3BF0DFD35E11457C94606A282D370BD9`.
