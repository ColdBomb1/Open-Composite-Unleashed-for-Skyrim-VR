# V88: restore normal rendering during late-color capture

V88 Input is installed; `NativeLateColorCapture.request` is armed. Input SHA256:
`5e6d42e854be134ac5dc9d16864f7249893adb9b915738818fec26b73da3109d`.
Backend V84, all reconstruction shaders, settings and rendering reductions are
unchanged. This repairs the capture setup; it does not enable a new optimization.

## V87 result and cause

The user reported hand warp bubbles and peripheral seams. No late-color bundle
was captured, and the request was still present after exit. All 32 installed
files matched the V87 deployment. Logs show native-hand composition and the V68
quality path never activated, while single-eye world rendering did activate.

Input deliberately treats every `AFW*.request` as an exclusive rendering
experiment. V87 incorrectly named its passive request
`AFWLateColorCapture.request`. Startup discovery latched diagnostic ownership,
blocking persistent native hands. The capture Tick was gated on that same native
path, so it could never consume the request. Native-history border exclusion
also requires native-hand history; the legacy fallback did not use it. This
explains why previously accepted quality protections were absent. It repeats
the marker naming error already documented in V64.

The log initially printed diagnosticOwns=false before discovery, then suppressed
further messages because the lifecycle state did not change. V88 also logs
ownership transitions, even when the state remains waiting.

The failed run is preserved in
`tests/artifacts/v87-live-quality-regression-20260927/`. It is not valid quality
or performance evidence for the intended native-hand AFW path. V87's capture
copies never ran. V85's accepted path logged native-hand composition and a
26-pixel history-color border in both eyes; neither appeared in V87.

## Repair and validation

The observer now shares the `NativeLateColorCapture.request` constant between
production and tests. The original exclusive-marker rule remains intact. Both
DLL destinations were backed up before either overwrite; the old request was
preserved and renamed. The other 30 installed files and CS settings still match.

The new integration test runs actual Input marker discovery, V2 readiness and
the real recorder together, at a constant timestamp and without a benchmark
transition. It fails with V87's filename (`late-color marker took Input policy
ownership`). With V88 it activates native hands from pipeline evidence, arms
the capture, preserves the request receipt, and remains active after consumption.
An exclusive marker alongside the passive request still blocks retention.
The old V87 marker is retained as a negative regression case.

- Release Input and both affected test targets build successfully (existing warnings).
- Native runtime integration: 1,633 checks each on WARP and hardware debug devices.
- Capture: 78 checks each on WARP and hardware, exact two-eye bytes and application
  state preservation, asynchronous readback, rejection controls, zero D3D warnings/errors.
- Frozen deployment, test logs, source snapshots and diffs:
  `tests/artifacts/v88-passive-late-color/`.

The capture format remains version 87. No late-color shader omission, native
performance comparison, or shader-cache rebuild is enabled. Performance work
still needs actual complete pairs and the whole-frame fallback contract in the
V87 handoff; this repair does not establish those contracts.

## Next run

Load the usual outdoor save, keep hands/weapon visible, and move and turn normally
for about 20-30 seconds, then quit. No phase change is expected. Confirm hand
bubbles and peripheral seams are gone. Require native composition and V68
quality activation in the logs, then inspect and preserve both capture bundles.
The capture can perturb timings, so do not treat this as a performance comparison.
