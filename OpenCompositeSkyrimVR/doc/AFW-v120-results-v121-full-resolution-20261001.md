# V120 native result and V121 full-resolution AFW comparison

V120 completed at the full configured linear scale, `supersampleRatio=1.0`.
The actual original source and XR images were **3647 x 3647 per eye**, with
original stereo rendering and postprocessing, no AFW, no source canvas and no
rendering reduction. The game's recommended size was 3560 x 3560; Skyrim's
`fRenderTargetSizeMultiplier=1.0500` accounts for the larger actual allocation.

| Settled GPU timestamp interval | Median |
| --- | ---: |
| Original native, player-view entry through second XR image queued | 19.786752 ms |
| Engine portion | 19.633152 ms |
| XR uploads | 0.133120 ms |

The two blocks produced 784 settled samples, after rejecting the first 120 in
each block. Their total medians were 19.697152 and 19.924992 ms, a 1.1435% drift.
The report verifies both actual output grids/FOVs and the absence of reduction.
These intervals include possible GPU queue idle and exclude work before native
player-view entry. They are not the overlay's whole-frame app GPU busy time.
The user reported completion, without an additional visual assessment.

The archive is `tests/artifacts/v120-full-resolution-native/run-20261001-150523`.
Installed candidate hashes, all four marker texts, deployment receipt and three
logs were preserved before restoration. The exact previous V93 backend, V88
Input in game/Vortex, prior INI and absence of markers were verified at
15:05:24 EDT. The log protocol remains V119 because its timing code was reused.
No performance comparison against reduced-resolution V118/V119 is permitted.

## V121 installed, awaiting headset measurement

V121 uses the V118 finished-eye renderer and Input binary at full configured
scale 1.0, with DLSS and other upscalers off. Its actual source canvas, visible
crop and XR sizes will be checked from runtime witnesses. A matching scale
setting alone is insufficient to declare an equal-resolution comparison.
The strict native comparator still rejects unequal visible dimensions; no
rounding criterion has been weakened. Do not scale old timings by pixel count.

The schedule is four 512-pair blocks: canvas native, finished AFW, finished AFW,
canvas native, excluding the first 120 samples per block. This separates the
savings inside the enlarged canvas from its cost over ordinary native. Use
the V120 original-native report for the latter only after grid/FOV checks.
Scene equality is not automatically established across process runs.

The only backend change is a one-time, marker-gated CPU visibility audit in
`XrHMD.cpp`, outside the canvas mutex. It reads both indexed visible masks from
the OpenXR runtime and logs their vertices, transforms, FOVs and a hypothetical
conservative union in source-canvas space. It covers near depth 5/27 m through
infinity, with a two-percent filter halo plus one raster/bilinear texel.
No rendering mask, projection, image, shader, dispatch or post filter changes.
No image readback is added. Failure/unavailability of this audit does not
reject or stop the AFW rendering benchmark.

The geometry fraction is not a measured GPU saving. Filter extent, exposure,
transparency, stencil policy and mask lifetime still require certification
before omitting source pixels. The observer uses the recommended grid; actual
Skyrim allocation is witnessed separately. A normal single-eye hidden mask
cannot safely be applied to a source that supplies both eyes.

Local validation: release backend builds; all shaders reused; unchanged GPU
rendering and timing sources verified against the frozen historical proof;
hardware/WARP pipeline and original final-shader proofs reused by hash;
three geometry-report tests pass; 36-case, 1,710,944-check synthetic geometry
proof retained; fresh full-scale production configuration/binding checks pass
on hardware and WARP. All 150 installed shader files remain unchanged.

V121 backend SHA256:
`00d68b63977608f5251a4659b891f6393058bdc67dd9ca4942a73123d7d07a60`.
Exact V118 Input:
`c6d834a5682ccb79f6483b3bb6c52d29b52da89678d565bde79d04d9bcd749e6`.
Test INI:
`0843886a21ddc1dbc1c3c2a9555e2bcfb62dfc0ab506f661fe48d3c388d4e621`.

Deployment was verified at 15:18 EDT. Artifact:
`tests/artifacts/v121-full-resolution-afw`; nine markers comprise the eight
V118 renderer/timing markers plus `FinishedEyeVisibilityAudit.request`.
Exact prior-file rollback backups, frozen checkpoint, proof and receipt are
retained. No game was started by the setup tools.

Load the same outdoor save/position/view as V120, leave SteamVR resolution
unchanged, hold the view steady for 90 seconds without walking or menus, then
quit and report. No intentionally blank or white eye is expected.

On completion, run `archive_afw_v121.ps1` **before restoration**. Parse renderer
timings with `afw_finished_compare_report.py --version V118` and the mask audit
with `afw_visibility_coverage_report.py`. Compare only with V120 using the strict
native comparator. Then run `restore_afw_after_v121.ps1` and verify restoration.

The standing goal remains all Skyrim rendering/postprocessing on one alternating
source eye, then partner reconstruction and direct XR submission, with correct
per-eye menus while AFW remains active. This is not yet achieved: upstream
tone map/exposure/bloom remain full, and menus still suspend this diagnostic.
