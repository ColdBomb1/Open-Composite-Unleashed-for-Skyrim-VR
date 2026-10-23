# V104 result and V105 continuous world reconstruction

The objective remains one real eye through Skyrim's rendering/postprocessing,
then source-only partner reconstruction, current per-eye UI, and OpenXR submit.
The current accepted V93 runtime is not that complete architecture. This change
moves world reconstruction from a file replay into a continuous GPU consumer in
the compositor. It does not yet remove the native partner's rendering.

## V104 evidence

The September 29 04:22 run completed both source windows and all eight geometry
frames: 16 eye images, 200 original draws. Both audits pass, with no failure
receipts. Compact allocation actually ran; the captured source was 3594x2683,
displayed crop 2554x2554 (source area 1.47828 native-eye areas). Source dimensions
are actual allocation, distinct from the 3508x2619 recommendation in the log.

Preserved 3278 raw files / 3,398,471,594 bytes, logs, deployment receipt and SHA256
manifest under `tests/artifacts/v104-draw-dispatch/run-20260929-0422`. Accepted
V93 backend / V88 Input / exact original INI were restored and hash-verified at
04:24:14 -04:00 before development. The V104 shared draw guard now has a complete
live producer run; another geometry-capture repeat is unnecessary.

Current/history world plus retained player geometry reconstructs both directions
in both windows without native partner images. Optional player repair preserves
known pixels and shape; unknown player pixels fall from 461 to 39. Of 422 player
estimates, 419 match reference depth and 51 have a channel error over 30/255.
Three additional estimates outside the native player mask have wrong depth.
World unknowns outside the player remain 136662 before repair across four views.
Those foliage/disocclusion gaps are not solved or approved for live display.

## Runtime components

`AFWFinishedEyeWorld.h` consumes SRVs for a finished current real eye and optional
previous source. It runs the existing validated scatter/gather/history/resolve
shaders, with current-real visibility checks and the two-percent color border.
The output has already received the game's postprocessing. No additional game
postprocessing is applied to the reconstruction. Missing surfaces remain explicit.

Setup accepts precompiled bytecode. Execution creates no textures/shaders, reads
no files, maps nothing and does not wait for the GPU. A private D3D11.1 context
state preserves the game's graphics/compute state and predication. Input format,
view, device, dimensions, transforms and aliases are validated before dispatch.
Failures invalidate output rather than exposing the previous successful image.
Only the compute path's seven target planes are allocated, with no unused mesh
queue/raster targets from the offline experiment.

`AFWFinishedEyeFrame.h` derives transforms from the renderer's actual views, VP
matrices, per-eye origins and integer display crops. No guessed world scale is
needed. Target input is camera metadata only. Optional history requires the
same resource/scene generation, the previous sequence, the expected physical
eye, a positive bounded elapsed interval and a compatible projection. A history
rejection preserves current-only operation; invalid current inputs reject the
plan. There is no fixed warmup delay.

`AFWFinishedEyeLive.h` retains only the chosen source in two fixed GPU slots.
It crops finished pre-UI world color, depth, player ownership and motion, builds
camera-only motion from the recorded previous renderer camera, then invokes the
world consumer. It clears history on reset and rejects duplicate sequences.
At the V104 grid the component owns 471,922,708 texture bytes (about 450 MiB),
including history and reconstruction; this is memory accounting, not a GPU-time
saving. The diagnostic's separate world/UI and private depth copies are extra.

Four optimized compute shaders ship in the DLL through the existing compiler
identity/content-keyed build cache. They are not compiled during the game run.

## Verification

Hardware and WARP each pass 11197 checks using the actual precompiled bytecode.
All four V104 cases match the offline dispatcher byte-for-byte in final world
color/depth and current/history coverage. The continuous retention path also
matches its independent dispatcher for the plans derived from captured cameras.
The unused packed eye is poisoned magenta/NaN, and no native partner image is
uploaded. Predication, CS/graphics bindings, constant buffers, samplers, viewport,
scissor, SO target, render targets and an append-UAV counter survive execution.
Invalid inputs and scene/sequence/time changes exercise fail-closed behavior.
Both D3D debug devices report no warnings. Backend Release builds successfully.

This establishes consumer equivalence and state/lifecycle behavior, not native
image equality, final warp quality, or game performance improvement.

## V105 live check

The opt-in `FinishedEyeWorld.request` marker plus the existing source-input
configuration runs continuous world reconstruction offscreen for 1536 eligible
frames. It selects source eye by sequence parity, with a 100 ms maximum history
age, and invalidates history across loading/menu interruptions. Actual native
stereo rendering and submission remain visible. No geometry/image capture is
armed, no partner image is submitted from this component, and rendering policy
is not changed. The component stops after the bounded run or an explicit error.

Component GPU samples include selected source retention, camera motion, world
reconstruction and state swaps. They exclude upstream native rendering, boundary
copies, depth extraction/mask resolve, player/UI composition and XR submission.
The HUD includes the extra offscreen work. Neither figure is an AFW speedup or a
native/V93/new comparison; none should be reported as one.

`tests/deploy_afw_v105.ps1` verifies test evidence, rollback hashes and production
config parsing, then installs the new backend with the exact V104 Input and
reference INI. `tests/restore_afw_after_v105.ps1` restores V93/V88/exact original
INI after logs are archived. Deployment is confirmed only by its receipt and
installed hashes under `tests/artifacts/v105-live-world`.

User test: load the usual outdoor save; move/strafe/turn normally for roughly
40 seconds, briefly opening and closing a menu after about 10 seconds. Quit.
No visible phase change is expected. Report crashes or changes to the native
view. The log must show both source eyes progressing, history ready during
uninterrupted gameplay, reset/re-prime after the menu and COMPLETE without STOPPED.
If the user exits early, preserve the partial counters without claiming completion.

After this run, first archive logs and restore the accepted build. Audit the
live world consumer's source/history cadence and component costs. Then continue
player/UI runtime composition, source-only world disocclusions and removing
native partner dependencies. Reuse V104 images for quality work; do not ask for
another identical producer capture. Only after integrated quality and true
one-eye ownership compare settled native/V93/new timings at equal displayed
resolution, including expanded source rendering and all reconstruction costs.
DLSS remains deferred.
