# V76 follow-up: two Burley experiments rejected; V76 remains installed

The V76 comparison measured native 10.6937 ms and full AFW 8.7724 ms,
including preparation. Rendering saved 3.1022 ms, added preparation cost
1.1809 ms, and the net saving was 1.9213 ms / 17.97%. The native endpoints
drifted 8.61%, so this is an approximate saving, not proof of an improvement
from V76's diagnostic instrumentation. All 512 timing samples are retained.
See [the live results](AFW-v76-live-results-20260925.md).

The separate diagnostic frames placed Burley skin lighting at about 0.43 ms.
Two offline experiments preserved its pixel calculations and full stereo
output, including the temporary texture that Community Shaders copies back
to its main color target. Neither is suitable for deployment on current
evidence. The `v77` artifact name reserves an investigation number; **there
is no deployed V77 build and no new headset test is armed**.

## Experiments and measurements

1. Classify 16x16 tiles on the GPU, copy non-skin pixels, then run the original
   Burley calculation through an indirect dispatch only on tiles containing
   skin. This avoids the large shader for empty tiles, but adds classification,
   a tile append buffer, a counter copy and another dispatch.
2. Keep the original single dispatch and pixel calculation, changing its
   thread group from 8x8 to 32x8. This has no tile-list setup cost.

Paired GPU timestamp medians in milliseconds, at a 5156x2578 stereo domain:

| Synthetic skin coverage | Native for tile-list test | Tile-list candidate | Native for 32x8 test | 32x8 candidate |
| --- | ---: | ---: | ---: | ---: |
| 0% | 0.7521 | 0.8886 | 0.7009 | 0.6963 |
| 1% | 0.9318 | 0.9596 | 0.7506 | 0.7414 |
| 5% | 1.4607 | 1.8824 | 0.8945 | 0.8755 |
| 25% | 10.0260 | 9.7445 | 5.8670 | 6.0109 |
| 100% | 129.0130 | 101.3620 | 82.7740 | 80.9887 |

Only compare each candidate to its own interleaved native reference. The
two separate benchmark sessions had substantially different absolute times.
The tile-list candidate regressed at low coverage; 32x8 had small gains in
some cases and regressed at 25%. No consistent improvement was established.

These are synthetic screening benchmarks, not replayed game captures.
Inputs and output use RGBA32_FLOAT, whereas the captured game's inputs use
packed color/normal/mask formats and R16 depth. Coverage is a stripe in each
eye, with mixed skin amounts and human classifications. The large diffusion
radius makes dense cases much more expensive than the observed live pass.
These numbers must not be reported as achievable live AFW savings. A future
candidate needs captured-format/material tests and stable paired performance
before integration. The whole-texture copy-back remains required.

## Validation and retained work

- The source/include snapshot comes from the installed shader. No installed
  shader, game DLL, setting or shader-cache file was modified.
- GPU output comparisons are exact for all 265,843,360 float components in
  each full-resolution benchmark; no numerical tolerance was used.
- The tile-list debug test passes 1,997,280 exact component comparisons on
  hardware and WARP, including widths 34, 66 and 5156 with partial tiles and
  an eye boundary through a tile. No D3D warning/error was reported.
- Poisoned output verifies that both candidate stages together initialize
  every valid output pixel. Empty lists and fully covered tiles are included.
- The standalone test target is excluded from normal builds. Its source,
  executable, generated HLSL/DXBC, include snapshot and logs are retained in
  `tests/artifacts/v77-burley-sparse-investigation/` with an evidence manifest.

The frame-cache audit also found no copy that can simply be removed. Cache
color must remain separate from the UI-composited output, raw and camera
motion are used to distinguish animated NPCs from camera movement, and the
native target depth/mask are used for world visibility and hands. This is not
a claim that the cache pipeline cannot be optimized. A larger change could
write producer results directly into the cache's owned generation, but must
preserve its publication, resize, failure, capture and UI/history contracts.

V76 remains installed. The next useful work is offline evaluation of producer
and cache integration or finer attribution inside the retained world scope;
another unchanged headset comparison would not decide either question.
