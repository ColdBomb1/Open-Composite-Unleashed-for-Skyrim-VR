# V62: sky rays, nearest border fallback and runtime startup ordering

## Reconstructed view edges

Clear depth is a sky sentinel. It no longer has to behave as geometry at the
finite far plane during camera motion. The native-history projection tries the
infinite-ray clip depth `far/(far-near)`, validates the resulting sky-plane
identity and uses its XY correspondence. Translation cancels while rotation is
retained. The previous narrow near-one path remains for compatible existing
metadata; this does not widen geometry tolerance or permit foreground sky taps.
Both initial history and final spatial-fill depth eligibility use this helper.

Sky does not use the NPC-motion preference: game sky motion vectors may omit
camera motion. A regression with available current sky and disagreeing motion
fields verifies that valid sky history keeps priority.

When history cannot cover a sky pixel, current-eye gather can now use a ray
(`w=0`) rather than translating finite geometry. Only exact clear-depth taps with
finite color and no native-player ownership can supply sky. Bilinear support
must still reach one half. Geometry keeps the existing per-tap depth validation.

Final fallback now tries the closest clamped border texel before the directional
search. Previously it began at radius one, skipping a usable border sample and
offsetting rows/columns. Current-player masks and V32 foreground rejection still
apply. V61 moving-surface selection is unchanged.

There is no new texture, render, dispatch or GPU readback. Two affected embedded
shader entries are rebuilt ahead of game startup. Truly unseen pixels beyond
both inputs still require approximation; this does not create new field of view
or guarantee exact newly exposed geometry. Live validation of the reported line
is required even though the reproduced black-sky and border-tap cases pass.

## Runtime startup

The Input scene observer records its context/callback at installation but defers
hook creation in actual runtime mode. Backend export
`OCUAFWRenderBindingsReadyV1` returns true only for the matching context after
both RT entry hooks enabled successfully. The first owned world attaches Input
observers around that established chain, before authorizing scene control.
Missing readiness retains normal rendering, with bounded diagnostics. Later
patch loss still fails closed. Diagnostic isolation behavior is unchanged.

A separate fixture DLL owns another MinHook instance, reproducing the backend's
module boundary. The scene-binding test defers installation, adds the foreign
RT hook, attaches the scene observer and confirms both callbacks and original
forwarding, state restoration and genuine lost-hook rejection. This avoids
weakening the entry-integrity check merely to make the live failure disappear.

GPU timer creation no longer captures setup-thread ownership. Its first valid
immediate-context Begin establishes the render owner; null/deferred/foreign
contexts still fail. The cross-thread setup fixture fails with V61 and passes
with V62. New bounded Begin receipts expose owner and pending state.

## Validation and live check

Exact production shaders on hardware/WARP: 45,312 view-edge checks covering
both yaw directions, physical translation cancellation, current sky with eye
translation, foreground/hand exclusion and horizontal/vertical fallback edges.
The initial frozen V61 shader fails the new sky-border fixture. Existing moving
history (34,064), gather/V32 (61,446), native-history/sky (67,434), engine state
(9,216), native integration (1,486), UI (49,492), timer (140), and binding chain
(554) checks run per device. Menu (236), Python (166) and Release builds are
required; exact receipts are in `tests/artifacts/v62-view-edges/verification.json`.

All game settings remain V61: real AFW and runtime profiling enabled, isolation
off, stereo depth/native-player lighting, normal UI/hands. No shader-cache reset.
The profile has no paired native control and cannot establish net savings.

Next run: usual outdoor save, reasonably steady view about 90 seconds for the
bounded cost profile; then look toward roofs/sky and nearby posts while strafing
both directions and thumbstick-turning. Watch edges, NPCs, hands and menus; reload
once if practical, then exit normally. Both eyes remain visible.

Capture before any deployment with `capture_afw_run.py
tests/artifacts/v62-view-edges view-edges`; run `afw_runtime_profile_report.py`
against the frozen logs. Require bindings_ready, no observer failure, actual
per-eye scene/vegetation/blur receipts and completed 96-sample per-eye stage
profile. If incomplete, use the explicit caller/owner/Begin diagnostics; never
infer working reductions or measured savings from ready=true alone.
