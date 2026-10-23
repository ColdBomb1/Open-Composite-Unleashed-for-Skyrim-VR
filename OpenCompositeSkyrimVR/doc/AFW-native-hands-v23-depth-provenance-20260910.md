# v23: passive retained/world depth projection provenance

## Decision and scope

The v22 menu bypass is a temporary correctness fallback, not completed menu
support: the user explicitly requires AFW's world-render savings in ordinary
world-backed menus. V23 does not change that fallback or claim to fix menus.
No warp, parallax, material, motion-vector, native-hand, DLSS or skip-policy
algorithm changes are included. This is a bounded measurement build.

V22's capture proved massive same-eye history rejection on depth disagreement,
with correct native hand tuples. The deeper offline audit is recorded in
`tests/artifacts/v22-parallax-audit/DEPTH-DOMAIN-FIT.md`. Clean nonplanar world
patches fit a raw-depth affine change at about 1e-7 RMS; extra pixel shifts worsen
the fit. Native hand RGB/depth edges coincide and hand depth remains near 1:1.
The world relationship varies by eye and region. This argues against a global
pixel-grid offset, but does not identify the producer or authorize a blanket
near-plane conversion. Do not hardcode near=8, multiply all depth by 13/8, or
broaden the history tolerance to conceal the disagreement.

## Original-draw observation

New `AFWDepthProvenanceCapture.h` has no rendering authority. Shared
`AFWDepthProvenanceContract.h` exports read-only Active/Observe calls to Input.

- Selection occurs after normal `OCBridge_SetAFWRenderControl` has published
  its existing decision. Eligibility requires the already-active persistent
  native-hand path and normal world skipping. Capture cannot cause activation.
- Accepted original Utility retention is observed inside `afw_scene_depth::Issue`,
  after the original game raster/scissors are installed. The original callback
  still executes exactly once, synchronously. The record cannot grant or reject
  a rendering exception.
- Input's existing original-draw observer records non-player, non-Utility world
  work after special rendering routes decline it. No new D3D hooks are installed.
  Synthetic player/scene-depth replay is excluded. Active is queried once per
  control sequence using a thread-local cache; OC rechecks owner/context/sequence.
- Each selected record preserves the actual VS b12 buffer contents, including
  D3D11.1 binding first/count, not just buffer identity. It records VS/PS and
  DSV/RTV identities, depth/stencil settings, viewports with MinDepth/MaxDepth,
  scissors, and effective/original raster depth-bias fields.
- Ordinary nested observer calls can repeat one original draw. Metadata says
  `counters=observer_invocations_not_unique_gpu_draws`; counts are not draw-cost
  or unique coverage measurements.
- Depth-tested nonwriters have their own small sample budget and an explicit
  non-producer label. This preserves the Lighting projection even when it uses
  EQUAL testing with depth writes disabled.
- At each eye Submit, record a 256-square unscaled crop from the already-extracted
  R32 main depth, plus the Submit RSS view/VP, actor/camera positions, near/far
  scalars, sequence, world-eye and render-skip facts. No additional extraction
  shader or full-size depth-stencil staging copy is introduced.

This is sampled **draw projection + end depth**, not per-draw before/after depth
or complete producer coverage. It contains no fully rendered omitted-world-eye
goal. If the sampled producer matrices agree but final depth still does not,
specific whole-depth boundary checkpoints may be needed next. Do not overclaim.

## Request, schedule and bounds

Marker: `NativeDepthProvenance.request`, armed before launch and consumed once.
It does not match Input's legacy timed diagnostic markers or suspend persistent
mode. Output: `AFWCaptures/DepthProvenance-<pid>-<ticks>/`.

- Two frames at approximately 10 and 12 seconds from first eligible persistent
  frame, world-eye 0 then 1. At least one second between selected samples, no
  catch-up burst. Both submitted eye depths must be present in each sample.
- At most 32 retained writer records and 32 ordinary writer records per sample:
  first eight, then ordinals divisible by 64. Eight depth-tested nonwriter records:
  first four, then every 64th. Explicit omissions/incomplete-coverage receipts.
- Each CB is at most 64 KiB; each entire sample is capped at 16 MiB, with bounded
  metadata and resource-identity counts. One staging/CPU bundle or disk worker
  at a time. Total maximum queued CB payload is 72 * 64 KiB plus two 256-square
  R32 crops and metadata, below the hard cap.
- No Flush or blocking Map. EVENT uses DONOTFLUSH, Map uses DO_NOT_WAIT, at most
  one resource Map per frame-control Poll. Disk writes run on owned CPU bytes in
  an asynchronous worker. A 65-second capture deadline discards pending GPU data
  with a failure receipt; an already-running disk writer may drain afterward.
- Predication, wrong context/device/thread/grid, oversized data and missing eye
  depth fail or omit observation without affecting rendering. No unarmed GPU
  work; absent startup marker stops recurring capture resource/FS work.

No haptic or visual trigger is added. Normal warmup can still show the preexisting
baseline artifacts before the persistent path becomes active.

## Verification

- Curated isolated OC Release build passed, with only the compositor rebuilt.
- Input Release build passed; existing unrelated warnings remain.
- Standalone capture hardware/debug and WARP/debug: 262,379 checks each, no D3D
  debug warnings/errors. Tests include same mutable CB pointer with changed
  contents, Context1 range, non-square SBS crop, raster/viewport preservation,
  predicate omission, all sampling caps, foreign-thread no-ops and deadline.
- Root additionally ran hardware and WARP without debug: 262,373 checks each.
- 13 source-wiring regressions pass across both source mirrors. Independent
  review verified exactly-once retention, no capture-driven skip gates, replay
  exclusions, owner-thread reads and control/Submit lifecycle.
- Existing persistent-runtime source tests: 12 pass. Parallax audit: 9 pass.
  World-stage audit: 30 pass. No live success claimed before the next run.
- Offline producer reader `tests/afw_depth_provenance_audit.py`: 24 tests pass;
  the two-frame D3D fixture also parses. It validates receipt/crop/CB range and
  camera-section contracts and reports both matrix orientations as candidates,
  not inferred near-plane truth. Run with `<capture-directory> --output <json>`.

## Deployment receipt

SkyrimVR was closed. Previous game/Vortex DLLs, both INIs and v22 logs were copied
and hash-verified under:

`build_clean_vs/afw_backups/20260910-native-hands-v23-depth-provenance/`.

Both game and Vortex staging now match:

- OC v23: `55DF23469177D816976821BD74701336FCDB96F0D25FED8D22ECF6461FE97061`.
- Input v23: `0A81FFE76239AB887A3809E5E206E5AD88B1CC018FF31D2B8CA7266C0FEEB7AF`.
- Both INIs unchanged: `2940DA0B691DD00471B5901F89003B1CBDE2E8E64FD27D42B3D190C76D035CF3`.

AFW/render skip/native scene depth/native hands stay enabled. DLSS/DLAA/FSR/ASW
stay off. No Community Shaders or parallax settings changed. Broad development
OC was not deployed. No commit or push was requested/performed.

Only `C:/SteamLibrary2/steamapps/common/SkyrimVR/NativeDepthProvenance.request`
is armed. No need for another HandTrail/Parallax marker simultaneously.

## Next user test

1. Launch and load the known affected parallax-ground scene, leaving parallax on.
2. Position the ground in the lower-middle view, with hands/arms visible and
   textured background around them. Hold head, hands and character still for
   about 90 seconds after positioning. Exact timing is unnecessary.
3. Avoid menus during capture; then quit and report completion.

The image is expected to look unchanged. This does not disable AFW for capture
or request a full native world-eye render. The menu fallback remains unchanged;
opening menus is not part of this test or the claimed solution.

## Menu design retained for the subsequent step

Observe the existing late `ISCopyDynamicFetchDisabled` original draw with a
populated menu, independently of the native-hand gameplay lease. Its prior empty
source and ONE/SRC_ALPHA blend are promising but do not prove full UI separation.
Need source RGBA, pre/post destination and submitted eye samples. Preserve clean
pre-UI color for both world history and native hands, then composite current
same-eye UI. Prefer moving existing cache copies and replacing final output
copies, not adding a full world render or casually adding an extra full-size
SBS copy (about 50.7 MiB at 2578-square/eye, before read+write traffic). Actual cost
and coverage must be measured before coherently relaxing the multiple menu gates.
