# V35: fix the V34 readiness deadlock

The user reported V34 never activated, including after reloading the save.
Preserved Input log: `tests/artifacts/v35-depth-readiness/v34-failed-Input.log`.
Both load attempts reached `waiting_pipeline` with evidence `0xb`: renderer,
pipeline and final-copy witnesses were present, but depth (`0x4`) was absent.
No activation was logged.

The cause was a circular dependency in Input, not shader compilation or a slow
renderer. `Hook_NativeUtilitySetup` enabled `nativeSceneDepth.utility` only when
`nativeMaterialTrial.Retain()` was true (or a separate timed depth trial retained).
Persistent Retain requires Active, while V34 activation required successful
Utility depth work. The compositor export allowed pre-activation work, but Input
never requested it. V34's claim that this path had no circular dependency was
incorrect. Its integration fixture directly incremented the issued counter and
therefore bypassed the broken game-hook eligibility gate.

## Correction

Input now uses a separate `RetainSceneDepth(context, sequence)` gate in Utility
Setup. Existing retained behavior is preserved. V2 priming additionally permits
depth-only Utility work after renderer AND pipeline witnesses, on the current
compositor thread/context/sequence. Warmup, missing pipeline, stale sequence,
wrong context, foreign workers and loading do not get priming permission.
Native material/color retention and visibility still use the existing Active
gate. The existing OC depth classifier and exact-once draw routing are unchanged.
No fixed delay, fabricated readiness bit, or second world-color rendering was
introduced. Successful depth work and final-copy evidence must still qualify
two consecutive frames before native activation.

## Validation and deployment

- Input Release build passed.
- Lifecycle suite: 83 checks.
- Hardware and WARP debug integration: 1,486 checks each. ReadyFrame now uses the
  same depth eligibility method and real NativeSceneDepthClient::Try path. A stub
  OC provider models acceptance and forwards once to a stub original; the client
  owns its issued counter. These tests do not execute Skyrim or certify GPU
  depth coverage. Added assertions separate priming depth from color permission,
  and reject wrong thread/context/sequence, missing pipeline and loading.
- A source-wiring regression checks Utility Setup actually calls this gate after
  readiness updates and before original Setup, instead of the Active-only gate.

V35 Input installed to game and Vortex with Skyrim closed, SHA256:
`06F5FD49C114441AA5E70EE4B0402A68A3D8BE74D20FE88D2024679B2154D596`.
Backup: `build_clean_vs/afw_backups/20260911-044243-depth-readiness-v35`.
Logs and full receipt: `tests/artifacts/v35-depth-readiness/`.
V33 OC, INI and CS settings verified unchanged. No capture marker armed.

## Live result

User: "that worked, also reloading worked". Preserved Input log and summary:
`tests/artifacts/v35-live-success/`. Installed Input hashes still match V35.
Initial qualification began 04:50:24.474 and reached Active at 04:50:25.249
(775 ms, including a transient reset). Reload qualification began 04:51:53.777
and reached Active at 04:51:53.919 (142 ms, including a transient reset).
Both activated with complete evidence `0xf`, resolving V34's missing-depth
deadlock. No runtime Faulted state was logged in this run.

These are single-run qualification intervals after eligibility, not total
save-loading duration or guaranteed latency. Startup/reload validation passed;
this was not a new controlled NPC-quality or GPU-performance benchmark.
