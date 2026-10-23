# V78: combine depth extraction and native-hand visibility

V76's full AFW preparation averaged 1.2311 ms. Its depth extraction and hand
visibility passes read the same final depth in succession. V78 computes the
R32 depth and exact native-hand mask together. Pixels outside original hand
coverage also avoid reading the saved material depth. It preserves the same
depth comparison, original opaque-write coverage, per-eye rectangle and
generation ownership. No menu, NPC, sky, history-border, lighting, render-eye
selection or warp algorithm changes are included.

## Measured offline result

GPU timestamp medians for both eye submissions at 5156x2578, using actual
D24 depth, R32 extracted depth and R8 masks. The existing runtime extraction
and resolve are the reference; the candidate uses the integrated producer.
Each mode has 24 samples of eight repetitions, in native/candidate/candidate/
native order. These are synthetic coverage fixtures, not game captures or a
measured live improvement.

| Hand coverage | Existing passes | Combined pass | Saved |
| --- | ---: | ---: | ---: |
| 0% | 0.2605 ms | 0.1401 ms | 0.1204 ms |
| 1% | 0.2290 ms | 0.1405 ms | 0.0885 ms |
| 5% | 0.2446 ms | 0.1434 ms | 0.1012 ms |
| 25% | 0.4660 ms | 0.3206 ms | 0.1454 ms |
| 100% | 0.4504 ms | 0.4538 ms | -0.0033 ms |

This table is from the final deployed-source test executable. Two prior runs
saved 0.0886/0.1023/0.1194/0.1221/0.0516 ms and
0.0889/0.1035/0.1173/0.1455/0.0787 ms at the same coverages. Absolute
times vary. Low-to-moderate coverage consistently improves; the final 100%
case is marginally slower, so no gain is established when the entire image
is hand coverage. Retain that result. The initial fusion without early
coverage rejection had smaller savings and is also retained in the artifact.

## Correctness and integration

- 79,753,008 exact depth/mask pixel pairs checked at full resolution across
  the five coverage fixtures; no numerical tolerance was used.
- Hardware and WARP debug runs each pass 200,031 checks, including odd eye
  widths, partial thread groups, depth changes between submissions, untouched
  partner rectangles, resource resizing, invalidated/stale/foreign requests,
  predication rejection and restored bindings (including CB ranges and DSV).
- The test verifies embedded shader bytes against a fresh source compilation.
  CMake recompiles the new shader only on dependency changes. The SKSE DLL
  embeds it; no game-time shader compilation is added.
- Fifty-five existing comparison, attribution, readiness and precompile tests
  pass. Both release DLLs build. The eight existing AFW core shaders retain
  their V76 bytecode.

The optional export accepts only the same immediate context, sequence, live
main-depth identity, D24 domain and exact eye rectangle as the native hand
snapshot. It queues one private command list and restores the entire caller
pipeline. Each returned texture has an owned reference. The compositor holds
them through CacheFrame and copies the hand mask only after the cache has
selected/published the appropriate generation. A failed optional request
uses the original extraction and later resolve.

Only normal regional AFW extraction uses the new path. Full-frame diagnostics,
experimental ASW, unsupported formats/domains and older Input plugins retain
the existing path. The native comparison still skips all AFW preparation;
full AFW includes every new cost. DepthExtract now includes the fused hand
resolve, so changes in its individual span must not be treated as a regression
without considering the removed resolve in the enclosing cache span.

The producer owns an additional stereo R32 scratch texture (about 50.7 MiB
at this resolution); the prior extraction texture remains available for
fallback and other consumers. This does not change history-slot allocation.

## Live validation

V78 retains the existing settling and native/AFW/AFW/native comparison rules.
One headset run is needed to verify total in-game savings and that both-eye
fused receipts appear with native hands ready. Use the usual outdoor save,
headset worn and a reasonably steady viewpoint for about 90 seconds without
menus or reloads, then briefly check hands, locomotion and a menu before exit.
Both eyes remain visible throughout. The previous V76 baseline was native
10.6937 ms versus full AFW 8.7724 ms, with 8.61% native endpoint drift; use
the new run's paired native control for the V78 saving.

Evidence: `tests/artifacts/v78-depth-hands-fusion/`.
Capture the completed run with `tests/capture_afw_run.py` using this deployment
and label `native-afw`; run performance, submission-diagnostics and render-pass
reporters. Inspect `AFW DepthHands V78 ... fused=1` for both eyes. No texture
capture or shader-cache clearing is required.
