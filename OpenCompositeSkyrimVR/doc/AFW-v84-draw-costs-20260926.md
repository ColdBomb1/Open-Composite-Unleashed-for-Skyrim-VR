# V84: identify the expensive remaining draw groups in one run

V81 measured native 10.650120 ms and AFW 9.306661 ms, a 1.343459 ms net
reduction. Rendering alone saved 2.472603 ms. Native endpoint drift was 8.19%,
so this is not a precise cross-run regression against V79. V83's offline
ownership inversion produced correct pixels but inconsistent small gains;
it is not deployed. V84 makes no new speedup claim.

The next measurement subdivides actual issued draw work. Existing coarse
world/depth stages cannot identify which shader and output domains dominate
the retained cost. One combined native/AFW/AFW/native run now collects that
inventory, plus the existing compute, copy and final-processing details.

## Implementation and limits

The six observed Draw/DrawIndexed/direct-instanced/indirect APIs are wrapped
at their issued call, including routed native-player replays. Nested entry
and forwarding wrappers count once. Original arguments and draw calls are
preserved. No draw is suppressed or replaced by this diagnostic.

On excluded diagnostic frames only, the key records draw API, VS/PS/GS object
identities and RTV0/DSV resources. Strong COM references prevent address reuse;
they can retain those resources until process exit. Names and resource
descriptors are formatted after the comparison drains. The inventory does
not prove shader bytecode equality, all MRTs/view ranges, bound inputs, or
complete pipeline state. Unnamed shaders remain explicitly unnamed.
DrawAuto and deferred command-list contents are not individually observed.
Indirect argument values are not read back. Dynamic class instances reject
the inventory instead of silently conflating them.

Ordinary frames take a null-callback fast path. They issue no new inventory
queries or draw timestamps. Existing ordinary GPU endpoints, settling,
sampling quotas and diagnostic exclusions remain unchanged. On diagnostic
frames, metadata collection precedes each draw interval and remains inside
its enclosing stage; timings include marker/scheduling overhead and cannot
be treated as uninstrumented savings. Detailed exclusive child costs must
not be added to inclusive world/depth/final containers.

The new `game_draws` stage is bit 31 of the existing stage mask. Bounded stores
hold 2048 object identities, 768 draw keys, 1024 detail keys per frame and
16384 timestamp markers. Marker/readback storage is allocated once during
timer setup, not on the render-thread stack or per draw. Catalog overflow,
unresolved metadata, missing timing, and observed/timed count mismatches
invalidate attribution. They never suppress game rendering.

Input and backend DLLs must be deployed together. The comparison request
and log protocol remain `V79 native-afw-abba` / build V79; the deployment
receipt identifies both binaries as V84. The eight backend kernels, fused
depth/hand bytecode, installed shaders, caches, settings and rendering policy
are unchanged.

## Verification

- Release Input and backend builds pass; existing compiler warnings remain.
- Six draw APIs preserve exact pixels, nested wrappers count once, ordinary/
  foreign/deferred contexts stay excluded, and distinct/null shaders retain
  their identities: 67 checks each on hardware/WARP with D3D debug enabled.
- Timer/ABBA tests: 3827 checks each on hardware/WARP, including 1600 draw
  spans, 600 detail identities, top-bit GPU/CPU conservation, both capacity
  failures, ordinary-frame exclusion, and reset/reinitialization.
- Persistent native-hand integration: 1584 checks each on hardware/WARP debug.
- Python reports: 101 tests, including complete draw metadata, failure and
  missing-row rejection, names, indirect counts and ordinary-sample exclusion.
- Existing V81 reports are reproduced exactly before packaging.

The initial dense timer used oversized stack arrays and failed locally with
stack overflow. Storage now lives in a setup-time allocation and a compile
assert guards timer size. An old overflow fixture was also updated to exceed
the enlarged marker capacity. Initial failure records and final passing logs
are retained. Neither failure was deployed to the game.

## One user run

Load the usual outdoor save, wear the headset and keep a reasonably steady
view for about 90 seconds, avoiding menus/reloads during that interval.
Both eyes stay visible. Then exit and report completion. No cache clearing
or separate per-effect tests are needed. Occasional diagnostic-frame hitches
are possible; those frames are excluded from performance averages.

Capture with `tests/capture_afw_run.py tests/artifacts/v84-draw-costs native-afw`.
Run the five existing reports plus `afw_draw_cost_report.py`. Require valid
settled ordinary comparisons, stage/detail conservation, a complete V84 draw
ledger with zero failures and exact per-ID and total observed/timed counts.
Use shader names and render/depth output domains to rank remaining work, then
inspect the actual producer/consumer code before changing any render policy.
Unknown coverage or names must remain explicit.

Deployment evidence: `tests/artifacts/v84-draw-costs/`.
Backup: `build_clean_vs/afw_backups/20260926-v84-draw-costs/`.
All three DLL destinations are backed up before the first overwrite because
the two Input destinations may be Vortex hardlinks. Twenty-nine other tracked
installed files and CS settings are verified unchanged.
