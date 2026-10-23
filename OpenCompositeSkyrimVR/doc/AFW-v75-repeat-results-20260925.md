# V75 repeat: 0.8805 ms net saving; rendering varies

| Mode | Rendering | Preparation/composition | Total app GPU work |
| --- | ---: | ---: | ---: |
| Native stereo | 10.1615 ms | 0.0473 ms | 10.2088 ms |
| Full AFW | 8.0420 ms | 1.2863 ms | 9.3283 ms |

Net saving 0.880487 ms (8.6248%). Gross rendering saving 2.119531 ms;
additional preparation 1.239044 ms. Both reporters pass: 512 valid timing
frames, zero rejected; 31 separately excluded counter frames. Native controls
drift 4.3896%. All 32 installed hashes, 321 deployment evidence files and
settings match. Both eyes selected the specialized shader; eight core shaders
loaded precompiled. The unchanged repeat marker was consumed; game stopped.

Phase totals: 10.4329 / 9.9127 / 8.7440 / 9.9847 ms. AFW quarter means:
phase 1 = 9.9890 / 9.9942 / 9.8073 / 9.8602 ms;
phase 2 = 8.7266 / 8.8059 / 8.7720 / 8.6713 ms.
AFW stays enabled between phases 1 and 2. Rendering is 8.6016 versus
7.4824 ms; preparation is 1.3111 versus 1.2615 ms. Most of the 1.1687 ms
phase difference is now rendering (1.1192 ms), unlike the first V75 run,
where most of the difference was preparation. Native phase 0 also varies
before AFW is enabled. This does not support a simple preparation warm-up
explanation. Retain all samples, including the slower AFW phase.

CPU rendering is 5.9077 / 5.7702 ms in the two AFW phases; CPU preparation
is 0.2343 / 0.2378 ms. Compositor compute invocations remain exactly
73,530,304 in every AFW work sample. Render invocation counts do not show
a clear extra workload accounting for the slower phase, but counts are not
execution time or memory bandwidth. No clock/scheduler trace was collected;
the cause remains unproven. Never infer GPU idle by subtracting CPU time.

AFW inclusive preparation means: cache 0.5457 ms (copies 0.2220, depth
extract 0.1106, camera motion 0.0604); temporal eye 0.4718 (history 0.2024,
stereo depth 0.1341, color 0.0289, native hands 0.0866); current copy
0.0590, UI 0.1091, output 0.0504. Nested spans must not be added twice.

The result does not establish the live benefit of V75's 0.0266 ms standalone
shader optimization against V74. Prior positive, negative and rejected runs
remain frozen. Existing caught XR teardown exception occurred after the
comparison; no explicit new visual verdict. Next work profiles retained game
passes together before changing stereo lighting needed by native hands.

Frozen run: tests/artifacts/v75-live-native-afw-repeat-20260925-050509/.
