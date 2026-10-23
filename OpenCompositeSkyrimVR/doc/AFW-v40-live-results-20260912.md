# V40 live attribution results — September 12, 17:44

Both the original isolation benchmark and the detailed attribution passed. The
primary ABBA has 571 accepted GPU samples after one discovery restart. The
detailed ABBA has 48 valid traces, exactly six for each eye in every block,
after its own restart. Mono receipts, stage sums, sequence ownership and
profiler subscriptions passed. No missing eye, scope overflow or observer-loss
error. Compute/final callbacks now have observed entries.

## Untraced benchmark

Native stereo rendering: 10.084123 ms. Qualified single-eye rendering:
7.412404 ms. Saved: 2.671719 ms / 26.4943%. Native blocks were 9.993733 and
10.174514 ms; candidate blocks were 7.191684 and 7.633125 ms. The combined
render/submission interval was 10.134523 -> 7.456124 ms (26.4285% reduction).
This reproduces V38/V39 results, rather than adding a new optimization.

35% reduction on this baseline requires 6.554680 ms, another 0.857724 ms.
Preparation and generation remain disabled; their future costs must be added
when assessing full AFW performance.

## Separate diagnostic scope times

These are exclusive instrumented intervals, not guarantees of removable work.
They are weighted equally by eye and block. Do not subtract these numbers from
untraced GPU timings to claim an achieved improvement.

| Observed scope | Native diagnostic ms | Single-eye diagnostic ms |
| --- | ---: | ---: |
| outside_world | 0.8683 | 0.9146 |
| other_world | 0.5792 | 0.5428 |
| qualified_lighting_helpers | 5.7191 | 3.2293 |
| retained_indexed_helpers | 0.5682 | 0.5269 |
| utility_geometry | 0.0121 | 0.0124 |
| compute_dispatch | 1.7487 | 1.4703 |
| final_copy | 0.0470 | 0.0352 |
| tonemap | 0.2385 | 0.2512 |
| fog | unobserved | unobserved |
| other_final | unobserved | unobserved |
| after_world | 0.7102 | 0.7496 |
| renderMs | 10.4914 | 7.7323 |

Compute is the largest newly attributed retained category (1.4703 ms). The
retained indexed helpers cost 0.5269 ms and tonemap 0.2512 ms. Residual before
world is 0.9146 ms, after world 0.7496 ms, and inside world 0.5428 ms.
Shared work, early depth/shadows, unobserved draws and CPU/GPU scheduling gaps
may reside in these residuals. Scope tracing starts at RenderWorld; it does
not individually identify work before that boundary. Utility geometry measured
inside this window is only 0.0124 ms: do not infer that all depth costs this.

There were 365 compute entries per arm (24 traced frames per arm), 48 copy
entries per arm and 24 tonemap entries per arm. Fog/other-final had no observed
entries and are reported as unknown, not free. Compute includes dispatches
nested inside named final methods, which are not counted twice.

## Next implementation target and limits

Prioritize reducing selected-eye screen-space compute, with retained indexed
families and tonemap as additional targets. The aggregate compute bucket does
not identify which shader owns its time, nor whether all work is eye-local.
It cannot be halved indiscriminately: light lists, cubemaps and shared scene
preparation may serve both eyes. The full theoretical limit is not established.

Read-only source audit of the installed DeferredCompositeCS.hlsl found an
8x8 pixel-domain dispatch with eye selection derived from packed UVs and
per-pixel MainRW/normal/motion-vector outputs. This is a concrete candidate
for selected-eye dispatch coordinates after validating the actual bound
shader/resource contract, padding and dynamic resolution. Installed
SubsurfaceScattering/SeparableSSSCS.hlsl also uses an 8x8 pixel domain, but its
neighbor-sampling kernels and intermediate dependencies need separate eye-
boundary validation. Neither shader has been changed or timed individually.

The sibling cs-pl-vr AGENTS.md and upscaling investigation memory were read
before consulting its Deferred.cpp/SubsurfaceScattering.cpp as reference.
That checkout differs from the installed DLL; do not deploy its whole build.
No CS source, shader, cache, configuration or runtime DLL changed this turn.

Frozen logs/report: tests/artifacts/v40-live-attribution-20260912/. V40 remains
installed with isolation and attribution enabled, returning to native stereo
after both comparisons. No identical repeat is needed; use this evidence for
a targeted compute change or shader-level attribution within that change.
