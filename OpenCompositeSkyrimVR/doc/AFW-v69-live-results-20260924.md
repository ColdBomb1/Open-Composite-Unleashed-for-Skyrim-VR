# V69 paired native / AFW measurements

The complete native/AFW/AFW/native comparison produced 512 valid samples (128
per phase), zero rejected samples, and 2.68% drift between native controls.
All 32 installed hashes and 275 deployment evidence files matched at capture.
Visual baseline remains the user-accepted V68 pipeline.

| Mode | Rendering | Composition/preparation | Total app work |
| --- | ---: | ---: | ---: |
| Native stereo | 10.1106 ms | 0.0488 ms | 10.1594 ms |
| Full AFW | 8.1075 ms | 2.2536 ms | 10.3611 ms |

Rendering saves 2.0031 ms (19.81%), but added processing costs 2.2048 ms.
Net savings are **-0.2017 ms (-1.99%)** in this run. Do not present the rendering
reduction alone as the AFW improvement. Native comparisons include both native
eyes and have no AFW preparation, caching, or reconstruction.

Phase totals: 10.2953 / 9.8332 / 10.8890 / 10.0235 ms. The AFW halves vary by
1.06 ms, primarily in rendering. These are elapsed GPU intervals, potentially
including CPU queue starvation; not pure shader busy time. XR pacing is measured
separately and excluded. Headset compositor work is not included.

AFW costs: cache/preparation 0.8219 ms; current-eye processing 0.6876 ms;
temporal-eye processing 0.4943 ms; UI 0.1500 ms; output 0.0492 ms.
Current/temporal figures are inclusive parents: do not add their kernels again.
The current eye uses the general reprojection shader despite an identity view.

The game exited; its log contains the pre-existing caught XR teardown exception
0xC0000005. There is no basis to describe the log as error-free or attribute that
teardown exception to this performance experiment.

Frozen run: `tests/artifacts/v69-live-native-afw-20260924-003023/`.
Exact measurements and validity gates: `performance.json` in that directory.

V70 targets the identity current-eye pass and unused omitted-eye camera-motion
generation. It will repeat the same native/full-AFW ABBA comparison. Any V70
speedup remains unmeasured until the next live run.
