# V71 native / AFW results

512 valid ABBA samples, 128 per phase, zero rejected. All 32 installed hashes,
284 deployment evidence files and visual settings match.

| Mode | Rendering | Preparation/composition | Total app work |
| --- | ---: | ---: | ---: |
| Native stereo | 9.9316 ms | 0.0464 ms | 9.9780 ms |
| Full AFW | 8.0080 ms | 1.5645 ms | 9.5725 ms |

Gross rendering saves 1.9236 ms; additional composition costs 1.5181 ms.
Net saving: **0.4055 ms (4.06%)**. Native drift 2.09%.
Phase totals: 9.8738 / 9.9907 / 9.1543 / 10.0823 ms. The AFW phases differ by
0.8365 ms. These elapsed GPU intervals may include CPU queue starvation.
XR pacing is excluded; headset compositor work is not included.

Both eyes confirm regional depth extraction and current-eye identity copies.
UI confirms direct=1 scratchCopies=0. Accepted AFW samples contain the complete
pipeline and native controls contain no AFW stages.

Inclusive AFW stage means: cache 0.7309 ms, current eye 0.0703 ms, temporal eye
0.5483 ms, UI 0.1067 ms, output 0.0460 ms. Cache includes camera field 0.0805 ms,
texture copies 0.2414 ms and depth extraction 0.1336 ms, leaving 0.2754 ms.
Do not add child stages again to their inclusive parents.

AFW preparation/composition fell from V69's 2.2536 to 1.5645 ms (0.6891 ms).
That cross-run difference is supporting evidence, not an isolated treatment
measurement: native baselines and scene/scheduling conditions also changed.
The remaining rendering gap versus V59's 3.3199 ms blank-partner saving is still
under investigation. Restored stereo lighting alone does not explain it.

User reported completion only; V71 has no explicit visual acceptance yet.
The game exited with the existing caught 0xC0000005 XR teardown exception.

Next target: legacy player geometry-mask redraws, four stereo clears, resolve
and copy are discarded when native original-PS coverage replaces the mask.
Retain live ancestry for native material routing and keep diagnostic collection.

Frozen run: `tests/artifacts/v71-live-native-afw-20260924-020104/`.
