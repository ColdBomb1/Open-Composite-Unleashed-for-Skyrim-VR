# V43 live results — September 13, 12:56–12:57

The benchmark, deferred/Burley routing, detailed attribution and new per-shader
compute partitions all pass. V43 identifies the remaining compute work without
adding a rendering optimization. No identical repeat is needed.

## Benchmark and coverage

Native stereo rendering is 9.857902 ms; qualified single-eye rendering is
7.165071 ms. Savings are 2.692831 ms / 27.3165%. Rendering plus submission is
9.917794 -> 7.209311 ms / 27.3093%. AFW preparation and generation remain off;
this is not final AFW net benefit or a complete second-eye savings limit.

The completed primary attempt is 1 after one discovery restart. It has 644
accepted samples, distributed 123/176/224/121 across the ABBA blocks. Block
means are 9.853290, 7.152159, 7.177983 and 9.862513 ms. V42 measured 28.6365%
in a different run; this is not a matched V42-versus-V43 build comparison.

The diagnostic attempt is 0, with 48 valid traces, six per eye/block. Its
catalog has 74 shader objects; 18 distinct objects actually occur in the traced
compute work. All observed compute dispatches have captured identities: unknown
ID 0 has zero time and zero calls in both arms. This does not identify work
outside the compute subscriber or assign source names to stripped shaders.

Every per-shader time and dispatch count matches its parent compute interval.
The largest absolute printed-duration partition error is 2.22e-16 ms. There
are 364 native and 365 candidate compute entries. Both ABBA sequences finish,
return to native rendering, and release the reduction policy. Installed hashes
match V43; no runtime files, shaders or settings were changed after this run.

## Per-shader findings

These are separate instrumented scope times, weighted equally by eye/block and
including zeros when an object does not dispatch. They include policy, driver
and scheduling effects. They are not isolated hardware kernel costs or promises
of removable time.

| Shader(s) | Native diagnostic ms | Single-eye diagnostic ms |
| --- | ---: | ---: |
| Burley SSS, ID 66 | 0.351701 | 0.218283 |
| Deferred composite, ID 67 | 0.386749 | 0.212712 |
| Volumetric-lighting blur horizontal + vertical, IDs 73/74 | 0.277888 | 0.281600 |
| Screen-space shadow raymarch pair, IDs 64/65 | 0.261248 | 0.261803 |
| Unnamed/stripped shaders, IDs 25/26/31 | 0.180617 | 0.164608 |
| LightLimitFix cluster building + culling, IDs 5/6 | 0.051200 | 0.051413 |
| Other observed cubemap/probe work | 0.031816 | 0.031980 |
| Total compute | 1.541220 | 1.222399 |

The already-reduced Burley and deferred scopes account for most of the native-
to-candidate compute difference. This supports real work reduction within the
combined candidate, but does not isolate V42's incremental gain over V41:
Lighting mono also changes inputs/mask coverage before those passes execute.

Both raymarch objects and both volumetric blur objects execute once per traced
frame in each arm (24 entries each). The raymarch pair costs 0.133547 + 0.128256
ms on candidate frames. Blur costs 0.097536 + 0.184064 ms. Together these two
unreduced groups occupy 0.543403 ms, about 44.5% of candidate compute.

Raymarch names come from actual shader debug metadata. The unnamed blur objects
match installed ISVolumetricLightingBlurHCS/VCS by declared resource contract
and 256x1x1 / 1x256x1 thread dimensions; source-bytecode equivalence has not been
proved. IDs 25/26/31 remain unnamed with no reflected bindings; do not invent
their source names from thread dimensions alone. Full rankings and metadata are
in `compute-ranking.json` beside the frozen logs.

## Next reduction: the unused eye's screen-space shadow dispatch

Installed RaymarchCS and bend_sss_gpu source already distinguish VR RIGHT and
left variants. Their depth reads reject crossing the packed-eye seam, and
their output writes enforce per-eye x bounds after shared-memory synchronization.
The output consumer in ScreenSpaceShadows.hlsli loads a pixel at screenPosition
from t45; it does not itself sample the other eye.

The corresponding sibling CS source, used only as reference, clears the shadow
texture to white, dispatches each eye separately, optionally runs stereo sync,
then binds the shadow SRV for Lighting. The saved runtime settings currently have
EnableStereoSync=false and EnableFoveated=0. No StereoSync shader/dispatch occurs
in the observed catalog/trace. Preserve those settings; they are evidence about
this run, not permission to disable a quality feature in a general solution.

Next implement an explicitly tagged, qualified unused-eye raymarch reduction.
Do not infer left/right identity from the order of process-local shader IDs or
halve arbitrary Bend wave groups: its traversal uses group-shared data and a
nontrivial dispatch list. Validate the full dispatch/shader/resource domain,
group-uniform control, selected-eye shadow output, seam independence, clear/
consumer behavior, eye alternation and state restoration on GPU. Stereo-sync
enabled configurations need their own dependency solution or native fallback
for this particular pass; they cannot consume missing opposite-eye shadows.
The installed CS DLL differs from the sibling source, so do not deploy that
checkout wholesale or rely on its C++ offsets without binary validation.

Volumetric blur is a subsequent target: installed H/V kernels use group-shared
halo samples and a group barrier, and horizontal reads can cross the packed-eye
seam. Audit both intermediates and boundaries before reducing either pass.
Neither raymarch nor blur is suppressed by V43. Removing one eye's raymarch
alone is a modest step, not a route to the entire 35% gap; continue targeting
larger remaining costs and measure each change.

Candidate non-compute categories remain: retained indexed helpers 0.614553 ms,
tonemap 0.253141 ms, before-world residual 0.904480 ms, other-world residual
0.541973 ms and after-world residual 0.700629 ms. Residuals do not identify
specific depth/shadow/shared work or certify that it can be removed.

## Offline report correction and startup caveat

The initial report's legacy numeric field parser truncated catalog paths at
colons, thread tuples at commas and binding lists at semicolons. The raw logs
retain all metadata. The compute-catalog parser now preserves non-whitespace
tokens; a regression test verifies full paths, namespaces, tuples and binding
lists. All 53 Python tests pass. Regenerating the report leaves every benchmark,
scope duration and validity result unchanged. The initial report is preserved
as `report-before-metadata-parser-fix.json`. No in-game rerun or DLL rebuild is
needed for this offline correction.

Startup also logged six legacy FPMask draw-hook registration failures (status 3),
unlike V42's successful registration. The separate engine-eye draw receipts and
attribution observers validate; no rendering/compute policy loss occurred.
The full AFW first-person-mask path is outside this reconstruction-free test.
Record and resolve the ownership conflict before claiming full AFW/FP readiness;
do not describe the whole startup as error-free or infer a V43-versus-V42
performance difference solely from these logs.

Frozen evidence: `tests/artifacts/v43-live-compute-20260913/`, including three
logs, deployment hash checks, SettingsUser snapshot, report, rankings and summary.
