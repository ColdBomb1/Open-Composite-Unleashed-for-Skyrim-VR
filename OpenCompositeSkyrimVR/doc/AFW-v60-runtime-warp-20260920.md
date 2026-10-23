# V60: actual AFW integration and generation cost profile

The rendering-only cycle is closed. V59 validated a 32.4602% gross rendering
reduction (10.227644 to 6.907735 ms), with preparation and generation disabled.
The vertical blur saved 0.098005 ms and the user reported no obvious visual
problems. Those figures are not a prediction of V60's net saving.

V60 reconnects the scene controller, qualified geometry families, vegetation
and full-output vertical blur to actual AFW control. `runtime=1` is distinct
from render isolation; it never impersonates isolation or bypasses the existing
native player, depth, UI and menu collectors. The engine uses the bridge's
current sequence/eye only after skip readiness is granted. Player entry clears
identity; world entry binds it after WaitGetPoses; subsequent compute dispatches
must match; player return revokes it. Startup, reload, recovery, unsupported
shaders and unqualified UI/player draws keep their existing native behavior.
Stereo depth and culling stay intact. No fixed delay is added.

## Boundary found during integration

The isolation experiment omitted every partner-eye color draw, including player
materials. Actual AFW keeps the player's native materials in both eyes for the
working hand/body composite. The DeferredComposite and Burley eye reductions
only shade the selected half; the shadow raymarch reduction likewise omits the
partner eye. These are therefore **not qualified for native-player output**.
V60 retains all three lighting passes in runtime mode. Further reductions need
current-frame player ownership at the lighting boundary, with partner pixels
and any neighborhood dependencies preserved. This is required work, not an
assumption that all 32.46% gross savings survive integration.

Scene/state qualification already excludes the original player/material scopes
and stereo UI producer using `QueryEngineEye(false)`. The later normal draw
collectors still receive the original two-instance player draws. Full-output
blur remains suitable because its tested result preserves both eyes' pixels.

## GPU profile

Opt-in `runtimeProfile=1` samples every 17 eligible player views, stopping after
96 valid samples per source eye. One query set is outstanding; polling uses
DONOTFLUSH and never spins. Disjoint, out-of-order, stale, incomplete, or failed
output samples do not enter performance results. Shader compilation/capture
readback is not enabled. All seven release warp shaders remain precompiled.

The timer starts at the audited native player-view entry, records player
return and first eye submission separately, and ends before overlay creation.
It binds identity at world entry and verifies actual successful AFW output
against current render control before accepting a sample. The old whole-frame
trial timer and small UI timers cannot overlap its disjoint interval.

Stages: render, remaining compositor work, cache/preparation for both eyes,
current-eye processing, temporal-eye processing, main warp kernels, stereo
depth/color repairs, optional body repair, native-hand composition, current UI
composition, and warped output submission. Exclusive times sum to total.
Inclusive parent times overlap their children and must not be added to them.
These elapsed GPU intervals can contain queue starvation; they are not pure
shader-busy counters. This run has **no paired native control** and does not
yield a net saving percentage. Its purpose is functional integration and a
cost breakdown to direct actual generation optimization.

## Validation and next live check

Release builds and offline validation are required before deployment. The new
GPU fixture uses real compute work (clear-only work may be coalesced to zero
duration on hardware); it exercises nested timing, identity changes, repeated
worlds, wrong eyes, missing endpoints and pending-query ownership. Existing
engine pixel/state, native-player integration, UI blend/per-eye/invalidation,
menu gates and report/precompile tests remain part of validation.

Live: load the same outdoor save. Keep the view reasonably still for about
90 seconds, then briefly inspect menus, hands and moving NPCs/strafe, and reload
once if practical. Both eyes should remain visible; there is no blank-eye
benchmark phase. Exit normally and report completion plus any regressions.
This is the next actual AFW test, not another isolated render-filter probe.

Capture using `capture_afw_run.py tests/artifacts/v60-runtime-warp runtime-warp`,
then `afw_runtime_profile_report.py` on the two frozen logs. Require both-eye
quota, current runtime receipts, scope/identity integrity and complete stage
sums. Keep V59 frozen and do not compare different scene runs as a paired
native/AFW performance measurement.
