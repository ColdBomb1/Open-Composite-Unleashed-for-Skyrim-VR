# V43: compute attribution by bound shader

Live update at 12:56 September 13: all benchmark/per-shader checks passed.
Native 9.857902 -> single eye 7.165071 ms / 27.3165%; 644 primary samples,
48 diagnostic traces, 18 observed compute objects, no unidentified compute
time. Largest unreduced groups are VL blur (0.281600 ms) and screen-space
shadow raymarch (0.261803 ms). See `AFW-v43-live-results-20260913.md` for the
next shadow-dispatch candidate, metadata parser correction and startup caveat.
Implementation/deployment notes below describe the pre-run state.

Installed September 13 after V42 measured 28.6365% rendering reduction, with no
clear incremental Burley gain over V41. The next optimization needs to identify
the remaining 1.267837 ms diagnostic compute interval. This change instruments
that interval; it introduces no new rendering reduction or performance claim.
35% remains a milestone, not a ceiling.

## Identity and metadata

Input captures compute bytecode during its existing CreateComputeShader hook.
Each successfully captured COM shader gets a unique process-local private ID;
pointer reuse cannot transfer an old identity. Identical bytecode in different
shader objects retains separate IDs. A fingerprint is a search aid, not an
identity or a suppression qualification.

Capture performs no reflection or metadata logging. Pending bytecode is bounded
to 32 MiB, each shader to 2 MiB, and IDs to 511 plus explicit unknown ID 0.
Missing/failed/over-capacity capture stays unknown and its GPU time is retained.
The pending object reference also preserves debug names assigned after the
CreateComputeShader call returns. Object references and copied bytecode release
when metadata is prepared. Pending storage remains bounded if unused shaders
are created after the experiment completes.

Only after the primary benchmark completes does Input reflect the captured
bytecode and emit `AFW ComputeShader` metadata: ID, byte count, fingerprint,
known Burley/deferred contract label, debug name if present, thread dimensions,
and declared resource names/types/slots/counts/dimensions/constant-buffer sizes.
Log tokens sanitize whitespace and delimiters. Other shader names remain
unclassified until source/resource audit; metadata is not proof of eye-local
dependencies. New captured shaders restart an incomplete diagnostic window.
Primary readiness criteria and rendering decisions remain as in V42.

## GPU timing and failure behavior

The existing compute profiler queries the actual bound shader only while tracing.
It opens and closes a compute scope with that captured ID, using the same existing
timestamp transitions. The closing callback uses the original captured ID even
if bindings changed during dispatch. Direct and indirect observer forwarding and
the independent reduction policy remain unchanged.

`OCUAFWRenderIsolationComputeScopeV1` checks the current sequence, owner thread,
enabled isolation state and active timer, as the previous scope API does. An
absent export disables the detailed pass and is reported as not ready; it does
not authorize new suppression. No waits, Flush, new disjoint queries or extra
GPU timestamp pairs per ordinary compute dispatch are added. Nested different-ID
scopes are distinguished when necessary; normal observer recursion protection
ensures a dispatch is not profiled again through its hook chain.

The trace assigns each existing compute interval to its shader ID as well as the
aggregate compute bucket. It logs shader durations with nine decimal places and
the corresponding entry counts. ID 0 is emitted for every valid traced frame,
including when its duration/count is zero. Wrong closing IDs, out-of-range IDs,
stack overflow, query overflow or unclosed scopes invalidate the whole trace.
These remain instrumented exclusive scope times and include policy/driver/
scheduling effects; they are not isolated hardware kernel time or removable cost.

## Report contract

`afw_attribution_report.py` produces schema 3 when the new request banner exists.
It retains all primary, deferred, Burley and detailed-stage validation and adds
`computeShaders`, implemented in `afw_compute_attribution_report.py`.

Each known ID must have unique metadata. Each trace needs an explicit unknown
bucket, unique shader rows, matching attempt/sequence and valid finite durations
and nonnegative counts. Per-shader times must partition the existing aggregate
compute interval, and counts must sum exactly. Missing/unresolved IDs, orphan
rows, duplicate rows, mismatches or an unavailable export invalidate attribution.
Unknown ID 0 is a valid measured category, not discarded work.

Arm means weight all eight eye/block combinations equally. A shader absent from
a frame contributes zero, preventing conditional invocation averages from
inflating its contribution. An unobserved arm reports no measured cost instead
of claiming it free. Existing V1/V2 logs remain supported; the frozen V42 report's
validity, comparison and diagnostic timings reproduce exactly.

## Validation

- Release Input and OC builds pass with existing warnings. OC reuses all seven
  core shader blobs (`compiled=0, reused=7`). Required OpenVR/isolation exports
  were verified, including the new compute-scope export.
- Hardware and WARP debug engine tests pass: 1024 per-eye output comparisons,
  six Lighting variants, state/stereo restoration, existing async tracing and
  invalid/overflow recovery, plus deferred metadata reflection, late debug names,
  actual compute dispatch output, known/unknown shader timing/count partitions,
  nested identities, wrong/out-of-range IDs and unchanged normal timestamp counts.
- Hardware Burley: 2,285,860 checks / 1,142,208 exact components, including active
  diffusion, seam correction, full copy-back, both eyes, fallback and restoration.
- Hardware deferred: 11 variants / 2,819,880 exact output components pass.
- Persistent native-runtime integration: 1486 WARP debug checks pass.
- 52 Python tests pass, including nine new compute-report tests. Frozen V42
  report regression preserves its previous validity and numerical results.

## Deployment and next run

SkyrimVR was stopped. Game/Vortex Input DLL and game OC DLL were backed up before
replacement, and destination hashes verified. No shader source, cache, CS DLL or
configuration changes were made. V42's Lighting/deferred/Burley policies and
reconstruction-free ABBA remain enabled. This is a measurement build.

Input SHA256:
`948AFFD5BC14989E7F46E11F2E7694A7FBB4B8640D7FE3AEACA728A9591C542A`.
OC SHA256:
`8B75880F56A03BEAB72ABB1854712A80BF2AC34779C290BF1B91C304F4F1F8ED`.
Backups: `build_clean_vs/afw_backups/20260913-v43-compute-attribution/`.
Tests/export listing/deployment receipt: `tests/artifacts/v43-compute-attribution/`.

Load the same benchmark save/view, with an NPC visible, and stay roughly
stationary for about 60 seconds. After completion freeze Input/OC/CS logs and
run `afw_attribution_report.py`. Require schema 3, valid primary/diagnostic and
per-shader partitions, then inspect `computeShaders.shaders` sorted by candidate
cost. Use actual debug names/bindings to identify the largest retained passes
and audit their producers, consumers, eye boundaries and shared dependencies.
Live per-shader coverage is pending; no next suppression target is assumed yet.
