# V117: selected final color and settled comparison

V115 was visually accepted during active completed-partner presentation, with
1,536 reconstructed stereo pairs, both physical source eyes and menu re-prime.
It did not establish net performance or complete the one-eye engine pipeline.
V117 combines V116's source-copy reduction with the next safe final-color
reduction and a bounded native/AFW comparison. It is deployed; headset results
are pending.

## Composition and post boundary

The current source remains Skyrim's finished original color, captured before
UI. Partner UI comes from that physical eye's own UI plane. Reconstruction is
completed before either physical image is released to XR, including frames
whose authoritative source is physical eye one. Completed encoded partner
color takes the exact XR crop copy and bypasses compositor postprocessing.
Submission order remains physical zero followed by physical one.

Before/after-UI snapshots now copy only the authoritative world half and the
opposite UI-background half. Default capture still copies both complete planes;
shared world snapshots reject partial ownership. Sequence and source-eye
ownership are checked before reconstruction. No depth/stencil copy changes.
An isolated hardware copy test at packed 7188x2683 measured full two-copy mean
0.43253ms and selected mean 0.211472ms. This is a component experiment, not game
performance or a promised net saving.

Live decrypted code identified native ISFullScreenVR at RVA 0x132c530 and its
current dynamic sampling-map producer. The native effect call is scoped with
an audited-prefix MinHook entry. Within that scope, only the exact original
final PS/VS, indexed quad, matching RGBA8 input/output and read-only depth/stencil
state qualify. The original draw is issued once with a selected output scissor
and one seam filtering texel; raster/scissor state is restored immediately.
Shaders, samplers, constants, viewport and input sampling remain original.

Tone mapping is deliberately still full. Non-unit FullScreenVR sampling can
cross its tone-map input halves, and earlier shared exposure/bloom consumers
are not yet proven single-eye. The final-output restriction does not rely on
last-frame constants, a fixed wait, or forcing the engine's dynamic resolution
state. Unsupported final draws retain their original issuance.

## Measurement scope

`FinishedEyeCompare.request` schedules four 512-pair blocks: canvas-native,
finished-AFW, finished-AFW, canvas-native. Menus/loading pause eligible-pair
counting. The next frame's eye reduction is reserved before its prepass, and
phase switches occur at complete physical submissions. Both final native
blocks render normally; there is no intentional blank/white partner probe.
After 2,048 eligible pairs the experiment stays native.

`FinishedEyeTiming.request` uses a 16-slot asynchronous timestamp/disjoint ring.
It never waits, flushes or overwrites unread query slots. The five reported
categories partition the interval from native RenderPlayerView entry to
queuing the second XR image:

- engine: player-view work less the measured boundary snapshot copies;
- boundary copies: before-world/after-UI snapshot copy intervals;
- reconstruction: extraction, masks, reconstruction, output preparation and
  state preservation before the first physical upload;
- uploads: both XR copies and intervening queued work;
- total: the sum of those categories.

The generated-partner fast path has its own ordered upload marker because it
bypasses the normal compositor tail. Invalid, disjoint, incomplete, duplicated
or wrong-mode intervals are rejected. First 120 sampled eligible pairs per
phase, and after menus/loading, are excluded from settled statistics. These
counts stabilize benchmark sampling, not renderer readiness.

These are GPU timestamp intervals, including possible command-queue idle time;
they are not a sum of GPU busy shader time. Work before RenderPlayerView is
outside the interval. The native reference is stereo on the same wider AFW
canvas, not ordinary native/V93 at its smaller normal field of view. The
report explicitly preserves those limitations and flags phase drift. An
ordinary-native/V93 comparison at equal display output remains outstanding.

## Local checks and deployment

Production Input/backend builds passed. Hardware and WARP verified selected
final pixels against original shader bytecode, non-unit maps, original hidden
stencil, untouched partner/guard pixels and exact state restoration. Each
device compared 778,776 selected final components and 777,888 non-unit selected
components. Existing actual D24 Utility/DistantTree, submitted color and both
source-eye presentation tests also passed without D3D warnings. Partial UI
ownership/reset tests, the 2,048-pair schedule, invalid-query rejection, full
unread-ring protection and interval sums passed. Five report tests cover
settling, menu reset, bad boundaries/modes/values and incomplete evidence.

Six production configuration/parser cases and twelve actual readiness export
checks passed without VR initialization. Unchanged depth/shader/binding
algorithm evidence was reused after hash checks; the changed controller is
explicitly excluded from the unchanged-source claim. All 150 installed shader
files remained unchanged. Proof and a compact source checkpoint are frozen at
`tests/artifacts/v117-post-chain`; no image/geometry capture is armed.

Guarded deployment completed at 2026-10-01T06:23:19.3868934-04:00. Backend SHA256
`06d3c5939c053df951385a7663cfebc1d3f02921f2b41c5cc35eb56fca67e500`.
Input SHA256 `54701e061f97fe7fc738172195f9ed800891c4bb8b74342f49f3881de93f6135`.
Test INI SHA256 `b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8`.
Eight request markers are recorded in the deployment receipt. Rollback retains
V93 backend, V88 Input in game/Vortex and the exact original INI.

Headset test: load the usual outdoor save and face a fixed scene at the usual
position for about 90 seconds. Briefly open/close the menu after approximately
20 seconds, then return to the same view. Watch hands/UI and note new flashing,
NPC artifacts or seams. Quit and report completion. Automatic mode changes may
be visually subtle. Archive current DLL/config hashes and logs before using
`tests/restore_afw_after_v117.ps1`; analyze with
`tests/afw_finished_compare_report.py`.

## Remaining work

Unused upstream partner postprocessing, unsupported native rendering families
and overscan cost remain. Menus still temporarily use native/reset/re-prime in
this diagnostic, which does not satisfy the AFW-active per-eye menu goal.
V117 is not a complete single-eye post chain or a measured percentage gain.
The standing goal is one-eye Skyrim rendering/postprocessing, finished source,
partner reconstruction, direct two-eye XR submission, correct AFW-active UI,
and settled ordinary-native/V93/new comparisons. DLSS remains deferred.
