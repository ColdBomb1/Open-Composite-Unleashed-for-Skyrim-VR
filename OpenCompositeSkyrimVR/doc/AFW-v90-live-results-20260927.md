# V90 live repair-queue result (2026-09-27)

Retain V90. The user completed the six-phase run and reported **"No new visual
problems"** when asked about hands, moving NPCs, menus and peripheral seams.
This is acceptance of no new regression; residual locomotion seams remain a
separate deferred quality task.

## Measured result

GPU elapsed intervals in milliseconds, including the complete preparation
interval. Mode means equally weight the two corresponding phases.

| Mode | Rendering | Preparation | Total |
| --- | ---: | ---: | ---: |
| Native stereo | 9.792695 | 0.085780 | 9.878475 |
| Previous dense AFW repair | 7.784640 | 1.166544 | 8.951184 |
| V90 queued AFW repair | 7.245229 | 1.110236 | 8.355465 |

V90 is **1.523010 ms / 15.42% below native** in this session, including its
preparation cost. The 0.595719 ms difference from dense AFW cannot all be
attributed to V90: 0.539411 ms is in rendering, which the queue does not change.
The measured preparation improvement is **0.056308 ms** (4.83%).

The two dense phases differ by 14.11% in total time, compared with 2.11% for
native and 0.79% for queued AFW. The comparison is structurally valid but its
combined phase-stability flag is false. Keep every phase; do not cherry-pick
the faster dense phase or describe the total difference as a queue speedup.

| Original phase | Mode | Rendering | Preparation | Total |
| ---: | --- | ---: | ---: | ---: |
| 0 | Native | 9.725496 | 0.048832 | 9.774328 |
| 1 | Dense AFW | 7.180726 | 1.138840 | 8.319566 |
| 2 | Queued AFW | 7.195361 | 1.127064 | 8.322425 |
| 3 | Queued AFW | 7.295097 | 1.093408 | 8.388505 |
| 4 | Dense AFW | 8.388554 | 1.194248 | 9.582802 |
| 5 | Native | 9.859894 | 0.122728 | 9.982622 |

Phase 4 rendering stayed slow throughout its four measurement quarters:
8.471398, 8.396254, 8.361223 and 8.325342 ms. This was not just a switch-on
transient. Separate diagnostic observations locate most of the extra elapsed
cost in world rendering. They do not establish whether GPU clocks, scene work
or submission gaps caused it. CPU and GPU intervals overlap; subtracting one
from the other would not measure GPU idle time.

## Where V90 saved work

These ordinary-sample stages are disjoint siblings, not overlapping parents.

| Reconstruction stage | Dense | Queued |
| --- | ---: | ---: |
| History kernel (including fused demand in V90) | 0.201456 | 0.196992 |
| Stereo depth (including queue construction and indirect dispatch) | 0.124988 | 0.073828 |
| Stereo color | 0.028984 | 0.028988 |
| Native hands | 0.078408 | 0.085340 |
| Sum | 0.433836 | 0.385148 |

Stereo-depth repair improved by 0.051160 ms (40.93%); the four-stage chain
improved by 0.048688 ms. These are components of the 0.056308 ms preparation
improvement, not additional savings to add to it. Diagnostic compute
invocations fell by about 6.26% across preparation; invocation counts are not
timing or bandwidth measurements.

## Evidence and validation

Frozen evidence: `tests/artifacts/v90-live-repair-queue-20260927-125955/`.
The capture contains 768 ordinary timing samples, 128 per phase, plus 47
separate work-diagnostic samples. AFW phases each have 64 ordinary samples
per eye. All 815 records were saved with zero drops. Settling and mode-age
checks pass. Execution receipts confirm dense repair in phases 1/4 and queued
repair in phases 2/3, followed by completion and normal queued AFW.

`comparison.json`, `submission-diagnostics.json`, `draw-costs.json` and
`copy-ledger.json` validate timing structure and work attribution. `analysis.json`
preserves the original phase numbers and per-eye reconstruction costs.
`evaluation.json` records the user's quality response separately from timing.
Reports now understand all six phases and retain the original four-phase path.
The focused report regression suite passed **73 tests**.

Collection verified all 372 files in the V90 deployment evidence manifest,
all 32 tracked installed files, and Community Shaders settings. Final installed
state is rechecked in `finalization.json`; the live evidence is hashed in
`manifest.json`. Initial collection scripts remain in `sources/`; final report
scripts are separately frozen in `analysis-source/`.

No runtime code, shaders, settings or deployment changed during this analysis.
Backend remains V90, SHA256
`aca2a26501460fc8ab6f04a3c64a01d5d3ed7d85ef7725e5495681d483294f8a`.
Input remains V88. No new comparison or capture marker is armed.

## Next opportunity

This queue is a modest retained gain, not the larger renderer breakthrough.
Main world geometry is already reduced to one eye. A coherent depth/visibility
design remains worth investigating offline, but the current reconstruction
uses partner-eye world depth throughout history/current-world validation,
as well as for native hands. Removing partner depth requires replacement
depth/confidence and correct visibility ownership together. Earlier V54
depth omission expanded utility visibility work and lost performance.

The shared depth pass is about 0.6 ms here; removing half of that alone offers
roughly 0.3 ms before replacement costs. Larger gains need broader work reuse
or ownership changes, with explicit quality and resource-lifetime contracts.
Reuse existing captures before requesting another headset run. The prior
V84 2.97 ms native-to-AFW result used a different session and is not a causal
comparison with this run. These measurements do not establish a performance
ceiling or guarantee 35% savings.
