# V106 result and V107 combined finished-eye consumer

V106 completed 1536 reconstructed world frames, alternating 768 per source eye.
It retained usable history on 1387 frames (90.3%). The last component median was
0.9984 ms from 768 samples. This is additional offscreen reconstruction work,
not total AFW cost or measured savings. Native stereo remained visible throughout.
No menu/load reset was recorded (resets=0); that lifecycle path remains unverified
in this live run. Source allocation was 3594x2683, displayed allocation 2554x2554.

The September 29 09:26-09:27 logs, installed hashes, receipt and result are in
`tests/artifacts/v106-packed-mask/run-20260929-0927`. All installed hashes matched.
The accepted V93 backend, V88 Input in game/Vortex, and exact prior INI were restored
and hash-verified at 09:29:24 -04:00 before implementation continued.

## History correction

Some history rejects were `projection_changed` despite unchanged clipping planes.
Recovering a very distant far plane from float32 camera matrices amplifies tiny
rounding differences. A 256-rotation regression reproduced nine rejects with the
old comparison. Compatibility now compares the depth projection coefficient at
two float32 epsilons, retaining the separate near-plane tolerance. Exact matrices
are still used for reconstruction. Real near/far changes, changed FOV/grid/crop,
wrong scene/generation, stale time and nonconsecutive frames remain rejected.

Both hardware and WARP pass 12333 world checks across all four V104 cases. Every
256-rotation sweep passes; genuine clipping-plane changes reject. Existing exact
GPU replay, actual packed mask producer, poisoned partner inputs and caller state
checks also pass without D3D warnings. Evidence: `frame-before.txt` and
`frame-fixed-{hardware,warp}*` in the V106 archive.

## Combined runtime path

V107 adds a bounded, continuous version of the V104 animated-geometry collector.
The original player lighting draw retains POSITION1/POSITION2 on the GPU. A fixed
16 MiB stream arena and up to 48 borrowed draw records are reused. The diagnostic
still observes the original stereo draw; only the chosen source eye's vertex ranges
are published to the consumer. It validates the frame sequence, immediate context,
render thread, main depth identity, stereo draw shape, viewport and raster state.
Its original geometry shader/stream-output lease ends immediately after each draw.
Unsupported layouts stop the diagnostic; they do not suppress native drawing.

`AFWFinishedEyePlayer.h` projects those retained animated positions into the target
eye with a minimal precompiled vertex shader. A precompiled pixel shader obtains
color from the finished source eye and validated old target-eye source, using
depth and player masks to reject unrelated surfaces. The existing small player
gap repair is followed by current target-eye UI composition in one compute pass.
UI uses the established ONE/SRC_ALPHA composition rule and exact packed-eye origin
plus integer display crop. No current native target world/depth/material image is
used by the combined consumer. Current target-eye UI is an explicit separate input.

Frame uniforms derive from the actual float32 renderer cameras. Player history
additionally requires its previous-origin coordinate frame to agree with retained
source metadata. Menu/load transitions invalidate both consumers and cancel/rearm
collection. Both source directions alternate as before. World and player execute
inside private D3D11 context states and restore the original caller state.

The player consumer owns 129324944 texture bytes at this grid, in addition to the
world component's 471922708 bytes and collector arena. Resources are allocated at
setup/grid changes. Consumer Execute does not compile shaders, read back images,
wait for the GPU, perform file I/O, or allocate textures/buffers. Original shader
metadata enables lazy one-time stream-output shader creation in the collector.
All seven consumer shaders (four world, three player/UI) are compiled during the
build and cached by source/entry/profile/compiler/flags. Profile is now part of
the shader-cache contract for VS/PS as well as CS; three cache unit tests pass.

## Local verification

The geometry collector passes 505 checks on both hardware and WARP, including
both source-eye ranges, sequence/cancel/unclosed-draw lifecycle, fixed buffer reuse,
retained position identity and byte-identical original rendered color. No producer
readback is used. Evidence: `collector-{hardware,warp}.txt`.

The combined player/world/UI consumer passes four captured cases on each device.
The unused eye's vertices are poisoned with NaNs. Player color/depth and composed
world/player output match an independently dispatched offline shader path exactly
when supplied the same actual camera uniforms. An asymmetric synthetic per-eye UI
checks eye selection, crop and composition against a CPU oracle; depth is unchanged.
Caller predicate, stream-output target, ranged constant buffer and graphics/compute
SRVs survive execution. Invalid vertex ranges reject stale output, and no-player
current-only frames preserve the reconstructed world. Both debug devices finish
without D3D warnings. Final evidence: `player-verified2-{hardware,warp}*`.

Earlier offline JSON transforms rounded origin subtraction differently by a few
millionths; they are checked with a small numeric tolerance rather than demanding
pixel identity to different uniforms. The exact comparison uses the actual camera
uniforms on the same device. WARP and hardware raster depth are likewise compared
to their respective independent dispatchers, not assumed identical across devices.
The test readback helper now accepts the independent dispatcher's D32_FLOAT target.

Release Input and backend builds succeed. Test/build transcripts and failed
intermediate regressions remain in the V106 archive; they are not overwritten.

## V107 live test and limits

`tests/deploy_afw_v107.ps1` checks all final device results, exact accepted rollback
hashes and real production config parsing. It installs the new Input in game and
Vortex plus the new backend, reuses the reference INI, and arms only
`FinishedEyeWorld.request`. Deployment receipt and installed hashes establish the
actual installed state. `tests/restore_afw_after_v107.ps1` restores V93/V88 and the
exact prior configuration after logs are archived. Frozen artifacts live in
`tests/artifacts/v107-combined-consumer/final-checkpoint`.

One run: load the usual outdoor save, bring hands/weapon into view, move them and
strafe/turn for about 40 seconds. Open and close a menu after roughly 5-10 seconds,
then continue and quit normally. Native stereo remains visible; no phase change is
expected. Look for COMPLETE at 1536 frames with both eyes, retained player draws,
history, UI frames and at least one reset/re-prime, and no STOPPED.

The component timer now includes retained-source copies, camera motion, world warp,
player projection/repair and UI composition. It excludes original rendering and
geometry retention, boundary copies, depth extraction/mask resolve and OpenXR
submission. The HUD includes extra diagnostic work and is not an AFW comparison.

This is the combined live consumer gate before native partner dependency removal.
It still renders both eyes natively, does not display the new reconstruction, and
does not establish performance savings or visual acceptance. Source-only world
disocclusion/foliage gaps from the V104 analysis remain unresolved (136662 pixels
over four tested views). The retained enlarged source area also has rendering cost.
Those costs and quality constraints must be included before a settled, equal-display
native / accepted V93 / new one-eye AFW comparison. DLSS remains deferred.
