# V117 results and V118 scene-transition correction

The user followed the requested sequence: same outdoor scene for 20 seconds,
open/close menu, then the same scene for 70 seconds. V117 completed 934 displayed
reconstruction pairs before the menu-entry frame caused a producer failure.
The comparison is incomplete and establishes no performance gain.

Archive: `tests/artifacts/v117-post-chain/run-20261001-063428`. Deployed hashes
and three logs were preserved before restoration. V93 backend, V88 Input in
game/Vortex and exact original INI were restored and verified at
2026-10-01T06:34:50.5650106-04:00.

Two faults were exposed:

1. Initial native rendering never acquired the controller's render owner,
   because ownership used the selected-eye policy query, which was unarmed
   during native phase zero. The schedule advanced 512 native pairs without
   native timestamp samples. Ownership was first established at the first AFW
   world invocation. This invalidates the native comparison.
2. Journal menu entry at 06:31:17.554 revoked the gameplay query after a player
   frame was reserved but before its depth callback. The callback treated
   expected menu suspension as `finished_depth_frame_identity`, permanently
   faulting the controller. After menu close, the compositor stopped at
   `pipeline_producer`. Only phases zero, one and part of two were reached.

The original selected final-color path was active for both physical eyes.
Before the failure, 694 settled AFW samples recorded a reconstruction-interval
median of 1.353728ms. This includes preparation and possible GPU queue idle.
It is a component observation, not app GPU busy time or evidence of net savings.
Unplanned native samples after the fault are excluded from the comparison.

V118 separates observation from permission to reduce rendering.
`QueryFinishedScene` classifies a valid immediate context and compatible bridge
as live gameplay or expected menu/loading suspension. Invalid context/bridge
is unknown, not an expected menu. A live native world call can establish the
existing render-thread owner without granting selected-eye work. Reductions
still require the unchanged strict selected-eye reservation query.

Expected suspension at player/depth/world entry can discard a restored,
unsubmitted pipeline frame and cancel its geometry reservation. It cannot
clear a real pipeline or geometry failure, operate across another owner, or
revoke already submitted color. Empty native frames require no producer
restoration. Geometry gains only read-only armed/failure accessors; normalized
GPU routing/control bytes match the prior proof. There is no fixed recovery
delay. Fresh geometry and pipeline receipts still govern reconstruction.

The comparison starts counting only after the first eligible native player
timestamp begins. This avoids consuming phase zero while ownership is still
being established. Query-ring backpressure thereafter drops samples without
changing phase or rendering policy. A stopped experiment stops creating new
timing intervals, while pending results can still drain.

Fresh Input/backend builds passed. Hardware and WARP tested live-native owner
acquisition, invalid bridge classification, withdrawal before depth, after
depth and after world, re-prime, genuine-failure preservation and submitted
color preservation. Existing D24/pipeline/UI ownership, original final output,
both source orders, XR crop, timing ring and complete-pair schedule checks pass.
The unchanged original final-color pixel proof was reused by helper/proof hash.
Six production configuration/parser cases and twelve readiness export checks
passed. Six report tests include strict V117/V118 receipt separation. All 150
installed shader hashes remained unchanged.

V118 was installed at 2026-10-01T06:45:17.0814959-04:00, receipt version
`V118-post-chain`, artifact `tests/artifacts/v118-scene-transitions`.
Backend SHA256 `09a27c7d564b6dbf48ef21110a0ecdaf0f3618ff24ac05c334c2db2331b21070`.
Input and installed hashes are frozen in its deployment/verification receipts.
Eight request markers and the V117 test INI remain the same. Rollback uses
`tests/restore_afw_after_v118.ps1` after preserving run logs/hashes.

Headset test pending: repeat the exact 20 seconds fixed outdoor scene, brief
menu open/close, 70 seconds fixed scene, quit/report sequence. This verifies
native phase-zero sampling and in-game menu re-prime; no gain can be reported
until the complete native/AFW/AFW/native comparison passes. Analyze archived
logs with `tests/afw_finished_compare_report.py --version V118`.

The native reference remains stereo on the same wider AFW canvas. Timestamps
span player-view entry through second queued XR upload, include possible queue
idle and exclude earlier work. Ordinary native/V93 equal-output comparison
remains outstanding. Upstream partner tone/exposure/bloom, retained native
families, overscan cost and the final AFW-active menu goal remain open. Native
menu/reset in this diagnostic remains a limitation, not the target solution.
