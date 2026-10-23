# V81: identify retained copies before changing ownership

V79 measured 10.0426 ms native stereo versus 8.6610 ms full AFW, a 1.3816 ms
net reduction (13.7573%). Rendering alone saved 2.5030 ms. Those ordinary
samples remain the latest performance result; V81 makes no new savings claim.
Its purpose is to find actionable rendering reductions in one batched capture.

The 13.25 full-resource copies per AFW diagnostic frame cost about 0.4610 ms
in aggregate. That does not identify which copies are redundant. V80 tested
one exact sparse Burley commit offline; its small, coverage-dependent gain
did not justify a headset run. Further static review found that deferred
lighting also writes normals and sky motion, and its expensive reflection
work already skips zero-reflectance pixels. Cubemap capture between Burley
and deferred samples both eyes. Stereo blending and shadow stereo sync are
disabled in the installed settings. These findings rule out treating those
outputs as disposable or counting disabled work as available savings.

## Capture

Only the Input plugin changes. The installed backend stays byte-identical to
V79, with its native/AFW/AFW/native schedule, settling rules, ordinary quotas,
GPU endpoints and diagnostic-frame exclusions. The request still contains
`V79 native-afw-abba`; the deployment receipt distinguishes Input V81 from
backend V79. No shaders, cache entries, settings or rendering policies change.

On the existing diagnostic frames, V81 assigns each CopyResource or
CopySubresourceRegion a detailed timing ID >=1024. The identity contains the
source, destination, immediate caller, subresources, destination offset and
optional source box. Resource descriptors and sanitized debug names are
recorded once. A private GUID containing a catalog epoch and ID follows COM
object lifetime; raw pointer reuse cannot merge unrelated resources. The
inventory retains no COM references and issues no GPU work or readbacks.

Before each observed compute dispatch, it records the requested shader's
bound SRV/UAV resources and full view descriptors, before accepted AFW shader
substitutions. Metadata collection precedes the detailed timestamp interval.
It remains inside the enclosing diagnostic interval, so diagnostic costs can
include CPU scheduling gaps. The ordinary samples used for net performance
contain none of these inventory queries.

Stores are bounded: 512 resources, 256 copy signatures, 4096 bound-slot
signatures. Overflow/query failures set explicit flags; the report rejects
incomplete data. Existing timer limits remain 2048 markers, 256 detailed
identities per frame. Normal, foreign and deferred contexts stay outside the
ledger. Original calls and arguments are always forwarded. Formatting and
module/RVA resolution occur after the comparison has ended and drained.

Bound slots are only potential dependencies, not proof of actual shader
access or ordered resource lifetimes. This is not full-frame liveness tracing:
draws, deferred command lists and Copy*1 APIs are not individually inventoried.
An unresolved caller remains explicit. Static consumer review and offline
equivalence tests are still required before eliminating any copy.

## Verification

- Input Release build succeeds. Existing unrelated compiler warnings remain.
- Copy-ledger hardware and WARP debug tests: 828 checks each, zero warnings or
  errors. Covers forwarding pixels, gates, identities, descriptors, COM
  retention, caller lookup and each store's overflow behavior.
- Existing transfer observers: 1074 checks each on hardware and WARP.
- Timer/ABBA tests: 621 checks each, including IDs >=1024, GPU/CPU conservation,
  ordinary-sample exclusion and the successful render endpoint gate.
- Persistent native-hand integration: 1584 checks each, hardware/WARP debug.
- Python reporting suite: 89 tests, including missing/duplicate metadata,
  nonfinite timings, aggregate fallback, counts and unchanged ordinary reports.

Two initial test compilation errors were confined to test names/reference
qualifiers. An initial timer assertion incorrectly required deliberately
malformed, unbalanced samples to have a successful render endpoint; it was
restricted to valid cases. Production timer/backend code did not change.
All initial and final logs are retained in the deployment artifact.

## One combined user run

Load the usual outdoor save, keep the headset worn with a reasonably steady
view for about 90 seconds, and avoid menus/reloads during that interval. Both
eyes remain visible. Then exit and report completion. No separate test for
each copy is needed.

Capture with `tests/capture_afw_run.py tests/artifacts/v81-copy-provenance
native-afw`. Run the performance, submission, render-pass and retained-work
reporters plus `afw_copy_ledger_report.py`. Require all ordinary comparison
checks, detailed conservation, one complete V81 ledger with failures=0,
resource resolution and exact observed/timed copy and compute counts.
Rank costs by resource/caller, inspect the corresponding code and consumers,
and test the strongest safe candidates offline before another headset run.

Deployment/evidence: `tests/artifacts/v81-copy-provenance/`.
Backup: `build_clean_vs/afw_backups/20260926-v81-copy-provenance/`.
Both Input destinations must be backed up before either is overwritten,
because Vortex can use hardlinks. Backend and 29 other installed files remain
unchanged, as do Community Shaders settings. No cache deletion or rebuild.
