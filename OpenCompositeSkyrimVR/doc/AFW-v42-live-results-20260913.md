# V42 live results — September 13, 05:34–05:35

The isolated benchmark, both compute-routing validations and detailed attribution
passed. This run does not establish an additional Burley performance gain over
V41. The goal remains maximum useful rendering reduction, with 35% a milestone.

## Measured rendering

| Measurement | Native stereo | Qualified single eye | Saved |
| --- | ---: | ---: | ---: |
| Rendering | 10.188187 ms | 7.270643 ms | 2.917543 ms / 28.6365% |
| Rendering plus submission | 10.235076 ms | 7.322699 ms | 2.912377 ms / 28.4549% |

553 primary GPU samples were accepted after two discovery restarts; the completed
primary attempt is 2. Four block means were 9.838484, 7.085234, 7.456053 and
10.537890 ms, with 121/146/166/120 samples. There is visible time variation:
passing the protocol checks does not imply a perfectly unchanged workload.

V41 measured 28.9961%, so V42 is 0.3596 percentage points lower. Absolute savings
are only 0.014427 ms higher (2.917543 versus 2.903116 ms), while both native and
candidate times increased. These separate runs do not isolate Burley's cost or
establish a regression/improvement of that size. Keep V42 as an installed
experiment, not a proven incremental performance win. No visual acceptance was
explicitly reported for this run.

AFW preparation and reconstruction remain disabled. These percentages describe
rendering reduction before their eventual cost, not final AFW net improvement.

## Activation and validity

All deployed files match the V42 deployment receipt. Burley is requested and
ready, with one tagged shader. Every primary eye/block has 18–19 qualified
receipts; each sampled dispatch qualifies once without rejections. Native
dispatches retain 208335 groups. Candidate dispatches launch 104329, a 49.9225%
group reduction. Deferred validation also passes. The shader's resolution-guard
branch and live count of pixels with a nonzero SSS mask were not read back;
group receipts alone cannot certify half the diffusion work.

The separate diagnostic attempt 0 has 48 valid traces, exactly six per eye/block.
All 50 diagnostic Burley receipts qualify and have the expected native/candidate
routing. Stage sums, shader/draw receipts and observer health pass. Both ABBA
sequences finish, return to native rendering, and release the compute policy.
Community Shaders has no new shader compile failure; unrelated settings/editor
path warnings are present. There were no deployment or configuration changes
after collecting this run.

## Remaining measured categories

These are separate instrumented, exclusive scope intervals, useful for priority
only. They include profiling/scheduling effects and are not guaranteed removable
time. Unobserved categories are unknown, not zero.

| Scope | Native diagnostic ms | Single-eye diagnostic ms |
| --- | ---: | ---: |
| Lighting indexed helpers | 5.772856 | 3.210673 |
| Compute dispatches | 1.741801 | 1.267837 |
| Before world | 0.885656 | 0.925733 |
| After world | 0.745687 | 0.711381 |
| Retained indexed helpers | 0.635989 | 0.620413 |
| Other world | 0.560657 | 0.559983 |
| Tonemap | 0.238677 | 0.252928 |
| Final copy methods | 0.037411 | 0.045712 |
| Observed Utility geometry | 0.024105 | 0.009685 |

Compute has 400 native / 404 candidate entries across 24 traced frames per arm.
Its single-eye interval is 0.100031 ms below V41's diagnostic interval, but that
cross-run difference is not an isolated SSS saving. Final-copy methods do not
individually identify Burley's CopyResource. Before-world residual is not a
measurement of depth alone. Fog and other-final have no observed callbacks.

## Source-based explanation and next step

The installed Burley entry already calls diffusion only for `MaskTexture.x > 0`;
all other pixels copy source color. V42 additionally preserves unused-eye source
color and retains the full temporary-to-MAIN copy. Earlier Lighting mono may
already eliminate many unused-eye mask pixels, limiting the extra diffusion
savings. This is a plausible explanation from the shader and producer code,
not a measured mask-coverage conclusion. It argues against assuming that half
as many launched groups must remove a large GPU cost.

The next bounded change should identify individual compute costs before choosing
another suppression target. Existing compute observers know the actual bound
shader, and the GPU trace already timestamps entry/exit. Extend the separate
diagnostic trace with shader identity/binding metadata and per-shader duration
accounting, preserving the untraced primary benchmark and all rendering paths.
Require individual compute times to partition the aggregate compute interval,
retain an explicit unknown bucket, and avoid adding waits, extra timestamp pairs
or reflection in the primary render path. This would separate Burley/deferred
from the remaining dispatches and distinguish eye-local image work from shared
light lists or scene preparation. No further identical V42 run is needed now.

Continue investigating early depth/shared work, retained families and tonemap as
well; do not treat any current bucket as a complete second-eye limit. Recover
full AFW preparation/reconstruction after rendering savings are characterized,
then measure net performance with the accepted UI/NPC behavior.

Frozen logs, hashes, report and concise summary:
`tests/artifacts/v42-live-burley-20260913/`.
