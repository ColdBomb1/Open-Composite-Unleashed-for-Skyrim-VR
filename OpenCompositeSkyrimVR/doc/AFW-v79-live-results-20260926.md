# V79 results and remaining rendering costs

The completed native/AFW/AFW/native comparison is valid. All 512 ordinary
timing samples pass, and the native endpoints differ by only 0.1351%.
The 31 separately instrumented frames are excluded from these averages.

| GPU interval | Native stereo | Full AFW |
| --- | ---: | ---: |
| Rendering, excluding pacing | 9.9930 ms | 7.4900 ms |
| Preparation/composition | 0.0496 ms | 1.1711 ms |
| Total | 10.0426 ms | 8.6610 ms |

Rendering saves **2.5030 ms**. Additional AFW preparation costs **1.1214 ms**,
leaving **1.3816 ms / 13.7573%** net savings. Phase totals are 10.0494, 8.6478,
8.6743 and 10.0359 ms. Neither the settling rules nor the sample selection changed.

The earlier V76 comparison saved 3.1022 ms in rendering, but its native
rendering baseline was 10.6436 ms versus 9.9930 ms here. AFW rendering was
7.5414 ms versus 7.4900 ms here. V76 also had 8.61% native endpoint drift.
These are different runs, so their savings cannot establish a regression or
an isolated benefit from V78's depth/hand fusion. Both-eye fused, precompiled
depth/hand receipts are present throughout V79. The fusion is executing.

## Retained work

Separate diagnostic-frame means, milliseconds. These are exclusive spans;
parent inclusive totals must not be added to their children.

| Identified AFW work | GPU time | What the measurement establishes |
| --- | ---: | --- |
| World residual inside its observed boundary | 3.2850 | Includes work not broken out below; already uses the accepted one-eye world policy |
| Rendering residual outside named children | 0.9314 | Unidentified work, not proven removable |
| CopyResource calls | 0.4610 | 13.25 calls/frame on average; aggregate API category, not individual resource ownership |
| Burley subsurface scattering | 0.4439 | Full stereo output and native-player lighting are retained |
| Original scene depth | 0.4387 | Needed by visibility and native hands; previous independent mono-depth attempt regressed |
| Shadow raymarch shaders combined | 0.2780 | Retained native-player lighting; not free to halve without coverage/dependency proof |
| Deferred composite | 0.2580 | Writes color, normals and sky motion; color-only reasoning is insufficient |
| Tone-map method exclusive work | 0.2364 | Excludes nested transfer/compute time |
| Native player materials, coverage and resolve | 0.2026 | Excludes their nested copy/clear work already counted elsewhere |

The whole transfer category, including clears and region copies, is 0.6534 ms.
All final image-space method exclusive work is 0.2736 ms. The world inclusive
span is 4.9964 ms and includes several rows above. These values do not describe
additional independent savings that can simply be summed.

Installed cache byte sizes and FNV-1a64 fingerprints match unnamed catalog
IDs 82/83 to volumetric generation/raymarch and 84/86 to horizontal/vertical
volumetric blur. Their AFW times are 0.1250, 0.0225, 0.0941 and 0.0837 ms.
Catalog identities name the requested shader; ID 86 already runs the accepted
exact vertical replacement. This is not a newly available optimization.
These are search matches, not a recorded byte-for-byte comparison with runtime
DXBC. IDs 25/26/31 remain unnamed; their combined time is about 0.1682 ms.

## Offline candidate and next work

The profile motivated a sparse-output/commit Burley prototype: preserve MAIN's
unchanged pixels, compute scattering into a private temporary only where its
mask is active, then commit those changed pixels to MAIN. This removes full
color pass-through and full CopyResource traffic, while retaining the original
diffusion math for both eyes. It does not remove the need for a complete MAIN
before cubemap capture and deferred lighting.

The packed-format offline tests pass, but measured gains are too small and
coverage-dependent to justify deployment. See
[V80 offline results](AFW-v80-offline-sparse-commit-20260926.md).
No V80 runtime build or new headset comparison is armed. V79 stays installed.

The larger remaining design problem is reducing partner-eye lighting and
post-processing while retaining every required consumer output. Deferred
normals/sky motion, the cubemap reader between SSS and deferred, later filter
support, and native hands must all be covered. Another blanket half-eye skip
would repeat already known correctness failures. Copy elimination also needs
per-resource producer/last-reader proof; the aggregate 0.4610 ms is not enough
to decide which copy can be removed. Prioritize those dependency boundaries
over another unchanged timing run or small scheduling-only warp experiment.

## Evidence and report correction

Run: `tests/artifacts/v79-live-native-afw-20260926-013627/`.
All 32 installed hashes, 332 deployment evidence files and CS settings match.
The comparison completed and the game exited. A caught XR teardown exception
occurs after shutdown, as in earlier runs; it does not invalidate the captured
comparison. The user supplied completion, not a new explicit visual verdict.

The first detailed report rejected a CPU conservation check: a transfer was
nested inside the pacing scope. AFWComparisonCapture flattens all detailed
CPU render children into the core Render exclusive row, including that
transfer. Adding inclusive Pacing counted it twice. The reporter now checks
flattened Render exclusive plus Pacing exclusive against the render endpoint,
while separately checking inclusive Pacing against its recorded endpoint.
Raw logs and performance data are unchanged. Coarse/detail conservation still
checks all independent stages. A regression fixture exercises this nesting
and rejects missing pacing. Catalog parsing also preserves comma-separated
thread-group dimensions instead of truncating them to their first value.

All 74 relevant Python tests pass. Corrected reporters reproduce the three
frozen V76 reports exactly. Original rejected reports, original reporter
sources, corrected sources, valid reports and correction metadata are retained
alongside the raw logs. No timing sample was dropped to obtain validity.
