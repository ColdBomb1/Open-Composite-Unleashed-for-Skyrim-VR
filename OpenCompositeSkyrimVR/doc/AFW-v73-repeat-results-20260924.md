# V73 repeat: stable native controls, no measured net gain

512 valid ABBA timing frames, no rejected frames. All 32 installed hashes,
287 deployment files and visual settings match V73. No new explicit visual verdict.

| Mode | Rendering | Preparation/composition | Total app work |
| --- | ---: | ---: | ---: |
| Native stereo | 9.6418 ms | 0.0461 ms | 9.6879 ms |
| Full AFW | 8.0938 ms | 1.6469 ms | 9.7407 ms |

Rendering saves 1.5479 ms; additional preparation costs 1.6008 ms.
Net saving is **-0.0528 ms (-0.55%)**. This is a protocol-valid negative
result; do not discard it or loosen the established 10% native-drift limit.
Native controls drift only 0.2526%. Phase totals are
9.7001 / 10.0127 / 9.4687 / 9.6757 ms. The AFW phases differ by 0.5440 ms.

The user saw 8.8 ms at times and asked whether switching had settled. The
existing protocol excludes 64 qualified frames after each phase starts. First
samples arrived about 1.21 seconds after enabling AFW, and 0.89 seconds after
starting the second AFW phase. The latter does not toggle AFW or invalidate
history. Four chronological 32-sample AFW block means are:

- Phase 1: 10.0815, 10.0662, 9.9049, 9.9983 ms.
- Phase 2: 9.4916, 9.4425, 9.5301, 9.4107 ms.

This is not just a short post-switch spike. Lower instantaneous readings are
compatible with these full-phase averages; the overlay's sample identity and
interval are not established. Retain all samples and inspect phase/mode age
in the next measurement, rather than selecting the lowest timing window.
Full block statistics are in phase-time-series.json beside the captured logs.

AFW cache mean/median is 0.6985/0.5376 ms; temporal reconstruction
0.6233/0.5356 ms; native-hands/fill 0.1404/0.0809 ms. Multiple stages have
long tails, including copies. These are elapsed GPU intervals and may include
CPU queue starvation or GPU preemption; the cause is not established. XR
pacing is excluded. No headset-compositor duration is included.

Seven core shaders loaded precompiled. No shader compilation is evidenced
inside the comparison. Input/backend receipts retain both-eye native masks,
scene reduction, restored policy and zero state failures. The existing
caught 0xC0000005 XR teardown exception remains outside the comparison.

Code inspection found that each completed sampled frame synchronously flushes
19 profiling log lines on the render thread. This may perturb subsequent
frames; it does not prove the cause of the timing discrepancy. V74 will defer
comparison records until all measured intervals end and collect CPU stage
spans plus separate D3D11 pipeline-statistics samples. Counter frames must not
enter the ordinary GPU averages. No shader, render policy or visual setting
changes are needed to collect these diagnostics.

Frozen evidence: tests/artifacts/v73-live-native-afw-repeat-20260924-025807/.
V72's 1.6889 ms net result was not reproduced here. Neither the invalid first
V73 comparison nor the old positive V72 comparison supersedes this result.
