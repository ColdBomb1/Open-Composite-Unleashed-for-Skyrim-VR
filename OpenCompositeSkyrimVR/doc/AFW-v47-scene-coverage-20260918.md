# V47 scene coverage and state checks — September 18, 2026

**Live result: failed before the first benchmark phase.** The DLL and all
controls matched deployment. No V47 GPU comparison is valid. The shared failure
message does not identify its source. V48 corrects a locally reproduced
immutable-binding-entry defect and adds specific diagnostics; see
[V48 correction](AFW-v48-scene-entry-discovery-20260918.md).
Frozen run: `tests/artifacts/v47-live-scene-20260918-112747/`.
The design and deployment record below describes the original V47 build.

V46 reached both accumulator scopes but showed no incremental GPU gain over
V45 and 29.5563% more PS invocations. V47 fixes two specific weaknesses in
the controller and collects the missing evidence in one session. It does not
claim to have explained the entire live regression or achieved a complete
one-eye frame.

## Changes

V46's indexed-helper wrapper bypassed V45 handling whenever scene policy was
selected for the frame. Actual scene ownership was narrower: only inside the
two world accumulator callbacks. V47 bypasses the old helper policy only while
the accumulator lease is active. Eligible world helpers outside those scopes
retain V45's guarded mono behavior. Unsupported or non-main-target work remains
native. New outside-eligible/mono/confirmed counters measure whether this gap
was exercised in the user's scene; its impact was not provable from V46's logs.

After a mono/layout transition, V46 invoked the native/CS state refresh again
and verified shader identity, but did not verify its selected-eye b7 bindings.
V47 checks the native stereo/cache result, then re-applies the already-approved
shader pair's eye constants if that refresh replaced them. Newer external
bindings are saved for restoration. The offline fixture reproduces this loss,
verifies both physical-eye images after repair, and checks the newer external
bindings survive release. This is not evidence that RC59 actually overwrote b7
during V46's live run; the new repair counter will distinguish that case.

An additional bounded diagnostic window compares the supported pair at helper
entry with its actual qualification at the observed draw, split by Lighting,
Effect, Water and Sky. It verifies eye bindings and native stereo/cache state
at observed mono draws. Invalid state disables the experiment and invalidates
the report. These detailed checks run after the benchmark, not in its timed
blocks. Ordinary ownership/transition checks and fallback handling remain part
of the timed implementation.

## One-session schedule

The installed configuration enables sceneScope and coverageAudit:

1. Native / corrected scene / corrected scene / native, 256 qualifying frames
   per block. Existing GPU render/submit and world pipeline/CPU measurements.
2. V45 / corrected scene / corrected scene / V45, another four blocks, to
   measure incremental benefit without comparing different launches.
3. Native / corrected scene / corrected scene / native, four diagnostic blocks
   with detailed coverage checks and no benchmark GPU query lease.
4. Release to native rendering.

Incomplete windows restart on actual control/shader changes. This is not a
fixed startup delay. Both physical source eyes alternate. AFW preparation and
generation remain disabled; blank-partner flicker is still expected during
candidate blocks. The third window uses receipt phases 40–43, distinct from
primary 0–3 and matched 20–23, so diagnostics cannot mix into the benchmark.

`afw_scene_eye_report.py` schema 3 supports the original V46 data and V47.
V47 requires the separate audit to finish, both eyes in all blocks, matching
scene/detail receipts, confirmed outside mono draws, no state failures, and
no detailed entry checks in benchmark blocks. It still exposes all matched
pipeline counts and CPU time even if GPU timing alone looks favorable.

## Validation and deployment

- Release build passed; existing Main.cpp/observer warnings remain.
- 94 Python tests pass, including the new audit ordering and integrity gates.
  Frozen V46 data still validates and retains its PS regression in the report.
- Eight hardware/WARP runs pass all four shader-family fixtures, with 8,192
  physical-eye pixel comparisons per run. Added cases cover outside-scope
  helper routing, replacement of eye constants, actual-draw validation, stale
  native cache rejection, and subsequent native stereo rendering.
- Compute/menu observer checks pass 49,222 cases on each driver.
- Game stopped; all 20 V46 installed hashes checked before deployment. Four
  Input DLL/INI destinations updated and verified; 16 controls unchanged.

Input DLL SHA256:
`E2F86AC2AB5D7899CC085727A86C9E23BB91E70D5DB761F67D796C3090953BB6`.
INI SHA256:
`B4606E0E07E5B2746F2177DCF9042E4D02F9A44FDE2241922655FF8CF84CB6E6`.
Artifacts and deployment manifest: `tests/artifacts/v47-scene-coverage/`.
V46 backup: `build_clean_vs/afw_backups/20260918-v47-scene-coverage/`.

No shader, shader cache, CS/OpenVR binary or OpenComposite setting changed.
Full hot-swapping remains deferred per the user's priority. The planned live
check was the usual outdoor save and same view for about 90 seconds. That run
has now failed as recorded above. Do not claim the PS regression is fixed
until valid matched counters and timings establish that.
