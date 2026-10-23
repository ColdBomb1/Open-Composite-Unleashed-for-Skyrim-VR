# AFW native hands v13: follow the scene-color producers

## v12 run result

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-147384-2364824921`.

Both bundles completed: sequence 2736 (real eye 0) and 2885 (real eye 1), 16 planes / 15,204,352 bytes each. Log save times were 18:08:52.197 and 18:08:54.182. The later gameplay-interruption abort at 18:09:23.759 occurred after both saves. Its `sample-2-failure.txt` does not invalidate the completed `sample-2.txt` and payloads. v13 prevents a later trial shutdown from reporting an already completed two-sample capture as failed.

The sampled final pass was only `ISCopyDynamicFetchDisabled`, DrawIndexed(6), full SBS viewport, no DSV/scissor/predication, no instance reduction. Its destination is exactly the original submitted texture. In all four eye/sample crops:

- Source is uniformly RGBA(0,0,0,255).
- Blend is ONE / SRC_ALPHA (D3D enum 5, **not** INV_SRC_ALPHA).
- Destination before = destination after = submitted, byte-exact.

This is a neutral late overlay in the crop, not a failed scene copy. It does not account for stale hand color. Current retained hand color exists after SSS/deferred; the intermediate scene-transfer path remained unobserved. Sample 2 eye 0 has no current hand coverage in the ROI; do not use it as a positive hand-correspondence reference. v11 already independently demonstrated original submitted RGB matching history while current hand masks/depth moved.

The first 48 unscoped v12 records were mostly small-texture, two-MRT world work. Later records were explicitly omitted (279 / 311). Therefore v12 cannot establish which earlier native pass first loses current color, and does not prove a scissor/instance-count fault.

## Why these additional boundaries

Read-only inspection of the existing CS implementation/history identified two concrete omissions:

1. `docs/development/upscaling-investigation-memory.md` identifies `ISCopySubRegionCS` as a native scene-to-full-size copy that earlier FullScreenVR hooks did not see, before native UI/final overlay. `Upscaling.cpp` has both Render and Dispatch hooks for it.
2. `package/Shaders/ISHDR.hlsl` BLEND reads scene color from **t1**; t0 is bloom and can be smaller. A t0-only/full-grid-t0 prerequisite cannot inspect that transfer. Named native classes are HDRTonemapBlendCinematic and HDRTonemapBlendCinematicFade.

This run had CS upscaleMethod=0 (NONE), EnableStereoBlend=false, Skyrim TAA/FXAA disabled, and OC vendor upscaling/ASW disabled. None of those temporal modes explains this capture. Main-DS-based AFW raster suppression still does not distinguish world geometry from image-space draws; a suppression leak remains a hypothesis, not a demonstrated cause.

## Capture-only changes

- Original engine hooks now cover 8 named image-space classes, each Render `[3]/1` and Dispatch `[0]/0xC`: previous FullScreenVR/CopyDynamicFetchDisabled/Copy/BasicCopy plus CopySubRegionCS, both cinematic HDR tonemaps, and UpsampleDynamicResolution. Existing forwarding hooks and exactly-once original calls are preserved. FakeDispatch remains unhooked.
- Source slots t0 and t1 are independently eligible for unresized full-grid crops. Small bloom t0 does not block scene t1. t2 binding metadata is recorded, not interpreted as scene color.
- Named scoped graphics capture original sources and RTV0 before/after. Named scoped compute capture sources and u0 before/after, checking original shader/output/source identity. Compute does not have a raster-scissor interpretation.
- Record source view/mips, samplers s0-s2, original bound PS/VS or CS constant bytes/ranges, and <=64 KiB dedicated VB0/VB1/IB snapshots with stride/index/offset metadata. These snapshots are outer-before-call state, not certified nested-issued state. Input-layout bytecode is not decoded.
- Version 2 manifest. Existing `final_image_draws` is retained for compatibility but counts all image GPU events; `final_image_gpu_events` makes that explicit. `final_provenance_complete=0` acknowledges unobserved native FakeDispatch/direct-copy/clear paths and bounded unscoped omission.
- Same 128 MiB payload / 256 KiB metadata limits. Up to 512 planes accommodates small constant/geometry buffers without increasing the byte budget. One bundle in flight, one nonblocking plane read per frame, asynchronous disk write. No Flush or GPU waits in the observer.
- No changes to the warp, current-hand composition, world skipping, DLSS, or Community Shaders. The normal second world-color render stays skipped.

## Offline validation

The GPU fixture deliberately creates fresh hand color and a clipped final copy; this tests the observer, not a claim that clipping is the live cause. Hardware and WARP D3D-debug runs cover t1-only scene with small t0 bloom, scoped compute t0/t1/u0, exact before/after/Submit pixels on opposite eye parities, constants without a frame-b12 requirement, invalid views, predication, nested/issued metadata, and completion lifecycle.

The final-color fixture passes 289 checks on both hardware and WARP with the D3D debug layer. All nine existing oracle modes and native-material integration pass on hardware and WARP. Sixteen native-hook lifecycle/ABI paths pass. The new Python final-color auditor has 27 passing tests and reads the actual v1 game capture plus actual v2 GPU fixture. These checks do not certify live visual quality or complete native provenance.

## Next run

After deployment, only `AFWNativeHands.request` and `NativeFinalColor.request` should be armed. Same finite candidate as v12. Load the save, wait about 20 seconds, then keep both hands visible near the lower middle while slowly moving the hands and turning the headset for roughly 30 seconds, with brief pauses. Quit after at least one minute in gameplay. Exact timing and feeling a hitch are not required. This is another targeted capture, not a visual-fix or performance-comparison build.

## Deployment

Built Release and deployed Input to both the game and Vortex staging locations; both SHA256 hashes verified against the build:

- Input v13: `37E05485412123BB27AC8A6E8BC78460E4B05D6E2C6C0E8C9679101157F9453F` (1,563,136 bytes).
- OC unchanged v12, verified in both locations: `8D5FA4AECF6C553467A17898434503272528655198768711B0DC876BBF54E668`.
- Both INIs unchanged and verified: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Backup: `OpenCompositeSkyrimVR/build_clean_vs/afw_backups/20260908-native-hands-v13-scene-producers/` contains previous Input, OC, both INIs, and the latest Input/SKSE logs. SkyrimVR was not running during deployment. Armed only `AFWNativeHands.request` and `NativeFinalColor.request` for the next run. Never deploy the broad development OC build. No commit requested or made this turn.
