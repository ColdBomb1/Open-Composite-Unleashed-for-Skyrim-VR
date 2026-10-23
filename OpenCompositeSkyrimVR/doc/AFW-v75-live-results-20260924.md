# V75 live: 0.8164 ms net saving; large AFW preparation variation

| Mode | Rendering | Preparation/composition | Total app GPU work |
| --- | ---: | ---: | ---: |
| Native stereo | 9.6599 ms | 0.0463 ms | 9.7062 ms |
| Full AFW | 7.2798 ms | 1.6099 ms | 8.8897 ms |

Net saving 0.816440 ms (8.4115%). Gross rendering saving 2.380056 ms;
additional preparation 1.563616 ms. 512 valid timing frames, zero rejected;
31 separate work-counter frames. Native-control drift 2.0657%. Both parsers
pass. All 32 installed hashes, 321 deployment evidence files and visual
settings match. Both eyes confirm the specialized shader; all eight core
shaders loaded precompiled. No comparison overflow or missing records.

Phase totals: 9.6059 / 9.3153 / 8.4642 / 9.8064 ms. AFW quarter means:
phase 1 = 9.3551 / 9.2496 / 9.2061 / 9.4502 ms;
phase 2 = 8.4509 / 8.4403 / 8.4957 / 8.4700 ms.
AFW remains enabled between phases 1 and 2. Their 0.8510 ms difference comes
mostly from preparation (1.9782 versus 1.2416 ms); rendering differs by
0.1144 ms. CPU preparation is nearly unchanged, 0.2614 versus 0.2632 ms.
The slower phase persists through its final samples; extending the initial
exclusion slightly would not resolve it. Do not retain only the faster phase.

Every AFW compositor work-counter sample executes 73,530,304 compute
invocations, in both eyes/phases. Counts do not measure shader complexity,
memory traffic, clocks, queue starvation or scheduling. Recorded copy spans
vary widely within phase 1 (early cache-copy samples include 0.213 and
1.019 ms); phase 2 is consistently near 0.21 ms. This is not proof of a GPU
clock or scheduling cause. No clock or GPU scheduler trace was recorded.
Do not infer GPU idle time by subtracting CPU spans from GPU spans.

The V75 full-sample result is retained as measured. Its phase variation is
much larger than the 0.0266 ms paired offline shader gain. This run neither
establishes a causal live improvement nor establishes a regression from V74.
V74 measured 10.0871 -> 8.7129 ms (1.3742 ms net); V73's unfavorable repeat
also remains preserved. Existing caught 0xC0000005 XR teardown occurred after
the comparison; no new explicit visual verdict was supplied. An optional
question about viewpoint/headset continuity is pending.

Next: unchanged V75 repeat with the same native/AFW ABBA protocol. No shader,
render-policy, setting, cache or settling-rule change. Usual outdoor scene,
headset worn and viewpoint reasonably steady for about 90 seconds, then exit.
Capture with v75-native-world-specialization and label native-afw-repeat;
run both reporters, compare all phases/stages, and preserve all valid samples.

Frozen run: tests/artifacts/v75-live-native-afw-20260924-102737/.
Repeat arming receipt: tests/artifacts/v75-repeat-native-afw-20260924/.
