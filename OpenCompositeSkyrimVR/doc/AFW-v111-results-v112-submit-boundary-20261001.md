# V111 stopped; V112 submission boundary and submitted-color evidence

V111 stopped at 02:15:58.867 -04:00 on October 1 after 600 pending
receipts (about 8.2 seconds), with zero accepted combined consumer frames.
The user observed whole-screen white flashing initially, followed by normal
rendering. Cancellation restores native rendering; this was not a successful
pipeline run or warm-up. The exact pass responsible for white remains unknown.

V111 readiness was successful: owner thread 118624 learned, then frame 869 / eye 1
began with five binding entries and backendReadiness=1. Both physical eyes issued
confirmed original world reductions with zero state failures; the engine's
512-frame progress receipt counted 725689 eligible/mono/confirmed draws.
Backend pending receipts had matching sequence/eye, one depth and one world
call, but restored/complete remained zero. This does not prove final source
color correctness, menu reset, complete mono rendering, or GPU savings.

Four logs, matching installed/deployed hashes and run result are in
`tests/artifacts/v111-binding-readiness/run-20261001-0217`. V93 backend, V88 Input
(game and Vortex) and exact prior INI were restored and verified at 02:20:23.

The old receipt required RenderPlayerView to return before it could authorize
Submit. The leading ordering hypothesis is that Submit occurs inside that
parent invocation, after its depth/world work. V112 accepts either ordering,
with runtime logs recording inPlayer/active and individual live lease states.
It does not lengthen the pending limit or weaken identity/restoration checks.

V112 seals finished audited stages at submission only after exact armed eye,
sequence, owner, immediate context and registered depth match. Engine scene,
helper/flush, depth/world, deferred/Burley/blur and player geometry leases must
all be closed. The player lifetime remains active until native return, rejecting
nested begins and additional depth/world work. Failure invalidates completion;
unrestored parent exit after sealing explicitly disables the experiment. A
normal post-return completed receipt remains valid. The 80-byte ABI is unchanged.

V112 also captures four original final-color eye images (two consecutive pairs),
labeling real/partner eye and sequence. Staging/fence polling uses DONOTFLUSH and
DO_NOT_WAIT; disk writing receives CPU bytes asynchronously. There is no shader
or rendering change from this probe. RAM/disk/pixel budgets are bounded, and these
frames cannot represent performance. Images are written under the game's
`AFWCaptures/SubmittedColorsV112-*` directory as AFWTEX1 RGBA files plus metadata.
If at least 99.5 percent of a sampled eye is RGB >=250, the diagnostic cancels
with `submitted_native_color_white`, preserving captures and identifying sampled
source/partner white masks. Polling continues after cancellation to finish saving.
This is an evidence/safety stop, not a solution for white rendering or warp quality.

Fresh hardware/WARP tests pass for Submit inside player and after return, both
eyes, menu/cancel reprime, wrong identity, duplicate work and failed restoration.
Real installed Utility/DistantTree shaders produce exact selected depth/MRTs and
empty partners. Fresh player-depth tests verify the collector restoration getter
before/during/after an original selected draw. Probe tests verify linear/sRGB
packed crops exactly, original source unchanged, four-image bound, cross-frame
rejection, and white source/partner classification, with no D3D warnings.
Input/backend Release builds pass. Six production configurations / twelve actual
readiness export checks pass on the final backend without VR initialization.
Unchanged pixel/scope/consumer/deferred/binding proofs are reused with hashes;
collector and Burley changes only add read-only restoration accessors.

V112 deployed at 2026-10-01T02:38:41.1436522-04:00, verified at 2026-10-01T02:40:16.810195-04:00. Four installed files
and four request markers match. All 150 installed shader sources and EngineEye INI
are unchanged; no cache invalidation. Backend `cc737b2b4970fecd6b244488d4a80960ff34b36a25ea048d191a9cad4344f86b`;
Input `797c8156ebe626ad91d0859f619b3f3f6620b59b751f801df9d2434af367f9d3`. Exact prior config/backups remain guarded.

Next test: normal outdoor save, hands/weapon, movement/turning, open/close a menu
around 5-10 seconds, about 45 seconds total, then quit. An almost-white capture
automatically ends reduction; if it returns to normal quickly, continue a few
seconds so all four images save, then quit and report. Do not treat that stop as
COMPLETE. Otherwise require pipeline/consumer COMPLETE, both selected eyes,
nonzero world/depth/deferred reductions, restored state and menu reset/reprime.
The reconstructed result remains offscreen; native partner is incomplete. No
finished warp visual or total GPU comparison is claimed. Original postprocessing
and unaudited stages remain retained. Source-only disocclusion gaps, reducing the
whole post chain, XR integration and settled equal-output native/V93/new-AFW
comparison remain pending; DLSS is deferred.
