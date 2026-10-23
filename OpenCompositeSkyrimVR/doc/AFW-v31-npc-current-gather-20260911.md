# V31: current-world lookup for moving NPC silhouette gaps

The user accepted v30's Journal/UI appearance and moved the focus to NPC warp
quality, specifically broken edges, holes and stretched parts while NPCs move
with the headset still. Four supplied screenshots are preserved in
`tests/artifacts/v31-npc-gather/before-user-eye-{a,b,c,d}.png`. All four precede
v31 installation. They are visual examples, not registered native references.

## Finding and bounded change

The active native-hands path first reconstructs the world from previous same-eye
color using current retained depth and the current-to-previous camera matrix.
It validates historical depth but does not compensate object animation in this
history-first branch. Accepted history prevents the subsequent current-eye
stereo pass from writing that pixel. Rejected history is filled by forward
projecting current-eye source centers, then a spatial history fallback. Sparse
source centers can leave holes under enlargement; the scatter path also has
legacy near-depth exclusions. A moving NPC's new silhouette can expose these
gaps even when the camera is stationary. This is a reproduced algorithmic gap,
not proof that it explains every artifact in the screenshots.

V31 adds `SampleCurrentWorldGap` to the existing CSMain dispatch. Only after
same-eye history validation fails, it projects the target's retained current
depth into the current rendered eye using the existing stereo transform/FOV.
It gathers four color taps on that surface, rejects other-eye hand coverage,
offscreen/nonfinite samples, clear depth and mismatching depth layers, and
requires at least half of the bilinear footprint to validate. Accepted samples
have internal coverage alpha one, independent of the game's color alpha.
Existing scatter and spatial fill remain for unresolved gaps. Current same-eye
native hands are still composed last; UI composition follows the world stages.

This adds shader work on rejected history pixels, with no extra dispatch,
texture allocation, GPU readback, world draw or change to skip control. Input,
UI code, INI and Community Shaders settings are unchanged. Incremental live GPU
cost is unmeasured. The current stereo transform and 1% surface-depth tolerance
are inherited constraints; depth-domain errors or truly hidden color can still
prevent an accurate match. Depth-consistent stale animation in accepted history
also remains a separate issue. Native mode excludes temporal upscalers; this
change does not claim to solve cross-eye color ownership in output motion data.

## Verification

`AFWCurrentWorldGatherTests.cpp` executes the exact production shader on a
surface newly visible in current target depth, with only background in history.
Both stereo directions, fractional shifts, enlargement, reverse V, occlusion,
silhouette filtering, invalid data, missing stereo, and current/other-eye hands
are exercised. V30 fails with `newly visible current surface left a hole`.
V31 passes 46,086 checks on hardware and WARP with the D3D debug layer.

The existing exact native hand/history/clear-sky tests pass 67,434 pixel checks
per backend. UI producer/composition tests pass 49,492 checks per backend.
Curated OC Release builds successfully; its ASWProvider.cpp matches the broad
source byte-for-byte. Logs, an isolated v31 diff and reproducible v30 provider
source are in `tests/artifacts/v31-npc-gather/`. No acceptance claim is made
from synthetic tests alone.

## Deployment and next live check

V31 was installed with SkyrimVR closed in both game and Vortex. OC SHA256:
`2C47379FA61CF3BB7E3C7912F8C423B0C6ACE7AD69A781056E02576340B12E0A`.
Input remains v30, SHA256
`7B61DFD4DA956629420CD5824E499D220047EC6F76F901468787D9E91CE0DE05`.
Backup: `build_clean_vs/afw_backups/20260911-035550-npc-current-gather-v31/`.
Full deployment/unchanged-settings receipt: `tests/artifacts/v31-npc-gather/deployed.json`.
No capture marker was armed. The successful v30 DLL is backed up there.

Launch normally, allow the existing native runtime to settle after loading,
then watch the same walking NPC with the head still and while moving the head.
Compare arms, clothing edges and legs. Briefly verify hands and Journal/UI.
Live visual result, sustained GPU cost and residual NPC artifacts are pending.
