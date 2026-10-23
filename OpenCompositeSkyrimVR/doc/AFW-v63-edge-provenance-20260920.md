# V63: full-eye input, reconstruction and UI provenance

**Superseded by V64 after live validation:** the `AFWEdgeAudit.request` name
actually claimed Input's exclusive diagnostic policy and prevented the required
native reconstruction path from activating. Zero samples were captured. The
passive-policy assertion below described intent and was incorrect. See
`AFW-v64-passive-edge-marker-20260920.md` for the reproduced cause and correction;
the original frozen V63 deployment evidence has not been modified.

This is a diagnostic deployment. It makes no seam/sky fix claim. All seven
precompiled AFW shader entries match V62. Input DLL, rendering reductions,
native hands/UI, NPC selection, settings and game shader caches remain as V62.

`AFWEdgeAudit.request` is consumed once at startup by the existing passive
stage recorder. It does not enable full native world rendering, change eye
selection or claim Input's diagnostic policy. Conflicting capture markers fail
without consuming any request. No marker means no allocations or readbacks,
and no recurring filesystem checks.

Four samples cover eyes 0,1,0,1 at 10,12,35,37 seconds after the first qualified
native-hands/history-first frame. These are diagnostic sampling times, not a
renderer readiness wait. One staging/CPU bundle and writer at a time; at least
one second between samples and a 65-second selection deadline. GPU polling uses
DONOTFLUSH; Map uses DO_NOT_WAIT, at most one plane per game generation. Disk
writing runs on owned CPU data in a worker. Captures perturb timings and must
not be used as a performance comparison.

The opt-in full-eye profile permits 20 planes / 512 MiB payload (at most 1 GiB
staging plus CPU). At 2578-square resolution the twenty production planes use
about 450 MiB per sample, about 1.8 GiB for four samples. Existing hand/parallax
profiles retain their 128 MiB budget and lower-center crop. The texture file ABI
is unchanged; plane manifests additionally record source size and region origin.

Each sample contains prior same-eye color/depth/mask/game-MV/camera-MV; current
target retained color/depth/mask/MV; current other-eye color/depth/mask; output
after initial pull, stereo fill and native-hands/final fill; output depth/MV;
current rendered-eye output; current same-eye UI; and the warped eye after UI.
Constants, camera matrices, eye/generation facts and exact shader source are
also retained. The target's skipped world color is NOT a native-world oracle.

The recording lifetime extends through UI only in the new profile. UI copies
the matching half of the packed texture before composition and the output
after composition. A sample that fails to reach UI is explicitly rejected before
any following frame can contribute. Normal rendering/composition still runs.

Validation: Release backend and standalone capture fixture. Hardware and WARP
debug devices each pass 12,421 checks, including all 20 planes, both packed UI
halves, outer-edge preservation, unchanged D3D bindings, no-marker behavior,
marker conflicts, malformed regions, budget/format restrictions and missing UI.
67 Python tests cover old audit compatibility plus full-grid/eye identity,
required motion/UI records, black accepted versus unknown coverage, and the
actual `UI + world * UI.a` composition convention.

Live run: load the usual outdoor save. For about one minute, alternate short
left/right strafes and thumbstick turns with roofs/sky/trees in view, reproducing
the seam and black sky. No stationary profiling period or blank-eye phases.
Exit normally. Results are under the game's `AFWCaptures/EdgeAudit-*` directory.

Next: freeze logs with `capture_afw_run.py tests/artifacts/v63-edge-provenance
edge-provenance`. Preserve the new EdgeAudit directory with hashes before
analysis/deployment. Require four complete samples, UI-complete/pipeline flags,
adjacent history and current generations, full grids and correct UI half.
Run `afw_edge_capture_audit.py SAMPLE --output report.json --images images` for
each sample, then inspect actual input and intermediate RGB/coverage. Use raw
textures/constants for exact shader replay if attribution remains ambiguous.
Do not infer bloom, black-sky cause, or a quality fix from aggregate counts.
