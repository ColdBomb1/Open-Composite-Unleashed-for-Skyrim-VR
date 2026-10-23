# V74 live result: 1.3742 ms net saving (13.62%)

| Mode | Rendering | Preparation/composition | Total app work |
| --- | ---: | ---: | ---: |
| Native stereo | 10.0313 ms | 0.0558 ms | 10.0871 ms |
| Full AFW | 7.4417 ms | 1.2711 ms | 8.7129 ms |

512 valid ordinary timing frames, zero rejected; 31 separate work-counter frames.
Both performance and diagnostic reports pass. Native controls drift 2.5552%.
All 32 installed hashes, 288 deployment evidence files and visual settings match.
Gross rendering saving is 2.5896 ms (25.81%). Extra preparation costs 1.2154 ms,
leaving 1.3742 ms / 13.62% net. GPU elapsed is not exclusive shader execution
and excludes XR pacing and the headset compositor.

Phase totals: 10.2159 / 8.7915 / 8.6342 / 9.9582 ms. Chronological AFW quarter
means: phase 1 = 8.8022 / 8.7606 / 8.7240 / 8.8792 ms; phase 2 = 8.5046 /
8.6044 / 8.7821 / 8.6458 ms. There is no large early AFW spike followed by a
settled fast tail. Mode age continues across the AFW phases as intended. The
user's previously observed 8.8 ms is consistent with this run. This does not
invalidate V73's protocol-valid negative result or prove logging caused it.

CPU spans excluding XR pacing: native rendering 5.1231 ms, preparation 0.1187;
AFW rendering 5.8622 ms, preparation 0.2162. CPU and GPU overlap and must not
be added or subtracted to infer idle time. Preparation GPU stages are now
consistent: cache 0.5354 ms, current-eye copy 0.0582, temporal reconstruction
0.4746, UI 0.1057, output 0.0483. Cache includes copies 0.2159, extraction
0.1102, camera field 0.0590 and residual 0.1503. Temporal includes history
0.2080, stereo depth 0.1333, stereo color 0.0299 and hands/fill 0.0845.
Inclusive child stages must not be added to their parents again.

Work queries have separate identities and never enter performance averages.
They confirm reduced geometry/pixel work, while render-stage compute work
increases with AFW support passes. Invocation counts are not GPU cost: shared
shadow, screen-space and native-player work differ greatly per invocation.
The raw per-eye counts and stage timings are retained in submission-diagnostics.json.
No missing work-counter coverage, buffer overflow, query rejection or shader
compilation occurred during the comparison. Existing caught XR teardown is
outside it. User reported completion; no new explicit visual verdict supplied.

Next optimization under offline investigation: reject stereo destinations
already covered by valid same-eye history before reading the source hand/body
neighbourhood. Both tests are read-only and retain the same rejection rules.
Require exact intermediate atomic winners and final color/depth/motion on saved
captures plus moving-NPC, border and native-hand regressions before deployment.
Do not claim live gain from standalone timing.

Frozen run: tests/artifacts/v74-live-native-afw-20260924-032705/.
