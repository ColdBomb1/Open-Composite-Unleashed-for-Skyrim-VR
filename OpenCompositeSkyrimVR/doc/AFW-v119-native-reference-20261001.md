# V119: ordinary native reference

Deployed 2026-10-01T07:26:44.9292541-04:00. Awaiting headset run.

V118 completed the matched-canvas comparison: settled total interval medians
14.740480 ms canvas native and 11.322880 ms finished AFW, a 3.417600 ms / 23.1851%
difference. This is not the gain over ordinary native. Its 3594x2683 source per
eye supplies a 2554x2554 visible crop, about 48% more rendered pixels per eye.

V119 measures original stereo rendering and postprocessing at the normal game
allocation/projection. It does not generate AFW, enlarge the canvas, arm a
selected-eye frame, change shaders, or capture images. This is the missing
reference measurement, not a replacement for the single-eye pipeline goal.

Timing boundaries and the timer implementation are identical to V118: native
player-view entry through queuing the second XR image. The interval includes
possible GPU queue idle and excludes work before player view. Do not present it
as whole-frame app GPU busy time or an accepted V93 performance comparison.

Two 512-pair native blocks measure repeat drift; discard the first 120 sampled
pairs of each. Menus/loading pause measurement. Actual source dimensions, full
XR rectangles, projection tangents and absence of native eye reductions are
required witnesses. The report rejects output/FOV mismatch and drift before
calculating a sequential comparison with V118. Scene equivalence cannot be
proved from these logs; user scene placement is necessary. No visible phase
change is expected.

Run: leave SteamVR resolution unchanged, load the same outdoor save and use the
same position and view as V118. Look steadily at that scene for 60 seconds,
without opening menus or walking. Exit the game and report completion.

Local verification passed: Release backend build, six native-report tests, six
finished-report tests, hardware and WARP pipeline/timestamp/state-restoration
fixtures, seven configuration cases on both devices, and all 150 installed
shader hashes unchanged. The exact V118 Input binary is reused. Installed files
and exactly four marker contents were verified after deployment.

Artifact: `tests/artifacts/v119-native-reference`.
Backend SHA256: `e288c688311939a07f8423a1ca98c524033e33452bfd87ef946cb1202f769217`.
Input SHA256: `c6d834a5682ccb79f6483b3bb6c52d29b52da89678d565bde79d04d9bcd749e6`.
INI SHA256: `36ee1b6275bdfc1bfcde78b53b3c907f9273d046fb5257346d605f3540008de3`.

On completion, archive current installed hashes, four marker contents,
deployment receipt and logs BEFORE restoration. Run the strict report with
`tests/afw_native_reference_report.py`, supplying V118's `timing-report.json`
and archived `OCUnleashedSKSE.log` via `--canvas-report` and
`--canvas-backend-log`. Preserve its errors rather than implying a complete
comparison from incomplete data. Restore using `tests/restore_afw_after_v119.ps1`
and verify the accepted backend, both Input installations, prior INI and removal
of this test's markers.

Remaining implementation work includes unused upstream partner postprocessing,
unsupported render families, reducing coverage overhead without hands/NPC/edge
regressions, and correct per-eye menus while AFW stays active. V118's menu was in
its final native phase, so that run did not verify active-AFW menu re-prime.
