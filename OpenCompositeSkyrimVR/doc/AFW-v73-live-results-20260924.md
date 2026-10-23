# V73 live results: native comparison rejected for drift

The run completed all four phases: 512 individually valid frames, 128 per
phase, zero rejected frames. The installation matches all 32 recorded hashes,
287 frozen deployment evidence files and settings. Native-hands/mask policy
receipts and complete AFW stages pass. Native controls contain no AFW work.

| Phase | Rendering | Preparation/composition | Total app GPU work |
| --- | ---: | ---: | ---: |
| Native before | 10.0020 ms | 0.0473 ms | 10.0493 ms |
| AFW first | 7.5240 ms | 1.2701 ms | 8.7941 ms |
| AFW second | 7.5223 ms | 1.2651 ms | 8.7874 ms |
| Native after | 11.1877 ms | 0.0470 ms | 11.2347 ms |

Native controls drift **11.139%**, exceeding the existing 10% limit. The
comparison is rejected; do not publish a new net saving or soften the threshold.
V72's 1.6889 ms / 15.88% remains the latest accepted native comparison.

AFW phases differ by only 0.006705 ms. Descriptively, AFW rendering averages
7.523122 ms, preparation/composition 1.267604 ms, total 8.790726 ms.
Preparation falls 0.030628 ms versus V72; reconstruction falls from 0.502548
to 0.464464 ms. Stereo color falls from 0.052848 to 0.029068 ms, history from
0.213388 to 0.207808 ms, native hands/fill from 0.086900 to 0.083256 ms.
Cache cost rises from 0.536780 to 0.543932 ms. These cross-run observations
support the expected direction but do not isolate the scheduling change.
Inclusive stages overlap their children. GPU elapsed time may include CPU
queue starvation; XR pacing and headset compositor work are excluded.

Comparison began at 02:45:40.337, about 2.4 seconds after the loading menu
closed, and completed at 02:46:18.142. The first journal menu receipt is at
02:48:28, well after measurement. No menu contamination appears in this window.
The reason for native drift is not established. An optional user question
about movement is pending; completion alone is not a visual acceptance.
The previously seen caught 0xC0000005 XR teardown exception remains.

Keep V73 installed. Re-arm the unchanged build's native/AFW/AFW/native
comparison for a repeat at the same outdoor save and stable viewpoint.
Do not edit settings or clear shader caches. No texture capture is needed.

Run: `tests/artifacts/v73-live-native-afw-20260924-024907/`.
