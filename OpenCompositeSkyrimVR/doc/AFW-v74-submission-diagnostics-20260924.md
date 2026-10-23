# V74: distinguish work cost, submission stalls and phase settling

V73's unchanged-build repeat is a valid negative result: native 9.6879 ms,
AFW 9.7407 ms total, -0.0528 ms net; native drift 0.2526%. The first AFW
phase stayed near 10 ms for its entire measured window. The second, continuous
AFW phase stayed near 9.4-9.5 ms. A brief enable/disable spike does not explain
that pattern. The user's intermittent 8.8 ms overlay reading is retained as
an observation, not substituted for the paired average.

V74 changes measurement instrumentation, with no rendering/shader changes:

- CPU QueryPerformanceCounter stamps accompany existing GPU stage markers.
  Exclusive CPU spans sum to the CPU frame span; inclusive parents overlap.
- Every seventeenth successfully started measurement is a separate diagnostic
  frame with D3D11 pipeline statistics for rendering and preparation/composition.
  Those frames never contribute to performance averages or the timing quota.
  All queries remain asynchronous, without Flush or blocking GetData in production.
- Each sample records qualified frames since phase start and since the actual
  native/AFW mode switch. Mode age continues through the two AFW phases.
- Up to 2048 results are stored in fixed memory without allocation or disk I/O
  during collection. Previously each sample flushed 19 log records. Results
  are formatted and flushed once after completion/abort and the last pending
  query. Missing/truncated/overflowed output is rejected by the V74 reporter.
  This removes a potential measurement disturbance; no causal claim is made.

The ordinary ABBA validity rules are unchanged: 64 qualified transition frames
excluded, >=128 native samples per phase, >=64 samples per real eye in each AFW
phase, full pipeline required, native drift <=10%, original XR pacing exclusion.
The additional work samples slightly extend the phases. No automatic selection
of faster or apparently stable windows is introduced. The diagnostics reporter
provides chronological quarters, per-eye CPU/GPU spans and separate work counts.
CPU and GPU clocks overlap; their durations must not be added or subtracted to
infer idle time. Counts measure invocations, not GPU duration or bandwidth.

Validation: Release backend built; all seven precompiled shader blobs unchanged.
532 runtime/ABBA/buffering/counter checks pass on hardware and WARP, including
exact compute invocation counts, CPU wait accounting, reset/missing-boundary
query closure, counter isolation, buffer overflow and continuous-mode age.
53 Python checks pass. V69, V71, V72 and both V73 reports reproduce exactly,
including the rejected first V73 comparison and the valid negative repeat.

Installed Input remains V72. Only the game backend DLL is replaced after backup.
All 31 other installed hashes/settings remain unchanged. Core shaders need no
compilation. Existing native UI/hands, moving-NPC and border/sky fixes are retained.
No measured speedup is claimed for V74 before the next live test.

Next test: load the usual outdoor save, hold a reasonably steady viewpoint for
about 90 seconds without menus/reloads, then exit normally. Both eyes remain
visible; normal AFW resumes after the comparison. A brief pause may occur when
the completed diagnostics are written, after all measured intervals have ended.

Artifact: tests/artifacts/v74-submission-diagnostics/.
Backup: build_clean_vs/afw_backups/20260924-v74-submission-diagnostics/.
