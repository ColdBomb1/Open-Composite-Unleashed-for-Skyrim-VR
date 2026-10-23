# V39 run results and V40 diagnostic correction — September 12

## Observed V39 result

Archived logs: `tests/artifacts/v39-live-attribution-20260912/`.
The untraced isolation ABBA passed after one shader/discovery restart: 546
accepted GPU samples, stable 37 VS/733 PS. Rendering was 10.498420 -> 7.711904 ms,
saving 2.786516 ms / 26.5422%. Combined interval 10.547781 -> 7.766071 ms,
saving 26.3725%. Native rendering blocks were 10.571380 and 10.425460 ms.
This independently reproduces V38's roughly 26.7% saving. Reaching 35% on this
run's baseline would require another 0.887931 ms before preparation/warp cost.

The detailed ABBA completed after a separate discovery restart. Its 35 complete
traces had eye counts 4/5, 3/4, 7/4, 8/0 by block. Strict attribution is INVALID:
phase 3 eye 1 has no traces. Existing acceptance thresholds were not lowered.
All available traces had valid balanced scopes and matching draw receipts.

Compute/final scope durations were all zero despite attachment initially
succeeding. Code investigation found `PauseNativeObserversIfIdle` revokes the
same primary callbacks V39 used, on the next OC control call while AFW is idle.
Those zero values are missing observation, not evidence of free postprocessing.
Before/after-world residual was also aggregated. Candidate-only preliminary
observations are preserved separately, with these explicit limitations; they
must not be presented as complete ABBA attribution or removable-work budgets.

## V40 changes

- ComputeReadObserver and FinalColorHooks have a dedicated profiler subscriber,
  separate from production and menu subscribers. Native/menu pause leaves it
  active. Explicit profiler pause, observer failure, or a profiler exception
  stops that subscriber; original engine/dispatch forwarding remains once.
- The controller verifies subscriber identity/liveness each diagnostic frame.
  Lost observation disables the detailed experiment and invalidates its report.
- The sparse sampler targets six started traces per eye per 256-frame block,
  balances the eye counts, and spaces accepted traces by at least 17 frames.
  During the diagnostic pass the OC timer is leased only for requested next
  frames. It drains while idle, avoiding the fixed-period/query-busy alias that
  starved one eye in V39. Readiness/discovery restarts reset quotas.
- Root time after RenderWorld returns is separately labeled `after_world`;
  `outside_world` now describes the residual before the world marker. Scope
  capture still starts at RenderWorld, so early depth/shadow/shared work is
  residual, not individually attributed. Do not claim full-frame ownership.
- Every stage reports observed entry counts. V2 reports missing observed
  categories as unknown (null), rather than a zero-cost estimate. Legacy V1
  readers warn that callback persistence/counts were not certified.

The normal isolation ABBA still runs first without detailed timestamps. No
additional second-eye rendering was removed by this diagnostic correction.
AFW preparation/generation remain off. No rendering shader, CS DLL, cache or
configuration change. Both measured ABBA passes return to native stereo.

## Validation

Release Input and OC builds passed with existing warnings. All seven core
shaders were reused. Hardware/WARP EngineEye tests each passed 1024 exact
per-eye comparisons, six Lighting variants, restoration, scope accounting,
overflow/mismatch rejection, event counts, and the one-query/two-frame-latency
sampling simulation reaching six traces for both eyes in all four blocks.

Hardware/WARP MenuBoundary tests each passed 49218 checks, including real
compute dispatch callbacks surviving both production and menu suspension,
profiler health, and explicit profiler pause. FinalColor engine-hook lifecycle
tests passed all 22 original Render/Dispatch routes plus profiler suspension,
exception isolation, and original-call-count tests. Twelve attribution-report
and thirteen existing isolation/engine report tests passed. OpenVR and isolation
exports verified. These tests cover the diagnosed failures; live V40 coverage
and retained costs remain pending.

## Deployment and next step

Input installed to game and Vortex: `0D383E707521DA9B59E653BF4D953A57B63DE52ADD4A4D602DD5ACDE3D2DD30D`.
OC installed to game: `10041BB0BEFE2ED8D8F799252AA3D46455DE4000064671110D7C866CF9B70558`.
Backup: `build_clean_vs/afw_backups/20260912-v40-attribution/`.
Receipt/build/test logs: `tests/artifacts/v40-attribution/`.
Game opencomposite.ini and both AFWEngineEye.ini files are unchanged.
VR.hlsli and CommunityShaders.dll hashes still match V38/V39.

Load the same save/view, stay roughly stationary for about 60 seconds, exit,
then archive the three SKSE logs. Run `tests/afw_attribution_report.py` and
require both eyes in every block, consistent receipts, scope sums and live
subscribers. Use the now-observed compute/final stages and before/after-world
residuals to select the next specific rendering optimization. Do not ask for
an identical repeat without a new concrete failure or implementation change.
