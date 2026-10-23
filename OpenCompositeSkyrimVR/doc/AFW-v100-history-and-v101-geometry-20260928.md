# V100 offline hand history and V101 synchronized geometry capture

## Outcome and decision

V100 reduces missing/incorrect player pixels in the V98 R3/R4 offline source-only
world replay, but visible finger and weapon-grip gaps remain. It is not promoted
to gameplay. The accepted V93 backend/V88 Input and exact pre-test INI remain the
rollback baseline. No new performance result is claimed.

The next experiment uses the original player mesh and animation inputs to supply
current shape while reusing finished real-eye colors. The intended partner work
is geometry-assisted reconstruction, without replaying original partner pixel
materials, lighting or postprocessing. This capture is preparation for that
experiment; a runtime geometry warp has not been implemented.

## V100 evidence

Artifacts: `tests/artifacts/v100-player-history/`. Inputs are the V98 R3 19:15 and
R4 19:58 captures documented in the V98/V99 reports. Native target images are
loaded only for CPU scoring after candidate reconstruction.

Rejected approaches include two-dimensional historical motion extrapolation and
depth-derived velocity extrapolation. The stronger candidate matches current
real-eye motion/depth/color to the previous opposite real eye, fits local rigid
motion from bounded nearby correspondences, rejects weak/depth-inconsistent fits,
and rasterizes connected historical player surfaces. It never connects across
mask/depth discontinuities. Motion fitting is currently a CPU feasibility tool,
not an implemented GPU runtime algorithm or a timing result.

Authoritative surfaces: `r3-current-surfaces`, `r4-current-surfaces`.
Authoritative GPU rasterization: `r3-mesh-f32`, `r4-mesh-f32`.
Authoritative CPU scores: `r3-mesh-f32-score`, `r4-mesh-f32-score`.

| Run, burst, target eye | Player pixels wrong or missing before | After | Newly wrong depth | New errors beyond 2px silhouette |
| --- | ---: | ---: | ---: | ---: |
| R3, 0, 0 | 18391 | 14397 | 1 | 0 |
| R3, 0, 1 | 28514 | 23905 | 9 | 0 |
| R3, 1, 0 | 64220 | 32543 | 30 | 0 |
| R3, 1, 1 | 68537 | 52225 | 55 | 1 |
| R4, 0, 0 | 20009 | 9803 | 4 | 0 |
| R4, 0, 1 | 32070 | 15265 | 5 | 0 |
| R4, 1, 0 | 19232 | 4966 | 84 | 1 |
| R4, 1, 1 | 24242 | 9942 | 0 | 0 |

The roughly 41% reduction in these error counts is not frame-time savings or a
general quality guarantee. The inspected R4 burst-0 eye-1 contact sheet still has
visible finger/grip gaps. Earlier `r4-mesh-hardware` and `r4-mesh-score` used an
incorrect typeless depth tag; their metrics are invalid and retained only as
development intermediates. Correct outputs explicitly use R32_FLOAT (41).

The normal world shader path still passes 1,286,171 hardware regression checks.
The experimental player branch is compile-time gated by AFW_PLAYER_MESH.
Python feasibility dependencies, including scipy, are confined to this artifact
directory's `python-deps`; no global Python environment was changed.

## V101 recorder

`AFWHandGeometryCapture.h` observes original player LIGHTING draws only. Original
Submit selects the next control sequence; current world/UI boundary readiness
and geometry readiness jointly gate source capture. The original geometry record
is committed only after both source-eye images for that same sequence are queued.
Loading workers cannot establish ownership or query the immediate context.

Eight frame bundles match the first two four-frame V98 source-image bursts. Each
bundle records original geometry identity, indexed/instanced draw parameters,
layout, used vertex streams, index buffer, original VS/PS bytecode, vertex CBs
with ranges, and reflected vertex SRVs/samplers. Supported vertex resources are
buffers and single-subresource Texture2D resources. Unsupported stages, resource
layouts, missing metadata, changed frame/depth/context, or budget exhaustion stop
the capture with a failure record. They do not certify partial data.

Pixel shader bytecode is classification evidence only. Pixel material textures
are not recorded and no pixel-material replay is implied. The recorder issues
copies and asynchronous readback only; it does not replay draws or alter native
rendering policy. Bounds: 48 draws, 1024 planes, 128 MiB payload per frame, four
pending frame bundles. Original shader creation metadata has separate layout,
vertex and other-shader reserves. The marker is consumed once; successful
completion writes `complete.txt` once.

Validation after the final resource/budget changes:

- Release backend and Input builds complete (pre-existing compiler warnings).
- D3D debug hardware/WARP recorder tests pass (159/158 checks; count includes
  nonblocking poll iterations), with no D3D warning/error messages.
- The tests freeze VB/CB/structured-buffer/texture inputs before mutation,
  preserve bound state, capture nonzero VB slots/offsets, reject invalid captures,
  exercise more than 48 planes, and drain two bursts with distinct sequences.
- Existing world/UI boundary tests pass 82,087 checks on each renderer.
- Independent geometry auditors pass both synthetic eight-frame datasets,
  including exact source-sequence/eye-pair matching. Synthetic metadata is marked
  as such; this is not evidence of live player coverage or replay correctness.
- Python capture auditor and feasibility/report scripts compile.

Final logs are `capture-*-validated.txt`, `menu-*-validated.txt`, and
`capture-build-resource-fix.txt`. `capture-*-resources` are rejected intermediate
tests that exposed the missing float4 texture format support, subsequently fixed.

## Deployment and one requested live run

`tests/deploy_afw_v101.ps1` verifies the accepted baseline hashes, preserves exact
backups, runs the production INI parser in isolation, installs matching backend
and Input DLLs (game and Vortex), then arms `HandGeometryCapture.request` last.
Receipt: `tests/artifacts/v101-hand-geometry/deployment.json`.
Restore using `tests/restore_afw_after_v101.ps1` after Skyrim exits. Restoration
verifies hashes and restores the exact original INI, including its DLSS preference.

The temporary capture configuration retains the V98 source canvas settings:
native rendering, AFW reconstruction off, DLSS/upscalers off, 0.70 supersampling.
Both native eyes are reference data. No alternating blank eye or benchmark phase
changes are expected. Capture overhead makes performance nonrepresentative.

Load the same outdoor scene. Keep both hands/weapon visible; hold mostly still
for roughly 15 seconds, then slowly move/rotate the hands and weapon for another
20 seconds. Open the Journal around 35-40 seconds, leave it open about 10 seconds,
then close it and wait 10 seconds before exiting. Source bursts are scheduled at
8, 22 and 36 seconds of eligible world capture; the last waits for an open menu.
Geometry is captured only in the first two bursts. Timing is approximate, not a
benchmark instruction. Report completion after exit.

## Next work and acceptance constraints

Audit live geometry completeness and its exact source-image join before offline
replay. Investigate deformation/position output reuse for correct current hand
shape, reusing finished current/history real-eye color. Continue to prohibit
current partner native world/depth/material inputs in the proposed source-only
reconstruction. Keep the V99 isolated Journal proof separate from world quality.

Only after quality and the runtime path are established, compare settled native,
accepted AFW and new AFW GPU timings at the same displayed resolution. Count the
expanded source canvas (1.61939 times a native eye in these captures), geometry
assistance, all reconstruction, copies and submission work. DLSS remains deferred.
