# V49: native scene region ownership

V48 completes its comparisons, but scene mode retains about 30% more pixel
invocations than V45 and loses around 32 qualified Effect entries/frame.
The small 0.038 ms matched gain does not establish an improvement. This change
addresses a reproduced state-lifetime conflict at the scene boundary.

## Native-code evidence and behavior

In the saved loaded Skyrim VR code, the pre accumulator calls RVA `1324000`
at `130991f`; the post accumulator calls `1332360` at `1309b83`. Both save
the global stereo byte at `3181708`, set it false, and restore their saved byte.
The first takes no arguments and its caller ignores the result. The second
consumes RCX, EDX and R8D and returns EAX; the wrapper preserves all three
arguments and the uint32 result. Installation checks audited entry bytes.

`tests/afw_native_scene_region_audit.py` verifies the captured code hash, both
direct calls, six flag accesses and the second routine's argument/return
instructions. Full disassembly and audit JSON are frozen with this build.
This is static evidence, not proof that either routine entered with an AFW
lease in the user's V48 run.

The regression sequence is: AFW holds false; native region saves false;
unsupported work releases AFW to true; native region restores its saved false;
later world qualification fails because the engine is now mono and AFW owns
no lease. Simply restoring b7 or checking the cached GPU byte misses that
ownership problem.

`NativeSceneRegion` now pauses qualification and releases the lease before the
native routine saves the flag. The routine retains its own mono behavior and
restoration. Scene qualification resumes after return. Nested regions preserve
the outer pause. A native routine failing to restore its incoming flag remains
a fatal, explicitly labelled experiment failure.

Both native entries are intercepted as ownership boundaries. No geometry,
shader family, compute dispatch or postprocessing operation is skipped by this
change. AFW still controls the surrounding scene state; V45 comparison arms
retain their prior path. Shaders, caches, settings and schedules are unchanged.
AFW preparation/generation remain disabled for the savings benchmark.

## Validation

- Release DLL and affected standalone targets build successfully.
- Eight hardware/WARP tests pass 9,216 pixel comparisons each, covering both
  eyes and Lighting/Effect/Water/Sky contracts. New checks reproduce the old
  stale flag, protect native/nested regions, resume selected-eye rendering,
  and verify subsequent stereo output.
- Entry-discovery tests still pass 549 checks on each driver.
- 99 Python tests pass, including paired native-region receipts, missing and
  duplicate rows, stale restores and forbidden baseline lease releases.
- Existing V48 menu/compute and draw-observer checks remain the prior evidence
  for their unchanged code; they were not rerun for this boundary-only change.

## Live check and limitations

Same outdoor save, same view for about 90 seconds. The existing three windows
run automatically before native output resumes. `AFW NativeScene sample`
reports calls, AFW releases and matched native restores by region, phase, eye
and attempt. The report requires matching scene receipts and consistent counts.
Regions not entered or not holding a lease must be reported as unexercised;
zero counts alone do not prove the suspected live conflict occurred.

Require restored coverage, matched PS work and GPU timings before calling this
the explanation for V48's regression or a performance improvement. Broader
scene/frame coverage and the user's complete selected-eye goal remain open.
Artifacts: `tests/artifacts/v49-native-scene-regions/`.

## Completed live validation

The September 18 run completed all three windows with 20/20 installed hashes
matching and no fatal/state failures. Gross render savings are 31.1787%
(9.929182 -> 6.833396 ms); the matched V45 comparison saves 0.149265 ms / 2.0742%.
Effect qualification recovered (32.933 -> 33.164 entries/frame) and matched
pixel-shader invocations change by -0.5525%, resolving the observed excess.
The native post guard releases one active AFW lease per sampled candidate
frame; both regions restore their incoming flag. The pre guard is entered
but never needs a release in this scene. See the
[live results and remaining scope](AFW-v49-live-results-20260918.md).
