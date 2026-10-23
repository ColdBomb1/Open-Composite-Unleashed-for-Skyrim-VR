# Depth cost and material-boundary trial

**Superseded test harness:** the first live run saved both bundles but issued
zero stereo-depth draws. Its GPU timestamp source was disabled. No cost or
visibility conclusion is supported. See `AFW-depth-cost-trial-v2-20260907.md`
for the corrected clear observer, opt-in timing lease, tests and deployment.

## Purpose / performance constraint

AFW must preserve a worthwhile performance advantage. A full second-eye depth
prepass is a candidate, not a required production architecture. Do not silently
spend the saved eye-render time on depth, native layers, reconstruction or
captures. The next test measures its incremental cost before native player
material reconstruction is wired into the original lighting pipeline.

This is NOT a new final hand/warp fix. No shader, world warp, DLSS evaluation,
Community Shaders source/config, HUD composition or existing native-layer
readiness contract is changed in the isolated deployment. Color shading is
still skipped normally. Screen-space consumers can nevertheless react to the
newly populated scene depth; watch for that in the test.

## Automatic run

Requires the new matching OC/Input DLLs, `afwNativeSceneDepth=true`, ordinary
AFW + render skip, and `AFWMaterialBoundary.request` in the game directory.
The request is moved into a uniquely named `AFWCaptures/MaterialBoundary-*`
directory once. Without a request this SKSE build does not retain stereo depth,
even if the INI option remains true. No old native-player/temporal capture is
armed. Keep DLSS/DLAA/FSR/ASW disabled for this test.

Load the same outdoor save, keep the headset on, face a fixed scene containing
nearby geometry and hands, and stay approximately still for **60 seconds**.
No precise movements or button timing are required. Then quit normally.

| Seconds of continuous eligible gameplay | Mode |
| --- | --- |
| 0–10 | Warmup; ordinary AFW |
| 10–18 | A: ordinary AFW baseline |
| 18–26 | B: eligible original stereo depth draws retained |
| 26–34 | A: ordinary AFW recovery baseline |
| 34–50 | Diagnostic-only retention; two sampled eye parities near 44/46 seconds |
| 50+ | Ordinary AFW; late readback/writer may finish |

The retention gate changes only at a new control frame. It is disabled after
the trial, on gameplay/menu interruption after warmup, main-depth identity
change, or observer failure. Hook installation failure is not treated as a
successful native depth pass. Do not open the menu during the test. Quit early
if uncomfortable; no process is launched or restarted automatically.

## Performance data

`performance.txt` and SKSE log phase summaries report actual issued/rejected/
missing-clear counts, observed control-frame cadence and GPU query samples.
The first eight control frames of each measurement phase are discarded.

- Cadence is CPU-observed frame-to-frame time, including runtime scheduling;
  it is NOT isolated application CPU time or GPU execution time.
- `OCUAFWNativeSceneDepthPerfV1` exposes **already completed** backend D3D11
  timestamp results. No additional timestamp queries, GPU waits, fallback
  estimates, or OVR perf hook are installed. Publication is atomic and the
  reader tries once without spinning or taking a mutex.
- Each GPU result has a unique serial and the query's original begin tick.
  Duplicate, pre-phase, future, >1-second-old, nonfinite and invalid results
  are excluded. Missing samples remain missing, not zero milliseconds.
- GPU elapsed time is the existing backend timestamp span, not a new claim
  of pure GPU busy time. It can include idle gaps when submission is CPU-bound.
- Expensive material binding inspection, texture allocation, GPU copies,
  nonblocking Map and disk writing happen only AFTER A-B-A measurement.

Both measurement phases include the same installed fast-path draw hooks.
The B phase additionally includes conservative per-draw state queries, which
are prototype CPU overhead. If that overhead dominates, cached state tracking
must be justified/tested rather than hiding the measured cost. No production
speedup is asserted from passing the synthetic tests.

Decision: compare baseline/recovery agreement, added GPU/cadence cost and actual
retention coverage. A refresh-rate cap alone cannot certify equal cost. If the
candidate consumes too much of AFW's gain, reject full-eye retention or try
validated player-local visibility/tile bounds. Restricted raster coverage can
reduce depth fill cost but does not automatically remove geometry/vertex work.
Missing target-only surfaces still cannot be inferred exactly from the other eye.

## Diagnostic data / limitations

`AFWMaterialBoundaryProbe.h` observes main-depth-domain color attachments at
actual public draw entry points, including all writable MRT slots. It then
records matching bound PS/CS SRVs at draw/Dispatch/DispatchIndirect boundaries.
It does not assume fixed render-target IDs or depend on CS hooks. Original
draw/dispatch arguments and pipeline state are preserved.

These are **candidate** dependencies: binding a resource does not prove that a
shader reads it. No reflection of the loaded shader bytecode, copied-resource
alias tracing, DrawAuto, command-list inspection, or unknown public-entry-point
coverage is claimed. A changed compute entry point stops the probe. The trace
is bounded to 32 attachment records and 96 events per sampled frame. A frame
may begin after earlier setup, and metadata explicitly records that limitation.

At the first matched material candidate without a predicate, a full main-depth
subresource is copied to staging. The original depth resource/layout/frame and
eye, retention counters, candidate slots/shader identities and snapshot event
are saved. The two files are **experimental depth**, NOT independently rendered
native truth and NOT proof of complete target-scene visibility.

One plane is limited to 64 MiB. One staging texture plus one CPU payload is
at most 128 MiB; no second sample until the preceding writer completes. Query
polling uses DONOTFLUSH, mapping uses DO_NOT_WAIT on later control frames, and
disk writing is off the render thread. There is no runtime Flush or GPU wait.
Source resolution above the cap yields metadata without a depth image; it
does not allocate unbounded resources. Two eye-parity bundles then stop.

Do not repeat the already-proven raw-player replay capture. The missing
production step is still coherent skipped-eye world materials plus original
native player shading/visibility. This trial determines whether the depth
prerequisite is viable and narrows where material reconstruction belongs.

## Verification / deployment isolation

`OCUAFWNativeSceneDepthTests` now also exercises automatic A-B-A scheduling,
abort/return-to-baseline, GPU-sample filtering, actual public Dispatch hook
forwarding, both parity snapshots and exact asynchronous depth bytes despite
later scene clears (D24/D32). Hardware and WARP debug runs pass 15,815 checks
plus 8,664 existing exact depth pixels / 38 original callback checks. No D3D
debug warnings. Existing native-player and body-probe hardware/debug suites pass.

The isolated `build_capture_review_source` received only the depth API/header,
one Config option, and read-only GPU timing export/origin tag. Its ASWProvider
and DlssUpscaler sources were NOT replaced with the development tree's unshipped
experiments. The isolated OC and new Input Release builds pass. Export names
were checked in the compiled OC DLL. No commit/push was made.

Pre-test game DLL/INI and the five touched isolated source files are backed up:
`build_clean_vs/afw_backups/20260907-depth-trial/`.
The pre-test OC/Input/INI SHA256 hashes were respectively
`5CE6A550878DBFD2EFFF82D0A06EC8925F47FE2D44E3EED922D85059113E206C`,
`999C9A05D59AAE653F6D5F485E6BA361D4A3F696439B25F68BF1255FCBDB2734`,
`597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`.

### Live test deployment

Deployed after the game-exited check; game and Vortex copies match:

- OC SHA256: `D409055E53EA7E051F4316792437113A17691EC3B13B6489A4A79336702717EF`
- Input SHA256: `8B47B1A8AD9936A288BCCF307877CDF910B25EFFF539A613B56E514DE0AE9BA1`
- INI SHA256: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`

Only `afwNativeSceneDepth=true` was added to the prior configuration. AFW/render
skip remain on, DLSS/DLAA/FSR/ASW and old ASW capture remain off. The sole armed
game-root request is `AFWMaterialBoundary.request`. Both DLL and INI Vortex
backups are retained separately in the same backup directory. No test result
from the actual game is known yet; the user must run the one-minute test.
