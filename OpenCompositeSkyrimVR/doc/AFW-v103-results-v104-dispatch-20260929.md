# V103 results and V104 original-draw dispatch repair

## V103 capture: compact allocation exercised; second window incomplete

The 03:40 run used the compact allocator: the log records `compact=1`, and all
eight committed eye images contain `sourceCanvasCompact=true`. The recommendation
was 3508x2619 and the game's actual per-eye source was 3594x2683. Both displayed
crops remain 2554x2554. Compared with the old actual 3830x2758 source, this is
8.7137% less source area, with the original angular density, near coverage and
two-percent color guard. This is not a measured reduction in GPU time.

The first four-frame window is complete: eight source-eye images, 100 original
player lighting draws, 248046 retained vertices per frame, matching GPU stream
counts and no overflow. Renderer FOV error is below 4e-7; world/UI composition
has zero pixels beyond the audit tolerance. The second window failed during
sequence 1989 with `hand_geometry_unsupported_stage_or_predication`, after 25
accepted draws. No second-window source/geometry result is certified.

Evidence is in `tests/artifacts/v103-reconstruction-quality/run-20260929-0340`:
1643 raw files (1,699,277,323 bytes) are hardlinked and SHA256-manifested, alongside
the three logs, deployment receipt and user's completion report. Accepted V93
backend, V88 game/Vortex Input and exact original INI were restored and verified
at 03:45:00 -04:00 before offline work. The full capture remains failed.

The audit/replay tools now accept an explicit `--completed-prefix` selection.
It checks only independently committed first-window data, preserves failure
provenance, and never invents the full-run receipt. Full-capture mode still
rejects this run; both auditor and replay reject an uncommitted prefix. Five
negative cases are recorded in `prefix-rejections`. This avoids requiring a
repeat merely to obtain the first window again.

## Offline reconstruction from the completed window

Current-real plus previous-real world reconstruction and retained player
geometry replay pass on the new grid. Current native partner images remain
CPU-only references. With original mesh/shader/bone resources withheld and
forbidden target inputs poisoned, all eight output planes are byte-identical.
Missing stream and wrong sequence are rejected. Hardware and WARP report no
D3D warnings; their geometry-color coverage differs by 156 and 27 pixels,
with common RGB MAE below 0.03/255. This is not native pixel identity.

The existing optional player repair reduces unknown pixels inside the native
player masks from 270 to 6 across the two views. All 264 estimates match reference
depth within tolerance; six have an RGB error above 30 in at least one channel.
One additional estimated silhouette pixel lies outside the native player mask
and has wrong reference depth. Known color and player shape remain unchanged.
No new repair shader was introduced for this run.

Unrepaired composite world unknowns total 65057 across both views. Remaining gaps
are visible around foliage and disocclusions. These are different views/poses
from V102, so counts cannot establish an allocation-induced quality improvement.
The missing second window also prevents motion-quality acceptance. No new live
warp, world inpainting, native-partner shortcut or performance claim is made.

## Dispatch bug and fix

The discovered draw observer guarded forwarding/replay, but the six fixed
MinHook entry points did not honor that guard. Ordinary fixed-hook dispatch
also did not establish one. A pipeline change can make D3D forward through a
second hooked entry. With retained geometry bound, a second observation sees
the recorder's own temporary GS and mistakes it for an unsupported game stage;
a nested after-callback can also end the outer stream lease prematurely.

A local D3D reproduction of that forwarding chain fails with the exact V103
error before the fix. That proves the dispatch defect, not the exact cause of
the live failure: the old failure record omitted the rejected call's stage
identity. V104 records stage flags, draw arguments, geometry identity, stream
lease state and observer depth if a genuine rejection recurs.

`AFWDrawScope.h` supplies one thread-local guard shared by `Issue`,
`ObservedDraw::Replay` and `DrawObserver`. Each fixed entry first forwards nested
calls unchanged, before counters, capture, rendering policy or mask replays.
The outer hook alone owns before/after observation. Guard lifetime ends before
the outer post-draw collectors run. No original game draw is omitted, replayed
twice or assigned a different eye by this change.

Validation:

- Forwarding reproduction passes hardware/WARP: one observation, one physical
  draw, outer stream remains bound until its owner ends it, GPU count is three.
- Hand-capture suite passes on both devices, including genuine game GS and
  predication rejection with original state preserved (272/270 checks; polling
  contributes to the count).
- Draw-detail suite passes 133 checks per device, including all six API forms,
  original arguments, scope unwinding and unchanged pixel output/profiling.
- Native scene-depth routing passes 21535 checks / 8664 exact depth pixels per
  device, with actual discovered-hook before/after routing and 38 callbacks.
- Release Input build succeeds. Existing unrelated compiler warnings remain.

## V104 deployment and next run

`tests/deploy_afw_v104.ps1` installs the repaired Input in game and Vortex, the
exact V103 compact backend and exact V103 reference INI. It validates rollback
hashes and the production config parser before mutation. Deployment is only
confirmed by `tests/artifacts/v104-draw-dispatch/deployment.json` and matching
installed hashes. `tests/restore_afw_after_v104.ps1` restores V93/V88 and the
exact original INI after capture preservation. No shader-cache reset is needed.

Load the usual outdoor save with hands/weapon visible. Stay in place for about
15 seconds, then move the hands and strafe/turn for another 25 seconds. Quit
normally. No mode/phase switch is expected: this is native reference capture,
not a new runtime warp or a performance comparison. Report new clipping,
missing parts, changed FOV or crashes.

Afterward, archive logs/raw data before restoring. Require the V104 dispatch log,
compact allocation witness, both source-window receipts and the eight-frame
geometry receipt, with no failure. Audit and replay the moving window using
strict current/history visibility and existing player repair. Do not repeat
already validated first-window experiments without new evidence. Source-only
world disocclusion, runtime world/player/UI integration and full one-eye
ownership remain unfinished. Only then compare settled native/V93/new AFW at
equal displayed resolution with all expanded rendering and reconstruction costs.
