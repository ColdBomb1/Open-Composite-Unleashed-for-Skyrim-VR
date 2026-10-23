# V34: event-driven native runtime readiness

**Superseded after live failure:** both startup and reload remained at evidence
0xb. Contrary to the original reasoning below, Input's Utility eligibility gate
created a circular dependency. V35 fixes it and replaces the test fixture that
bypassed the gate. See `AFW-v35-depth-readiness-20260911.md`.

V34 implements the user's request to replace fixed startup waits. Input's current
V2 control path now uses observed renderer readiness instead of a 10-second
warm-up plus 8-second priming timer. It is deployed; live startup/load validation
is pending. This does not establish instantaneous startup or crash-free loading.

## Qualification

The compositor already publishes eligibility and a renderer-domain epoch. Input
first requires Setup on the compositor control thread and immediate context,
with the current sequence/depth identity and all six original draw trampolines.
Only this witness permits persistent technique/Fog ownership and hook priming.
Foreign loading workers cannot claim this readiness path.

Activation then requires two consecutive completed frames containing:

- The renderer witness above.
- Installed technique/final-color hooks, published lifecycle callbacks, matching
  technique/Fog owner and context, and active native compute callbacks in gameplay.
- An original current-frame scene-depth clear and successful native scene-depth
  work on that same context and depth resource.
- Completion of the original `ISCopyDynamicFetchDisabled` final-copy scope.

The last boundary is the world/UI composition boundary established in V28–V30.
Final scope hooks now observe during priming; native color-retention decisions
remain subject to existing active-state guards. Scene-depth work is available
before native-material activation, so qualification has no circular dependency.
These are CPU-observed rendering events, not GPU idle/completion. No GPU wait,
second world-color render, benchmark, capture, or per-draw readiness allocation
was added. Context type is queried once per witnessed context per frame.

Missing evidence resets the consecutive-frame count. Duplicate sequences do not
advance it. Gaps, domain changes, loading/ineligibility, thread changes and faults
revoke qualification as applicable. Existing same-domain menu recovery can reuse
initialization only after OC certifies fresh native pairs. Frame contents and
hands visibility are invalidated separately. Active rendering retains its existing
per-frame tuple validation; startup evidence does not replace those checks.

State logs use `waiting_renderer` and `waiting_pipeline` and report newly observed
bits: renderer=1, pipeline=2, depth=4, finalCopy=8 (all=0xf). Logs record state
changes and new evidence rather than every frame. Missing prerequisites leave V2
waiting, with no elapsed-time fallback.

The old V1 ABI retains timed compatibility because it has no renderer epoch.
Installed OC V33 negotiates V2. Explicit diagnostics retain their own schedules
and precedence. V33's packaged bytecode avoids user-side compilation of the seven
core shaders; other helper/Community Shaders work and driver object creation are
separate. See `AFW-v33-precompiled-core-20260911.md`.

## Verification and deployment

- Input Release build passed; existing compiler warnings remain.
- Lifecycle: 83 checks covering missing evidence, elapsed time, consecutive frames,
  duplicates, gaps, wraparound, menu recovery, domains and faults.
- Actual Input rendering-core integration: 1,466 checks each on hardware and WARP
  with the D3D debug layer. Coverage includes foreign/deferred contexts, missing
  originals, wrong sequence/identity, stale depth clear, final boundary, visibility
  invalidation, diagnostic precedence, and no diagnostic callbacks from control.
  Readiness fixtures model callback outputs; they do not execute Skyrim hooks.
- Existing depth-provenance source-wiring suite: 15 tests passed.

Logs and receipt: `tests/artifacts/v34-readiness/`.
Input was backed up and deployed to game and Vortex with Skyrim closed. SHA256:
`EB9F43A5D6686F2EEC9A55245DD27E730DC5661DE802F338F796F6125DA3B01C`.
Backup: `build_clean_vs/afw_backups/20260911-043452-readiness-v34`.
OC V33, INI and Community Shaders settings were verified unchanged. V32 NPC
history-edge repair and V30 UI rendering fixes remain in the installed code.
No new capture marker was armed.

Next live check: start and load a save normally; check when correct hands/UI and
NPC rendering become available, then load a save again to exercise revocation and
requalification. No fixed waiting interval is required. Inspect Input readiness
state/evidence logs and OC activation/domain receipts after the run.
