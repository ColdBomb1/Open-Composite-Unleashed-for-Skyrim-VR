# V56 live results: remaining world work

Capture: `tests/artifacts/v56-live-world-work-20260920-150218/`.
All 26 installed hashes, settings, and 141 deployment-evidence files matched.
The game was stopped before capture. V56 changed diagnostics, not rendering.

## Valid independent measurements

- Primary rendering: **9.947061 -> 6.781164 ms**, saving **31.8275%**.
- Render plus submit: **10.000732 -> 6.823801 ms**.
- Matched V45 / scene-plus-vegetation: **7.074685 -> 6.904116 ms**,
  saving **0.170569 ms**. This is the existing policy comparison.
- All 48 fine GPU frames and per-shader compute partitions pass. The 48 draw
  census frames are separate, balanced, and disjoint from GPU timing frames.
- Observed world index work: **8,336,127 -> 4,167,174** per frame, about half;
  draw calls **1386.79 -> 1387.79**. Counts are indices submitted, not unique
  geometry, pixel invocations, isolated GPU cost, or proof of every driver call.

These are gross render-isolation results. AFW preparation/generation are off;
the partner is intentionally blank during candidate phases. They establish
neither net working-AFW performance nor the theoretical ceiling. The difference
from V55's 30.65% is not an incremental V56 optimization.

## Recorder defect and bounded recovery

The original `world-work-report.json` remains invalid. V56 incorrectly ORed
`inHelper_` into census `qualified` and `mono`. Scene-owned helper wrappers also
run for native/retained draws, so helper entry does not establish a mono lease.
The raw evidence and original report are preserved.

`issued-work-report.json` separates independent count/resource validation from
lease-label validation. `validIssuedWork=true`; `validCensus=false` and
`validLeaseLabels=false`. All recovered `monoDraws` are null. No labels are
reconstructed from candidate/stereo flags. Missing rows, bad identities, unknown
shaders, overflow, changed epochs, and timing contamination still reject counts.
Actual native stereo flags and issued draw counts were captured independently.

The 117 aggregated patterns map the remaining stereo geometry to water stencil
shaders (`Water/5000.vso`, `Water/5000..5003.pso`): 121 small instanced draws and
1452 indices per candidate frame. Other retained image-space work includes
downsampling, reflection ray tracing, fog compositing, and water history blend.
Exact DXBC matches are saved in `retained-shader-matches.json`, with no missing
selected fingerprints. These identities do not prove consumer independence.

## Remaining compute and next change

Fine candidate compute cost is 1.173425 ms. The vertical volumetric blur accounts
for 0.229973 ms, horizontal blur 0.097536 ms, Burley 0.231637 ms, and deferred
composite 0.216731 ms. The latter two already use the selected-eye policies.

The blur pair matches the installed cached bytecode exactly. Horizontal reads
a cross-eye halo; temporal consumers also exist. V57 therefore preserves the
entire filter output and tests a coalesced, tiled vertical kernel. It does not
claim further eye elimination. The horizontal prototype was not consistently
faster and remains native. Local microbenchmark gains are variable and modest;
only the next in-game measurement can justify keeping the change.

V57 also fixes future census labels by distinguishing actual legacy mono-helper
ownership from scene-owned helper observation. Native stereo depth and shared
occlusion remain untouched after V54's rejected depth experiment.
