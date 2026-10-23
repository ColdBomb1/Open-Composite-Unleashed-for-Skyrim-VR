# V61: moving surface color and render-thread ownership

Two changes address the completed V60 run. Live validation is pending.

## Moving NPC history

The native-history path previously accepted old color whenever current target
depth agreed with history depth after camera reprojection. Tangential animation
can preserve depth while changing the face/body texture's screen position.
Current-eye color filled newly exposed pixels beside stale accepted history,
producing a narrow duplicated strip. Earlier V31/V32 fixes covered gaps and
rejected historical foreground in spatial fill, but not this valid-depth case.

On an accepted history pixel, V61 subtracts cached camera-only motion from
cached game motion at the history coordinate. A residual above half a pixel
requests current same-frame color using the existing target-depth-to-other-eye
gather. The gather still validates depth, finite inputs, bilinear coverage and
native-player masks. When unavailable, the previously validated history remains.
Stationary/camera-only surfaces retain history; current target hands still own
the final color/depth/motion tuple; clear sky keeps its existing validation.

The existing `cameraMvAvailable` constant now encodes 0=absent, 1=camera-only,
2=camera plus game history motion. Previous `>0.5` consumers retain their meaning.
The new detector requires 2, temporal mode and enabled motion vectors. There is
no constant-buffer size/layout, SRV, texture, dispatch, readback or second-eye
render addition. Two motion reads are added for accepted eligible history;
current color gathering is conditional. GPU cost still requires a live profile.

Limitations: historical motion cannot detect the very first frame an actor
starts moving. Surfaces hidden in the current eye still rely on history. Motion
field quality and view-dependent shading need in-headset validation. This is not
an assertion that all animated reconstruction artifacts are solved.

## Controller and measurement

Installation no longer assigns the loading callback's thread as render owner.
A nonzero sequence, valid eye and valid bridge/context at the world hook claim
the owner atomically. The first such world remains native because it did not
enter an owned player scope; the next player call can open normal runtime
control and timing. No fixed delay is introduced. Wrong-thread or unready calls
cannot acquire/replace ownership. Save reloads clear frame identity through the
existing lifecycle and retain the established thread.

Bounded logs distinguish installation, waiting for bridge, acquiring the render
thread, entering the player scope, and profiler export caller/owner. Runtime
state/scene receipts still require actual execution. The report parser now
records the actual build and rejects mixed/missing build identity. It still
requires 96 valid samples for each eye and complete stage/state receipts.

Depth, native-player lighting, menus and all installed settings remain as V60.
This profile has no paired native control and cannot establish a saving percent.

## Validation and next run

`AFWMovingHistoryTests.cpp` executes the exact production shader on a D3D debug
device. It covers both movement directions, fractional stereo correspondence,
same-depth texture overlap, camera-only motion, absent/nonfinite fields,
occlusion, offscreen/hand-masked/invalid current color, threshold behavior,
clear sky and final hand ownership. The frozen V60 shader fails the new fixture;
V61 passes 34,064 checks on both hardware and WARP. Existing current-world
gather/V32 edge fill (61,446), native-history/sky (67,434), engine pixels/state
(9,216), GPU timer/owner (138), native integration (1,486), and UI (49,492)
checks also pass per device. Menu checks (236) and Python tests (166) pass.
Both Release DLLs build. Two affected core shader entries were precompiled,
five reused; the subsequent build reused all seven. No game-start compilation
or shader-cache reset is requested. Full receipts are in
`tests/artifacts/v61-moving-history/verification.json`.

Next live run: load the usual outdoor save, leave the view reasonably steady
for about 90 seconds to collect the bounded profile, then watch a walking NPC
and strafe past one. Follow with head turns naturally; there is no requirement
to keep an NPC centered while standing still. Briefly check menus/hands and
reload once if practical, then exit normally. Both eyes should remain visible.

Capture first with `capture_afw_run.py tests/artifacts/v61-moving-history
moving-history`, then run `afw_runtime_profile_report.py` on the frozen Input and
backend logs. Require real controller execution and both-eye completed samples.
Read owner/startup diagnostics if absent; do not call installation proof of work.
