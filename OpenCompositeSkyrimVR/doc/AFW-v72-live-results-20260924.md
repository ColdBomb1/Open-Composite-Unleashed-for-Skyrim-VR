# V72 native / AFW results

512 valid ABBA samples, 128 per phase, zero rejected. All 32 installed hashes,
279 deployment evidence files and visual settings match.

| Mode | Rendering | Preparation/composition | Total app work |
| --- | ---: | ---: | ---: |
| Native stereo | 10.5868 ms | 0.0469 ms | 10.6337 ms |
| Full AFW | 7.6465 ms | 1.2982 ms | 8.9448 ms |

Gross rendering saves 2.9403 ms; additional preparation costs 1.2514 ms.
Net saving: **1.6889 ms (15.88%)**. Native controls drift 5.24%.
Phase totals: 10.9122 / 8.9392 / 8.9503 / 10.3552 ms; the AFW phases
differ by only 0.0111 ms. Elapsed GPU intervals can include CPU queue starvation.
XR pacing is excluded; headset compositor work is not included.

Input receipts confirm scopeOnly=1/capture=0/legacyPlanes=0; backend receipts
confirm both-eye scopeOnly=1/nativeReady=1/legacyResolveAllowed=0. Both eyes also
retain regional depth extraction and current-eye identity copies; UI composes
directly. Complete AFW pipelines are present; native controls contain no AFW work.
At sequence 15373 immediately before exit, native visibility is unavailable in
both eyes (S_FALSE); these are outside the completed comparison. The existing
caught 0xC0000005 XR teardown exception also remains. Neither is hidden from
the receipt. The user reported completion; an explicit visual verdict is pending.

Inclusive AFW stages: cache 0.5368 ms, current eye 0.0595 ms, temporal eye
0.5025 ms, UI 0.1039 ms, output 0.0466 ms. Cache includes texture copies
0.2182 ms, depth extraction 0.1077 ms, camera motion 0.0596 ms and residual
0.1512 ms. Temporal includes history 0.2134 ms, stereo depth 0.1303 ms,
stereo color 0.0528 ms, native-hands/fill 0.0869 ms, residual 0.0191 ms.
Do not add these child stages again to their parents.

V71 to V72: AFW rendering falls 0.3615 ms and composition falls 0.2663 ms.
Native rendering rises 0.6552 ms across those runs, so the entire increase in
gross saving cannot be credited to the mask optimization. V72's same-run
2.9403 ms rendering saving approaches V59's 3.3199 ms blank-partner experiment,
while retaining native hands/UI and completed warp generation. The remaining
0.38 ms difference is not an isolated measure of any specific render pass.

No visual shader or setting changed for V72. Next investigation: offline GPU
replay of the accepted reconstruction kernels, with exact output comparisons,
to reduce generation cost without requiring a headset run for every candidate.

Frozen run: `tests/artifacts/v72-live-native-afw-20260924-022026/`.
