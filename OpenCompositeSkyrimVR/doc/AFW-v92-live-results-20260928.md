# V92 live comparison: shared world snapshots retained

V92 is retained. The user reports "No new visual problems" for hands, moving
NPCs, menus and periphery. Existing locomotion seams remain deferred to the
separate quality pass. No new runtime deployment or headset test is needed for
this change, and no request marker is armed.

All costs below are milliseconds of GPU elapsed time, excluding pacing.
Rendering includes the world/UI boundary snapshot work; preparation includes
cache, reconstruction, UI and submission work. These are whole-path costs.

| Mode | Rendering | Preparation | Total | Saving vs native |
| --- | ---: | ---: | ---: | ---: |
| Native stereo | 10.439905 | 0.046928 | 10.486833 | - |
| Previous AFW color path | 7.490356 | 1.108056 | 8.598412 | 1.888421 / 18.01% |
| V92 shared snapshots + fused UI | 7.511305 | 1.016640 | 8.527945 | 1.958888 / 18.68% |

V92's observed incremental total improvement is **0.070467 ms**, about 0.82%
of the previous AFW total. Preparation improves by 0.091416 ms, while rendering
is 0.020949 ms higher in the shared phases. Do not report the preparation
difference alone as a whole-frame improvement. The underlying rendering
reduction remains about 2.93 ms before the additional 0.97 ms preparation cost.

The targeted cache-texture stage improves by 0.057796 ms and the current-eye
copy by 0.036428 ms. UI cost is effectively unchanged (0.104296 vs 0.104660 ms).
Those children support the intended reduction in color transfers; their times
overlap the preparation total and must not be added to it. Reconstruction and
native hands remain enabled. No quality feature was disabled for this gain.

## Capture and measurement limits

Artifact: `tests/artifacts/v92-live-world-snapshot-20260928-043439/`.
The native/copied/shared/shared/copied/native comparison completed all six
phases: 768 ordinary timing samples and 47 separate diagnostic samples, zero
drops. Both shared cache and fused UI execution follow the required 0/1/1/0
schedule in AFW phases 1-4. No timing samples were removed during analysis.

| Phase | Mode | Total ms | Preparation ms |
| --- | --- | ---: | ---: |
| 0 | Native | 10.727071 | 0.047152 |
| 1 | Copied | 8.570971 | 1.109368 |
| 2 | Shared | 8.465637 | 1.025920 |
| 3 | Shared | 8.590252 | 1.007360 |
| 4 | Copied | 8.625852 | 1.106744 |
| 5 | Native | 10.246595 | 0.046704 |

Repeated phase-mean drift is 4.58% native, 0.64% copied and 1.46% shared,
passing the reporter's existing 5% check. This does not imply a stationary
scene: phase 0 quarter means range from 9.86 to 11.58 ms. All quarters remain
included. The 0.07 ms difference is a modest observed gain, consistent with
offline replay, not a guaranteed gain in every scene or proof at that precision.
GPU elapsed spans can include scheduling gaps and do not directly predict FPS.

Both AFW paths request the V90 queue policy. Actual queued execution is logged
in all four AFW phases, but phases 1 and 4 also log conservative repair fallback
around mode switches. The old validator rejected mixed receipts. The updated
V92 policy comparison permits this normal safety fallback while requiring
positive queued execution in each phase and exposing `executionWarnings` and
`exclusivelyQueuedReceipts=false`. V90 dense-versus-queue validation stays strict.
These receipts have no measurement age, so this run does **not** certify that
every measured frame used queued repair. We have not retrospectively excluded
any fallback or inferred its duration. Initial rejected reports are preserved
under `initial-analysis/` for audit.

The diagnostic and retained-rendering reporters also now recognize V92's six
phases and label copied/shared groups correctly. 110 focused report regression
tests pass, including fallback disclosure without changing timing samples,
missing/invalid execution rejection, and six-phase cost conservation.

## Deployment and follow-up

All 32 installed binaries/configuration/shader files match the deployment
receipt; CS settings also match. Backend remains
`b36ce65d009c27b2b3549b7e0af93548556740c354b6a69f36236db2d579b8a7`.
Input remains V88. Only offline reporting and documentation changed in this
evaluation. The frozen analysis script, sources, raw logs and hashes reproduce
the results without relaunching Skyrim.

The remaining costs still favor investigating renderer ownership and retained
work before requesting more small-change headset tests. Separate diagnostic
frames attribute about 5.38 ms to issued draws, 0.67 ms to transfers, 0.42 ms to
Burley, 0.28 ms to screen-space shadow raymarch, and 0.26 ms to deferred compute.
These include instrumentation overhead and are **not** removable budgets.
The largest draw identity is about 1.15 ms but lacks shader names; it must be
identified before deciding whether any work can be eliminated.

V91's depth/visibility replacement and V89's sparse late-color paths remain
unqualified. Do not trade correctness for their nominal savings or repeat the
failed partner-depth suppression. Use the archived captures/ledgers to establish
a complete ownership and fallback contract before another live experiment.
