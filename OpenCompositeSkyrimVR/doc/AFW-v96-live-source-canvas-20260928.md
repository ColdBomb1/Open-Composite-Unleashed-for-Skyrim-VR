# V96: engine-produced expanded source and native reference capture

**Update:** R3 completed its live capture and offline replay. The saved V93
runtime/settings have been restored. See
[V96 live results](AFW-v96-live-results-20260928.md) for authoritative results,
the motion-vector unit correction, artifacts and remaining implementation.

The requested endpoint remains one physical eye's complete rendering and
postprocessing, followed by partner reconstruction and OpenXR submission.
V94/V95 implemented and tested the source-only reconstruction offline. Existing
ordinary-FOV captures cannot supply the extra hand/world coverage it requires.
V96 is the first live producer integration, **not a completed mono pipeline or
performance candidate**. Both eyes render natively as references during this run.

## Engine integration

`afwSourceCanvasTest=true` is an opt-in startup configuration. It excludes the
old AFW and ASW scheduling paths. The default is false, preserving V93 behavior.
No Input DLL, game shader, Community Shaders DLL, or shader cache changes.

- `XrHMD` reserves a fixed per-eye recommendation before early projection calls have
  usable OpenXR views: 1.50 times display width, 1.08 times display height.
- Once views are available, V95's paired geometric planner fits both physical
  eye frusta, with a 2% color guard and nearest supported distance 5/27 metre.
  It pads that plan into the reservation while retaining integer native crops
  and angular pixel density. It rejects unsupported layouts instead of resizing
  resources after projection initialization. Packed D3D11 width is bounded.
- Both projection APIs return the wider source FOV to Skyrim. Physical eye
  transforms stay physical; the OpenXR crop contains the native display FOV. No fabricated
  partner pixels or camera-metadata-only substitute is treated as a live source.
- Hidden-area masking is omitted for this reference producer: pixels outside
  one eye's visible lens area may be needed by the reconstructed partner.
- Ordinary finished color copies to a full source-size swapchain. OpenXR's
  integer `imageRect` selects the normal display crop, with vertical flipping
  handled explicitly. No additional postprocessing is added after that copy.
- R3 accepts Skyrim's actual submitted resolution rather than requiring it to
  equal the recommendation. Crop edges round outward by less than one actual
  source texel; OpenXR receives the exact FOV of that integer crop. Native rays
  retain their positions, without changing the projection already rendered.

The reservation costs about 62% more source pixels per native eye. It is larger
than the eventual exact allocation and is **not** an assumed performance win.
It decouples early allocation from valid eye poses during the first integration.
No inference about eventual high-resolution savings follows from this run.

## Bounded capture

Three bursts start approximately 8, 22, and 36 seconds after eligible gameplay
begins. Each contains four consecutive native stereo frames. These are recording
windows, not an AFW activation delay or shader warmup. Projection/cropping applies
from startup. Each eye records finished RGBA8 color, extracted R32 depth, raw
R16G16 motion, actual renderer view/VP and world origins, physical pose, both FOVs,
crop, resource generation, display time, flip state and menu state.

Color includes native UI. There is no semantic hand mask in this capture, and no
claim that menu reconstruction/parallax or hand self-occlusion is solved. Raw
motion is recorded in the game's packed stereo domain; it is not silently treated
as normalized per-source motion. The camera matrices allow independent camera
motion and projection validation without borrowing target image pixels.

A private depth copy avoids changing the game's bound depth target. Existing
depth extraction saves/restores its compute bindings and predication. Captured
textures are validated for dimensions, formats, device and resource generation.
The recorder retains only one burst, enforces RAM/disk budgets, stops on a broken
pair or generation, and has a 120-second deadline after gameplay begins.
Query polling and readback use nonblocking APIs without flushing. One plane is
drained per submit; disk writing receives CPU data asynchronously. Recording can
still hitch and must never be used for frame-time comparisons.

Output: `SkyrimVR/AFWCaptures/SourceCanvasV96-<pid>-<tick>/burst-0..2/`.
The log ends with `AFW Canvas V96: capture COMPLETE` or an explicit stop reason.
`tests/audit_afw_source_canvas_capture.py` validates complete contiguous bursts,
source grids, native crop/FOV identity, actual renderer projection, depth, and
motion integrity, and creates source-versus-crop contact images. It does not
certify source-only reconstruction quality or create synthetic hand labels.

## Validation and deployment

- Release OCOVR build passes. Existing 11 production shader blobs remain byte
  identical (458,508 bytes), with hardware/WARP creation checks passing.
- Frustum/reservation tests: 37,419 checks, including both eyes, 2578/3560 grids,
  native crop preservation and packed allocation limits.
- Capture tests: 35,216 checks on hardware and WARP. All source texels retain
  their eye/frame identity; private-depth extraction works while the original
  depth target remains bound. No D3D debug warnings. Discontinuous generations
  and deadline violations stop recording.
- The auditor passes the GPU fixture's 24 eye frames. Its renderer projection
  extraction also agrees with 24 saved real native camera/FOV records.

Artifacts and receipt: `tests/artifacts/v96-source-canvas/`. Deployment script:
`tests/deploy_afw_v96.ps1`; guarded restoration script:
`tests/restore_afw_v93_after_v96.ps1`. These save/restore the exact original DLL
and INI. The original INI still enabled DLSS; restoration restores that setting
too. Input V88 and installed shaders remain unchanged.

The test INI sets `supersampleRatio=0.70` and disables OCU upscalers, VRS, AFW/ASW
generation and extra compositor filters. This keeps a dual-expanded-reference
run at a moderate resolution. It does not change SteamVR settings or erase any
shader caches. Do not compare this run's timings with the user's 3560-square
19.2/16.6 ms measurements. Native/current/new performance comparisons remain
required at identical resolution and settings after the mono producer works.

## First live run: configuration placement failure, corrected

The 2026-09-28 09:26 run used the V96 DLL but did not activate its source-canvas
mode. The deployment writer appended new keys after `[configurator]`; the
runtime deliberately ignores that section. The run used ordinary 2553-square
eye textures and produced no `SourceCanvasV96` captures. This run cannot validate
the new producer or its performance. Logs and original deployment evidence are
preserved under `tests/artifacts/v96-source-canvas/run-20260928-0926-config-inactive/`.

Configuration revision 2 puts all test overrides in the global INI section and
removes later duplicates from recognized runtime sections, including accidentally
appended configurator entries. Unrelated settings are preserved. The writer has
section/duplicate/idempotence regression checks. `smoke_afw_config.py` loads the
production DLL in a temporary child process, without calling VR initialization,
and verifies its configuration log against every expected test setting. The old
INI fails this check; the corrected INI passes all 15 settings. Deployments now
require that parser check before changing installed files. Headset-dependent
activation and projection correctness still require the live capture.

The corrected INI is installed with SHA256
`5a1d820683cf1fdc80bfe98f50373753ffb2bdb4998d3abc624b5cc8fb894721`.
The backend DLL, Input DLL, and original V93 rollback files are unchanged.
`deployment.json` now records revision 2 and its new INI hash, so the guarded
restoration script remains usable. Current test INI and parser evidence are in
`config-r2/`; the root `opencomposite-test.ini` remains the original failed-run
evidence. No shader rebuild or cache deletion was required for this correction.

## Second live run: app-scaled allocation mismatch, repaired in build R3

The 10:25 run activated source-canvas mode, but stopped on its first submission.
The recommended per-eye source was 3738x2692 (2492-square native crop), while
Skyrim allocated 3830x2758, with packed depth/motion at 7660x2758. The existing
`SkyrimPrefs.ini` value `fRenderTargetSizeMultiplier=1.0500` accounts for both
actual dimensions: floor(recommendation * sqrt(1.05)). The test incorrectly
treated a recommendation as an exact allocation requirement. Crash logs, settings
and screenshot are preserved in `run-20260928-1025-allocation-mismatch/`.

R3 uses the shared `ResolveSubmittedEye` helper for both display submission and
capture. It preserves the original expanded projection, maps the native crop
onto the actual pixel grid, rounds outward, and derives the submitted FOV from
that exact crop. A matching vertical flip is applied to the rectangle and FOV.
Depth/motion extraction now uses actual eye dimensions. Metadata records both
native and submitted crop FOVs plus the recommended size. The auditor verifies
that the crop contains all native rays with less than one extra texel per edge.
There is no additional shader/copy pass or change to the game resolution setting.

Validation: 54,974 geometry checks including exact crash sizes, asymmetric scales,
native ray positions and vertical flips; 35,216 hardware/WARP capture checks
without D3D warnings; 24 scaled synthetic audit frames and a negative missing-edge
case; 11 byte-identical production shaders; production DLL parsing all 15 expected
settings. These are offline checks, not live producer acceptance or performance.

Installed R3 DLL SHA256:
`8cd129650cd882ed833a4daa248fc34cdc7a56055bc46d7c0debcca26c8c7deb`.
INI remains configuration revision 2. Current DLL/evidence is in `build-r3/`;
the root DLL remains historical first-build evidence. `deployment.json` records
both revisions and keeps the original V93 restoration hashes intact.

## One requested test (repeat with build R3, configuration revision 2)

Load the usual outdoor save and spend about 45 seconds there:

1. First 12 seconds: stay in place, with hands/weapon visible; look at nearby
   scenery or an NPC.
2. Next 18 seconds: strafe back and forth naturally with hands/weapon visible.
3. Remaining 15 seconds: turn with the thumbstick and move your head. Briefly
   open and close a menu near the end.

Both eyes should look native, with the usual field of view. There is no AFW phase
switch or deliberately blank eye. Report zoom/distortion, clipped hands/menu,
or missing edges, then exit normally. The captures enable further offline work.
