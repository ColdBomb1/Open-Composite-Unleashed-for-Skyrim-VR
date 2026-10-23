# V36: engine mono draw experiment

Status: built, offline validated, installed in game and Vortex; live visual
validation and the performance comparison are pending. This is the first
bounded engine-path experiment, not completion of second-eye elimination.

## Change

Input hooks the verified Skyrim 1.4.15 indexed draw helpers at `dbdd00` and
`dbde30`, inside the verified `Main_RenderWorld` scope (`1323b10`). For qualified
Lighting draws it temporarily clears the renderer's stereo byte (`3181708`).
The original engine helper then chooses **DrawIndexed**, including right-source
frames. The five-argument dynamic-index helper retains its fifth argument.
This bypasses the engine's extra eye instance rather than changing a D3D draw's
instance count after submission. The existing late AFW behavior remains for
unsupported draws. Object-instanced, GS, indirect, grass, and other shader
paths are deliberately outside this initial coverage.

A small extension to the installed CS `Common/VR.hlsli`, conditional on
`LIGHTING`, adds a 16-byte `AFWEngineEyeV1` constant buffer at b7. Only Lighting
defines that macro in the installed shader tree. The other existing b7 user,
RunGrass, is outside it. VS and PS use the explicit physical source eye; vertex
placement stays packed stereo even when engine stereo constants are zero.
The normal camera arrays, current/previous transforms, viewport and default
camera index remain intact. Static, skinned and landscape variants compile.

Both actual bound shader objects must carry metadata derived from reflection
of that exact b7 buffer name, slot and size. New device VS/PS creation is
observed starting at plugin load (D3D device factory hooks), with a data-loaded
attachment fallback. Unsupported/unobserved/old shaders retain original
rendering. No inference from a technique name alone. The guard also requires
AFW's qualified current main depth/color domain and excludes Utility depth,
first-person/player scopes, native replays and the exact UI producer.

CPU stereo and b7 bindings restore on scope exit. If the helper uploaded mono
GPU state, restoration calls the current engine `SetDirtyStates(false)` entry,
preserving its existing CS chain. It first marks vertex/GS state dirty: the
native function otherwise skips its stereo comparison when all dirty flags
are zero. The audited cached BYTE at `3181630` is read, never overwritten.
If it already reports stereo, the extra flush is unnecessary. This restoration
cost is part of the measured candidate. It is necessary because following
direct CS/UI work might consume GPU constants without another engine draw.

No local development CommunityShaders.dll or shader tree was substituted.
The installed CS is RC59 and differs from `cs-pl-vr`; the overlay was generated
from its actual installed include using `tests/patch_afw_engine_eye.py`.
The sibling repo has no new changes from this implementation.

## Measurement

`Data/SKSE/Plugins/AFWEngineEye.ini` opts in:

```ini
[Experiment]
enabled=1
profile=1
```

Once supported draws are observed, four 256-world-frame blocks compare
current AFW, engine AFW, engine AFW, current AFW (ABBA). AFW remains enabled.
After the comparison, engine mode remains enabled; profiling ends. These
blocks are measurement intervals, not startup readiness delays. `profile=0`
enables candidate behavior immediately without the ABBA experiment; default
`enabled=0` installs no experimental hooks.

- Existing OC completed app-GPU samples are logged with serial and original
  begin tick; no extra production GPU timer or timing lease is enabled.
- A bounded asynchronous pipeline-statistics query samples Main_RenderWorld
  every seven frames, alternating source-eye coverage. It records IA work,
  VS/GS/PS invocations, world CPU time and actual mono DI receipts.
- There is no additional disjoint timer nested inside OC's app timer. The
  [D3D11 query documentation](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_query)
  recommends invoking timestamp-disjoint queries once per frame or less.
- No GetData wait, Flush or blocking readback is introduced into runtime.
- Control interruptions invalidate profiling; unsupported rendering continues
  normally. An unexpected instanced draw inside a mono helper disables the
  experiment. Requested and observed mono counts are independently logged.

Analyze Input's log with `tests/afw_engine_eye_report.py`. It requires all ABBA
boundaries, both eyes' pipeline samples, actual DI receipts, unchanged supported
shader counts, and enough app GPU samples. It excludes 100 ms on both ends of
each block to avoid assigning delayed GPU results to the wrong mode. Missing
or invalid evidence produces no savings claim. Shader compilation during the
comparison requires a repeat with the resulting cache, not a claimed speedup.

This compares against current V35-style AFW, not AFW off. It does not yet break
out warp, depth, copies, compute and postprocessing individually. Both camera
preparation and unconverted rendering work still exist. The user's earlier
10.9/10.4 ms report is not a measurement of V36.

## Validation and deployment

- Release Input build passed; only existing Main.cpp warnings.
- Hardware and WARP debug: 1024 exact per-eye pixel comparisons each; both
  phases match the selected half of an original stereo draw; subsequent stereo
  output is unchanged after CPU flag, b7 and GPU state restoration.
- Six real installed Lighting variants accepted by shader reflection: static,
  skinned, landscape, VS and PS. Ordinary/untagged shaders rejected.
- Zero-dirty native restoration regression and asynchronous statistics passed.
- Persistent native runtime integration: 1486 checks passed.
- Five report validation tests passed (valid ABBA, incomplete, changing shaders,
  unconfirmed draw, interrupted run).
- The representative PS warning in ShadowSampling.hlsli also occurs when
  compiling the original installed shader; no new shader warning identified.

Artifacts: `tests/artifacts/v36-engine-eye/` including build/test logs,
compiled validation shaders, overlay, and `deployment.json`.

Backup: `build_clean_vs/afw_backups/20260911-134600-engine-eye-v36/`.
It contains both original Input DLLs, both original shader includes and config
existence records. Prior Input V35 SHA256:
`06F5FD49C114441AA5E70EE4B0402A68A3D8BE74D20FE88D2024679B2154D596`.

Installed Input V36 SHA256:
`4250E9BE78D5F616C655B3C4736767504168E8C175F7E43EDDCC5DEFF81BFDFC`.
Patched VR include SHA256:
`FC037EC5C782ABE9DBF071E7B439783F9999ED5FDCB70EB7D6B302BDF014D450`.
Original include SHA256:
`DAAF9A7D29B2C90AB6C6E2736530E2C465FF450190FEB8F2019DBBEFD27BC2CC`.

OC remains V33, SHA256
`09EFA72673F8251FF32834F3BE94E1F542AECC04B79DE9F7DFA2E3991C780D34`.
CommunityShaders.dll remains
`6BE2086755AE69390FD956DA1CC69719BE481560294C8CE99885547A691A40C9`.
opencomposite.ini was not edited; its observed deployment-time SHA256 is
`1A266222D6BE8F0733D1C8CD6158F996A63B918DC0C0FAC624D08F6DA023CF9A`.
It has AFW/render skip/native depth/native hands and enableGpuTiming on,
supersample 1.0, FSR/DLSS off.

First live run (13:53–13:55 September 11): experiment did NOT activate.
Input repeatedly reported taggedVS=0/taggedPS=0 through 7680 world calls;
there were no ABBA boundaries or confirmed mono samples. CS reported "Using
disk cache". All 777 Lighting cache files (37 VS, 740 PS, 103,594,156 bytes)
retained reflection but lacked AFWEngineEyeV1. The deployed include hash was
correct. Deployment had missed invalidating pre-existing compiled Lighting
shaders; this run establishes no performance result. Logs and rejected report:
`tests/artifacts/v36-live-no-eligible/`.

Cache correction: with Skyrim stopped, archived only Data/ShaderCache/Lighting
under `build_clean_vs/afw_backups/20260911-v36-lighting-cache/`. The receipt
contains all original file hashes. DLLs, shader source and settings unchanged.
`tests/prepare_afw_engine_eye_cache.ps1` now records SHA256 of the installed
VR.hlsli and Lighting.hlsl in Data/SKSE/Plugins/AFWEngineEye.cache.json. Run it
after future overlay deployments; unchanged sources retain the compiled cache.
It defaults to inspection; -Apply performs the checked archive with game stopped.
Both preparation and an unchanged-source repeat passed. This handles the AFW
overlay deployment, not general CS dependency invalidation.

Recompile verified at main menu (14:12 September 11): all 765 regenerated
Lighting blobs (37 VS, 728 PS) contain AFWEngineEyeV1. Representative VS/PS
FXC disassembly confirms b7, count 1, uint4 at offset 0/size 16; saved in
`tests/artifacts/v36-recompiled-main-menu/`. No compile errors in the current
CS log. Input reports engine hooks installed. Actual mono activation and
ABBA measurements still require loading the save.

Second V36 run (14:19–14:20): engine-eye path activated, reaching 2,833,946
mono-helper routes across 6144 eligible gameplay world frames. No unexpected
instanced-draw warning occurred. The comparison was invalid: its initial phase
0 ended after two frames on a brief AFW control interruption at save loading;
the code permanently selected phase 4 thereafter. The GPU reader also lacked
the explicit PerfControlV1 lease required to enable OC trial timestamp queries.
No savings claim can be made from this run. Logs and rejected report are in
`tests/artifacts/v36-live-engine-active/`.

V37 fixes measurement only. Incomplete ABBA attempts restart on loss of AFW
readiness or a changed supported shader set; pending statistics and old report
samples are discarded. Complete attempts survive later gameplay/menu changes.
The existing OC trial timer gets a short lease refreshed during measurement,
released on interruption/completion. This timer is initialized under
enableGpuTiming; the production timer's InitGpuTiming is still disabled in OC.
Cumulative confirmedMono receipts are now logged alongside requested routes.
No shader changes or cache invalidation were required. Tests passed: Release,
hardware/WARP per-eye rendering and asynchronous-query discard, readiness and
shader-change restart/complete lifecycle, and eight Python report checks.

V37 Input deployed to game and Vortex; SHA256
`4FC13093D3DB1892ABCBDBD97C5C779D41BAC905F1304D125527BFFF0E798A3B`.
Backup: `build_clean_vs/afw_backups/20260911-v37-profiler/`. Deployment receipt:
`tests/artifacts/v36-live-engine-active/v37-deployment.json`.

V37 run (14:30–14:31 September 11): automatic recovery and GPU lease worked.
Attempt 2 completed after readiness/shader-change restarts, with stable shader
counts, 483 GPU samples and 18–19 pipeline samples per eye/block. Equal-block
preliminary averages:

| Metric | Current AFW | Engine-eye AFW | Change |
| --- | ---: | ---: | ---: |
| App GPU | 9.8223 ms | 9.9289 ms | +1.08% |
| World CPU | 1.8100 ms | 1.9655 ms | +8.59% |
| IA vertices | 8,371,414 | 5,897,071 | -29.56% |
| VS invocations | 5,272,069 | 3,755,080 | -28.77% |
| PS invocations | 44,298,458 | 44,158,632 | -0.32% |

These are recorded counter/timing observations, not a certified mono-draw
comparison: candidate samples show approximately 480–490 requested routes per
frame, but only 0.4–0.7 confirmed DI receipts. Strict validation correctly
rejects every candidate eye/block. The prior claim of activation was based on
helper-route counts; those must not be called confirmed draw counts. The GPU
pipeline query independently demonstrates reduced geometry work. Pixel work
was nearly unchanged; total GPU did not show a win. Baseline block means drifted
from 9.31 to 10.34 ms, so the small net difference is not established as a
statistically significant regression.

Artifacts: `tests/artifacts/v37-live-measured/`, including original logs,
invalid strict report and separately labeled `preliminary-work-comparison.json`.
No changes deployed after this run. Next inspect the real DI call/context and
hook coverage (cached native helper uses context RVA317e7f8/vtable+0x60; Input
hooks g_setupGeomCtx). Then reduce state-switch cost and measure retained
depth/postprocessing/reconstruction before another performance trial.
Read `OpenCompositeInput.log` and `OCUnleashedSKSE.log` after the run. Do not
equate installation, shader tagging, or reduced draw counts with live quality
or a positive net performance result.
