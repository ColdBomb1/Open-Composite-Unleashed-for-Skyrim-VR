# V119 results and full-resolution correction

V119 completed 1,024 original stereo pairs, with 784 settled valid samples
after rejecting the first 120 of each block. There were no invalid query or
producer-stop records. Total median interval was 10.288640 ms, engine median
10.243072 ms and XR upload median 0.045056 ms. Repeat-block drift was 0.417184%.

Archive: `tests/artifacts/v119-native-reference/run-20261001-144805`.
Installed candidate hashes, four marker texts, receipt and all three logs were
preserved before restoring V93 backend, V88 Input in game/Vortex and the exact
prior INI at 2026-10-01T14:48:26.2163586-04:00. Original settings include
`supersampleRatio=1.0` and DLSS enabled; the user's DLSS work remains deferred.

Both V118 and V119 TEST settings used `supersampleRatio=0.70`, a linear dimension
scale (49% of the pixels at 1.0 before Skyrim's own render-size multiplier).
V118 reserved a 3508x2619 canvas for 2492x2492 native display dimensions. Skyrim
actually supplied 3594x2683 per eye, cropped to 2554x2554. V119's ordinary source
and XR output were 2553x2553. Current SkyrimPrefs records
`fRenderTargetSizeMultiplier=1.0500`. Actual textures, not the nominal settings,
are the authoritative measurement witnesses.

The field of view agreed within 0.613 native pixels. However, V118's outward
crop rounding creates a one-pixel visible-grid difference. The strict report
correctly records `sequentialComparison.complete=false`, with no matched-output
saving calculated. Do not weaken the criterion after seeing the data, rescale
times by pixel ratios, or present these results as the user's full-resolution
performance. The earlier user-facing "same visible resolution" wording was too
strong and was corrected explicitly when the user raised resolution.

| Observed interval median | ms | Scope |
| --- | ---: | --- |
| V119 ordinary native | 10.288640 | 2553x2553, reduced resolution |
| V118 canvas native | 14.740480 | 3594x2683 source, 2554x2554 crop |
| V118 finished AFW | 11.322880 | Same enlarged canvas as V118 native |

This is strong directional evidence that canvas overhead consumes the measured
canvas-native saving. It does not prove matched-output net savings or the cause
of every difference across separate process runs. All intervals include possible
GPU queue idle, start at native player-view entry, and exclude preceding work.

## Rendering opportunity under local investigation

`XrHMD::GetHiddenAreaMesh` currently returns no mask for the source-canvas path.
The normal path requests the runtime's visibility mask. This is an additional
rendering-policy difference, independent of the larger source dimensions;
neither the mask's availability in these runs nor its GPU saving is measured.
An ordinary single-eye mask is unsafe because partner rays may need those pixels.

The new offline `DrvOpenXR/AFWSourceVisibility.h` builds a conservative convex
union of both physical eyes' visible triangles, swept from the minimum coverage
depth through infinity. It expands the union by an explicit filter halo plus a
bilinear/raster texel, then partitions the complementary unit square into
nonoverlapping hidden triangles. Invalid or missing masks produce no plan.
No production code includes it; no runtime shading or projection changes.

`OCUAFWSourceVisibilityTests` passed 36 cases and 1,710,944 checks with synthetic
ellipse masks, both physical source eyes, asymmetric FOVs, canted views,
translations, near-to-infinite depths, triangle interiors, filter taps, area,
overlap and invalid-input tests. Synthetic hidden fractions were 15.18%-17.41%
of the expanded source. These are geometry fractions, not measured GPU savings
or the actual headset mask. Unknown filter/exposure/transparent-surface,
mask-lifetime and engine-stencil contracts still prevent live use.
OpenXR mask vertices describe the view's z=-1 plane, as specified by the
[Khronos reference](https://registry.khronos.org/OpenXR/specs/1.0/man/html/XrVisibilityMaskKHR.html).

## V120 reference

V120 uses `supersampleRatio=1.0`, original stereo/postprocessing and no DLSS,
AFW, source canvas or image capture. Exact V119 Input/backend binaries and
V119 log/timestamp protocol are reused. The changed full-resolution INI passes
configuration/export binding smoke on hardware and WARP; all existing V119
proof/source hashes and 150 installed shader hashes are verified. The offline
visibility planner is not linked into those binaries.

Run at unchanged SteamVR resolution: same outdoor save, position and view;
look steadily for 60 seconds without walking or menus; quit/report. No visible
phase switch. Actual full-resolution source and XR output dimensions will be
logged; do not infer them from a setting alone.

Artifact: `tests/artifacts/v120-full-resolution-native`. A completed V120 report
must NOT be compared with V118 or V119's reduced-resolution AFW data. Use
`afw_native_reference_report.py` WITHOUT canvas comparison arguments; its V119
protocol is intentional, annotate the experiment version V120 separately.
Archive with `archive_afw_v120.ps1` BEFORE `restore_afw_after_v120.ps1`.
The next finished-AFW comparison also needs 1.0 and measured matching output.
