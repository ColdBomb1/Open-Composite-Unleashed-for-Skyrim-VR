# V45 live results — September 18

Primary native/combined, all ten batch blocks, and separate diagnostic tracing
validate. Installed hashes match all 20 expected files. No runtime files were
changed after this run. Native output and compute-policy release occur at
04:04:10.347. Evidence: `tests/artifacts/v45-live-geometry-20260918/`.

## Measured rendering

604 primary GPU samples, completed attempt 1:

| Interval | Native stereo | Combined single eye | Reduction |
|---|---:|---:|---:|
| Render to first Submit | 10.351663 ms | 7.218528 ms | 3.133135 ms / 30.2670% |
| Render plus submission | 10.399765 ms | 7.261192 ms | 3.138573 ms / 30.1793% |

This remains before AFW preparation/generation. It does not establish a complete
second-eye elimination limit. The difference from V44's earlier 27.9430% result
cannot all be attributed to the three new families; use the within-run batch.

1861 batch samples, attempt 0, equal mirrored block weights:

| Policy | Render ms | Saving relative to V44 policy |
|---|---:|---:|
| V44 policy | 7.381368 | — |
| Plus effects | 7.392623 | -0.011255 ms |
| Plus water | 7.380819 | 0.000548 ms |
| Plus sky | 7.267399 | 0.113969 ms |
| All three | 7.284990 | 0.096378 ms / 1.3057% |

Effects/water show no clear timing gain in this scene. Sky accounts for the
useful observed improvement. All three did remove second-eye draws: sampled
confirmed mono counts are 4423 effects, 14929 water, 1752 sky across enabled
arms. Typical eligible draws/frame are about 30, 102 and 12 respectively.
Disabled arms preserve native draws for the corresponding family. Count
reduction is not a substitute for measured GPU savings. Mirroring reduces
linear drift, but small differences still need to be treated cautiously.

Primary world pipeline averages show IA vertices down 31.48%, VS invocations
down 29.51%, PS invocations down 24.59%. Sampled world CPU time increases from
1.512392 to 1.593341 ms; this is a world scope, not total application CPU time.

## Remaining work

48 diagnostic traces, six per eye/block, validate all exclusive scope and
compute partitions. Catalog size 74; no unknown-ID time/calls. Candidate costs:

- Qualified geometry helpers (legacy scope label `qualified_lighting_helpers`
  now includes the three new qualified families): 3.243529 ms.
- Retained indexed helpers: 0.258809 ms.
- Compute: 1.328524 ms. The two source-matched volumetric blur kernels account
  for 0.402091 ms; bytecode equivalence remains unproven.
- Tonemap: 0.244224 ms.
- Before-world / other-world / after-world residual: 0.929775 / 0.494620 /
  0.754816 ms. These scopes are not proven wholly removable per-eye work.

The user's latest steering explicitly prioritizes telling the renderer to
produce one complete selected eye per frame over tracking individual passes.
Next investigation should return to world/frame orchestration, camera selection,
resource dimensions and pass scheduling. Do not default to another small family
or isolated postprocess optimization. Existing native mono flag behavior is
proved, but a complete alternating-eye mono pipeline is not yet established.

## Visual feedback and reporting correction

The user initially reported no obvious visual problems, then clarified that the
whole view flickered black while enabled and looked normal after the test ended.
This is consistent with the intentional alternating blank partner-eye benchmark
presentation. Do not interpret it as acceptance of detailed sky/effect/water or
shadow quality. Both-eyes-simultaneously-black was not independently established.

The first batch report falsely rejected all blocks because it assumed
`beginTickMs` uniquely identified a GPU query. The timer uses GetTickCount64 for
block assignment, and distinct queries can share this coarse timestamp. The
timer source consumes pending queries once; Input independently logs each
publication with a unique serial. Every one of the 1861 batch events has a
one-to-one matching published tick/total and distinct serial. There are 186
same-tick collisions; none were discarded.

Batch report schema 2 verifies this cross-log correspondence, unique/increasing
serials, and existing timestamp arithmetic instead. Tests cover valid same-tick
and even same-duration independent events, duplicates and missing receipts.
74 reporting tests pass. No repeat, DLL rebuild or redeployment was necessary.
All six legacy FPMask hooks registered in this run; intermittent historical hook
conflicts are not declared permanently fixed.
