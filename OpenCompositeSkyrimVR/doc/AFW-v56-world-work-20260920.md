# V56: remaining world-work census - September 20, 2026

V55 passes all 48 detailed traces, all 26 installed hashes and total submitted
vegetation-work checks. The user reports no obvious grass/tree problems.
Grass and distant-tree color index work each falls approximately 50% with stable
draw counts. Gross native/scene rendering is 9.981795 -> 6.922228 ms (30.6515%).
Matched vegetation world timing suggests only 0.107989 ms saved. See the V55
live-results document; this is not a V56 result or net working-AFW improvement.

## Purpose and unchanged rendering boundaries

V56 inventories the remaining world draw/compute work in one run, to choose
larger renderer boundaries with evidence. It adds no rendering optimization.
Candidate rendering keeps V55 world + vegetation + existing compute policies;
native stereo depth and its shared occlusion consumers remain intact. AFW
preparation/generation remain off and the partner is intentionally blank in
candidate phases. No backend, shader, cache, resolution or CS setting changes.

The first three ABBA windows retain V55 primary, matched V45/scene, and separate
coverage comparisons. The fourth switches to native/full scene/full scene/native
with fine stage and per-shader compute timing (existing V43/V45 facilities).
It replaces the V55 vegetation-only, scene-in-all-phases fourth-window treatment.

## Independent diagnostic samples

Two balanced samplers share the fourth window but never a frame: six samples
per eye/phase for fine GPU timing and six for the draw census. State getters,
linear grouping and large census logs run only on the latter. The report rejects
any sequence overlap. Diagnostic scene receipts use phases 60-63, keeping them
out of primary/matched/coverage statistics even when attempt numbers coincide.
Existing compute timing retains its normal phase namespace and partition checks.

Census records actual public direct index/vertex counts times instances, actual
bound VS/PS bytecode fingerprints, geometry-shader presence, color/depth resource
identities, RTV set identity, target-0 dimensions/format/view, viewport/scissor
signatures, depth/blend/write-mask state, native stereo flag and lease state.
Rows preserve first/last draw order, small-primitive counts and explicit unknown
indirect counts. Unknown shaders, 2048-row overflow and draw-entry discovery
failure invalidate the census. No argument-buffer readback is performed.

The recorder has only D3D getters and metadata lookups; it does not change render
state, compile shaders, Map resources, issue draws or insert GPU queries. The
bounded public draw observer is also discovered after native state flushes,
including retained regions outside a mono lease. Forwarding guards avoid double
counting. Shader creation changes the readiness epoch and restarts incomplete
measurement; there is no new fixed delay.

The report joins each census to its synchronous controller receipt, verifies
backend frame identity and ABBA sequence bounds, checks restoration, totals,
shader/discovery stability and balanced eye coverage. It independently requires
primary/matched/coverage validation and complete fine compute partitions.
Pattern means include absent entries as zero and weight eyes/blocks equally.

Limits: observed public world calls are not a proof of all driver calls. Shader
fingerprints and resource identities do not authorize suppression or prove
consumer independence. Small primitives are not necessarily fullscreen. Submitted
index counts are not unique geometry, PS invocations, isolated GPU cost or an
achievable saving. Fine timings still include their ordinary instrumentation and
scheduling overhead. No maximum or 35% guarantee is established.

## Validation and installation

- Input Release build passes.
- Hardware/WARP: 23 read-only census checks each, including actual bound target,
  shader and state capture, instancing, null PS, unknown IDs, explicit indirect
  counts, 64-bit work totals, overflow and unchanged caller bindings.
- Existing hardware/WARP checks pass: 9,216 per-eye pixels, 549 binding checks,
  and new disjoint sampler quota tests with both initial eyes and four query
  latencies. All timing and census eye quotas fill without sharing frames.
- All 144 Python tests pass. Full parser integration passes using frozen V55
  benchmark data, V45 fine timing and 48 synthetic disjoint census frames.
  The synthetic artifact explicitly is not live V56 performance evidence.
- Four destinations updated (Input DLL and INI, game and Vortex owner), 22
  unchanged installed hashes plus SettingsUser.json verified. No shader cache
  invalidation. Both destinations backed up before writing hardlinks.

Input SHA256: 3bfc7dfeef4262b94f49fd6f0c6639b13a805b6491b21cf7d7ff67b8e3332564
Artifacts: tests/artifacts/v56-world-work/.
Rollback: build_clean_vs/afw_backups/20260920-v56-world-work/.

Live validation pending. Load the same outdoor save, keep one position/view
for about 90 seconds after phase switching starts, then exit normally. No extra
shader recompilation is required. The duration collects measurement coverage;
it is not a readiness delay. Freeze logs/settings/installed hashes first, then
run afw_world_work_report.py on OpenCompositeInput.log and OCUnleashedSKSE.log.
Analyze remaining retained/native targets and per-shader compute costs together;
do not default to another tiny family change without checking its consumers.

## Live result recorded

V56 timing and independent issued-work validation pass; original census lease
labels fail because scene helper entry was mislabeled as mono. See
`AFW-v56-live-results-20260920.md`. The original invalid report is preserved.
