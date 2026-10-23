# V113 early capture stop; V114 OpenXR typeless color capture

V113 stopped at 03:20:07.688 after 256 accepted frames (128 per physical eye),
about 3.5 seconds after its first accepted frame. The reason was
`color_stage_trace_failed`: XR endpoint rejected with `unsupported color probe
texture`. It never completed either capture phase or a menu reset and saved
zero color images. The user observed white flashing for a couple seconds, then
normal rendering. That normal rendering corresponds to cancellation of audited
reductions; it is not a white fix, readiness warm-up or quality/performance pass.
All four installed hashes matched the deployed V113 receipt.

V113 did establish runtime Submit ordering. Accepted receipts at sequence737 /
eye1 and sequence738 / eye0 logged inPlayer=true, active=true, restored=true,
accepted=true; all depth/world/scene/helper/flush/compute/geometry leases were
closed. Submit occurs inside the parent RenderPlayerView invocation after audited
work has restored. The two earlier startup log slots had hidden this evidence in
V112. Existing sealing/lifetime/restoration guards remain required and unchanged.

Four logs, matching deployed/installed hashes, explicit STOPPED run result and
archive manifest are in `tests/artifacts/v113-submitted-stage-trace/run-20261001-0325`.
V93 backend, V88 Input (game/Vortex) and exact prior INI were restored and verified
at 2026-10-01T03:23:06.3429022-04:00 before V114 preparation.

The rejected XR storage format was reproduced without another game run. The
standalone `tests/AFWOpenXRTextureProbe.cpp` created a temporary D3D11 session and
swapchains on the current SteamVR/OpenXR runtime, enumerated descriptors and
destroyed them. It never began a session, acquired an image or submitted a frame.
SteamVR advertises sRGB RGBA format29 (UNORM28 is unavailable). All three images
for the same3594x2683/mip1/array1/sample1/color+sampled+transfer-dst allocation had
resourceFormat27 (RGBA8_TYPELESS), usage0/bind40/misc0. V113's helper only accepted
typed28/29 storage and therefore rejected this actual runtime image layout.
Descriptor evidence is in V114 local-validation/runtime-texture-probe.

V114 forwards the actual swapchain format declaration into the capture. RGBA8
_TYPELESS storage is accepted only with explicit UNORM or UNORM_SRGB declaration;
unknown or wrong typed declarations remain rejected. A compatible typed staging
texture receives CopySubresourceRegion bytes, with no shader/sample/sRGB color
conversion. AFWTEX1 format identifies the readback interpretation; side metadata
also preserves resourceFormat and readbackFormat. Resource/context/grid/budget,
matching receipt/frame/eye and nonblocking fence/map checks remain enforced.
The actual XR descriptor/declaration are logged at the first capture of each
phase, providing evidence if the game's layout differs from the local probe.

A rejected endpoint now lets successfully staged other color batches finish
saving before withdrawal, so an XR diagnostic failure cannot discard useful
pre-UI/game-final evidence. It still logs STOPPED and never claims three-stage
COMPLETE. Matching two-pair capture windows, phase schedule (256 accepted pre-menu
frames;64 post-menu re-prime), finish after both phases saved with>=512 frames,
4096 frame cap and600 pending-receipt limit remain unchanged. Original rendering,
world/player/depth/deferred skipping and offscreen reconstruction are unchanged;
production Input V113 is reused byte-identically. No effects are disabled.

Fresh hardware/WARP tests pass for typeless XR-like storage with explicit linear
and sRGB declarations, exact encoded color bytes, unchanged sources, local XR vs
packed source crops, missing/wrong declaration rejection, preserved completed
stages after endpoint failure, all previous frame/eye/window/reset/restoration
guards and no D3D warnings. Tests use actual installed Utility/instanced tree
shader contracts. Unchanged original selected-player depth and renderer/deferred/
collector/binding proofs are reused with source/evidence hashes; no repeated
headset run was needed to identify the format mismatch.
Backend Release build and fresh six final-DLL configuration/twelve exported
binding checks pass, with no VR initialization in the binding/config tests.
Guarded predeploy parser/readiness checks also pass.

V114 deployed at 2026-10-01T03:31:51.6962020-04:00, verified 2026-10-01T03:33:36.839834-04:00.
Backend `a42501ee52428989738616304c87e744d9854741b66908445a64463e94b2bb2b`; unchanged V113 Input `ec347c60538bdc73e1ada2ca6dd4886ffbf2d1f58c4dd9b38bbf0931ed82c795`.
Four installed files/four markers match. All150 installed shader sources and
EngineEye INI remain unchanged; cache untouched. Guarded accepted baseline
backups and `deploy_afw_v114.ps1` / `restore_afw_after_v114.ps1` are preserved.

Next headset test: outdoor save, menu closed about12 seconds, menu open about2
seconds, then close and move/turn about15 seconds and quit. White may persist
until the short diagnostic withdraws. Require matching before/after-menu three
stage captures; compare real vs native partner color and game-final vs XR-copy
encoded bytes to locate the white-producing boundary. No displayed completed
warp or native/AFW frame-time claim is warranted yet. Remaining goal: complete
Skyrim/postprocessing on one eye, reconstruct partner from that finished eye,
submit both without partner postprocessing, then settled equal-output native /
V93 / new AFW GPU comparisons. Source-only disocclusions and DLSS remain pending.
