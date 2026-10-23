# V123 results and V124 original-tone dependency crop

V123 completed. Logs and installation receipts were archived before restoration
at `tests/artifacts/v123-post-budget/run-20261002-010919`. The baseline was
verified restored at 2026-10-02T01:09:53.4330434-04:00. The user supplied “run
complete”; no new visual observations were supplied for V123.

| Measured interval | Native | Blank partner | Solid partner |
|---|---:|---:|---:|
| Player-view entry through second XR image queued | 20.383744 ms | 13.715456 ms | 13.697536 ms |
| Engine portion | 20.242432 ms | 13.662720 ms | 13.645312 ms |

Blank saves 6.668288 ms / 32.7138%; solid saves 6.686208 ms / 32.8017%.
The −0.017920 ms solid-minus-blank difference is variation, not a negative
clear cost. Repeat drift is 0.8686% native, 1.7855% blank and 1.7559% solid.
The real/source image is 3647×3647 per physical eye with the same FOV in every
mode. All 72 diagnostic frames were excluded, as were 720 settling samples;
760 ordinary settled samples remain per mode. The audit completed with 72
valid results and no failures. Authoritative results are `post-budget-report.json`
and `run-result.json` in the archive.

These command intervals include GPU queue idle and exclude work before the
player-view entry. They are not app-GPU busy time or finished AFW performance.
Generation, history, source canvas, image readback and player stream output were
disabled. The savings cap and complete single-eye post pipeline remain unproven.

## Remaining post work

The tone draw uses the original 17500-byte pixel shader, a full 7294×3647 RGBA8
output, full-resolution HDR, quarter-resolution bloom and a 2×2 exposure input.
Its instrumented median interval is about 0.49 ms. Full-width shadow/composite
draws and volumetric blur also remain. Their inputs and actual pixel dependencies
need proof before restriction; bound resources alone are insufficient.

The first native audit block learned only nine timing entries; the later native
block learned thirty. Do not treat the early unattributed cost or different
entry counts as evidence that native rendering changed. Instrumented per-pass
intervals are ranking evidence, not guaranteed savings forecasts.

## V124 implementation

V124 retains the original tone shader, native geometry, samplers, inputs and
readonly stencil behavior. In the isolated rendering-only experiment, it defers
the recognized tone draw until the native final copy supplies its current
sampling parameters. The exact parameter producer is guarded at RVA 0x1374650,
with caller return RVA 0x132c822. A skipped native upload, missing parameters,
changed actual PS b2 binding/range, later parameter write, unsupported sampler
or unrecognized consumer uses the full original tone draw.

The shader's immediate constant-buffer declarations require exactly these
prefixes: b2=80 bytes, b6=992 bytes and b12=1392 bytes. These bytes are copied on
the GPU into cached private buffers, including nonzero source ranges. No GPU
buffer or image is mapped for CPU inspection. Reflection's larger unused tails
are not required by this exact shader fingerprint.

The selected final-copy output includes its existing one packed-seam texel.
V124 computes its source footprint from the actual `min(limit, scale*UV)` map,
with a conservative bilinear halo. It uses the original tone draw with a scissor
over that footprint. This can cross the nominal eye boundary. It does not
predict the dynamic-resolution ratio or restrict tone to a fixed half.

Existing draw/dispatch/transfer/clear observers and 21 additional bounded public
operation guards flush a pending full original before intervening GPU resource
operations, readback, query boundaries or command lists. Original issuance is
owned exactly once by the handler. After-draw callbacks retain the original
arguments and pipeline; guarded GPU consumers force issuance before access.
Player/submit exit cannot accept a pending draw. The private context state
restores the caller's state; changed public bindings are rebound to keep chained
software caches consistent. Exposure, bloom and unsupported post passes remain.

This is request-gated by both `FinishedEyeLazyPost.request` and
`FinishedEyeRenderOnly.request`. It is not enabled for normal AFW generation.
Diagnostic native-menu suspension remains a limitation, not a final UI solution.

## Validation and headset run

Hardware and WARP fixtures match 674920 selected pixels against the original
two-pass shaders and preserve 673100 partner pixels. They cover both eyes,
nonunit maps, crossing the packed seam, clamp boundaries, frozen constants and
nonzero constant ranges. Thirty cropped and twenty-four full-fallback cases
pass, including changed parameters/bindings and query boundaries, with no D3D
warnings. Fresh draw, transfer, post-audit, render-only, depth and pipeline
fixtures also pass on both devices. The report validators pass 39 tests.

V124 retains the native/blank/solid/solid/blank/native schedule: 512 complete
pairs per block, first 120 samples excluded. No per-pass audit is active in this
run; 784 ordinary settled samples per mode are expected. Native resolution/FOV
witnesses and live crop counters for both physical eyes are required by
`afw_lazy_post_report.py`. A successful local fixture is not a headset result.

Run the same outdoor save, position and view with SteamVR settings unchanged.
After shaders finish compiling, remain still for 90 seconds without opening
menus or walking, then quit and report. The alternate black/gray partner is
intentional. Completion returns to native rendering.

Archive with `archive_afw_v124.ps1` before `restore_afw_after_v124.ps1`, then run
`afw_lazy_post_report.py` on the archived backend/Input logs. Check completion,
drift, output equality, both-eye cropping and full-fallback counters. Measure the
net result, including constant snapshots and state restoration; do not claim
the isolated tone saving from pixel counters.

Still pending when generation returns: V121's alternating 3648/3649 output sizes
reallocate roughly 1.2 GB of scratch and reset history. DLSS remains deferred.

## Installed candidate

V124 was deployed at 2026-10-02T02:18:32.3229231-04:00. All four installed file
hashes and eight marker texts were verified, with installed shader payloads
unchanged. Configuration and binding smokes pass on hardware and WARP. No game
was launched by tools. The headset result is pending.
