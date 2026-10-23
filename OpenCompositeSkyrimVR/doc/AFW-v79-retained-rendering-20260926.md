# V79: batched retained-rendering profile and pending V78 optimization

The user requested larger rendering savings and fewer headset tests. V79 folds
the unrun V78 depth/hand fusion into one native/AFW comparison that also profiles
the remaining render work. No new eye suppression, lighting reduction, effect
disablement, or quality policy is introduced by V79. Live results are pending.

The dependency audit found that deferred lighting produces normals and sky
motion vectors as well as color. Later filters and cubemap capture also consume
color beyond the visible hand mask. Skipping all partner-eye lighting outside
that mask would therefore be an unvalidated output change. The next optimization
will be selected using this profile and those consumer dependencies.

## One run, two purposes

1. Measure complete native stereo versus complete AFW, including V78 fusion.
2. On the existing separately sampled diagnostic frames, attribute retained work
   to all observed compute shaders, 22 named image-space method boundaries,
   six copy/clear API categories, and four native-player capture operations.

The native/AFW/AFW/native schedule, settling exclusion, quotas, frame identities,
ordinary timestamp stream, shader cache, and rendering settings are unchanged.
Diagnostic frames remain excluded from ordinary performance averages. Shader
catalog reflection and log formatting occur after the comparison drains.

Compute identities describe the requested shader before policy substitution;
the existing exact vertical blur replacement can execute inside that scope.
ID zero explicitly means unknown. Compute catalog creation is bounded to the
existing 512 IDs/32 MiB budget. Final methods may contain dispatches or transfers:
exclusive costs avoid double counting their children. Transfer IDs group API
categories, not individual resource/call-site identities. GPU work recorded in
deferred command lists remains in its enclosing semantic scope.

The timestamp pool holds 2,048 markers and 256 detailed identities per sampled
frame. Overflow or malformed nesting rejects the diagnostic frame. A failed
additional profiler installation cannot disable the accepted AFW render policy.
Foreign contexts, deferred contexts, ordinary frames and work after the render
endpoint do not acquire detailed timestamps. Copy/clear hooks preserve original
arguments and calls; existing RTV/DSV observers retain their callbacks.

## Verification

- Both release DLLs build.
- GPU timer and ABBA tests: hardware and WARP, 613 checks each, including nested
  detail conservation, capacity failures, wrong identities, and unchanged normal
  marker counts. The initial new empty-work fixture produced a zero-duration
  sample; the final fixture issues GPU work and both devices pass.
- Transfer observers: hardware and WARP debug devices, 1,074 checks each,
  exact clear/copy pixels, balanced calls, and foreign/deferred exclusions.
- Persistent native integration: hardware and WARP debug, 1,584 checks each.
- All 22 final Render/Dispatch lifecycle/forwarding tests pass.
- 64 Python tests pass, including report tests for duplicate/missing identities, CPU/GPU/call conservation,
  nonfinite values, explicit unknown shaders and contamination of timing samples.
- Updated reporters reproduce all three frozen V76 reports exactly.
- V78's embedded depth/hand shader and eight backend kernels remain identical.

These tests validate the instrumentation and preserved paths. They do not
establish new live savings or prove the new profile observes every game pass.
Rendering residuals and unknown identities remain explicit.

## Next headset run

Load the usual outdoor save, wear the headset and keep a reasonably steady view
for about 90 seconds without menus or reloads. Both eyes remain visible. Then
briefly check moving hands, locomotion and a menu, and exit normally. This single
run replaces the previously armed V78 test.

Freeze with `tests/capture_afw_run.py`, deployment `v79-retained-rendering`, label
`native-afw`. Run the performance, submission-diagnostics, render-pass and new
`afw_retained_rendering_report.py` reporters. Require complete paired timing,
both-eye V78 fused depth/hand receipts, valid V79 detailed conservation, and
inspect unidentified/residual costs before selecting a combined optimization.

Plan for one profiling/comparison run followed by one combined candidate check
if the evidence supports it; additional tests are warranted only by a concrete
failure, unresolved dependency or quality regression. Do not claim a fixed
number of runs or a specific saving before live results exist.
