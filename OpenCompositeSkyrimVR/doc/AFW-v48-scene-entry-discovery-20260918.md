# V48: scene binding entry discovery

**Live result:** all three comparisons/diagnostics completed with no fatal
observer or state errors. Gross render savings were 29.5526%; matched against
V45, only 0.038 ms improvement and 29.7812% more PS invocations. See
[V48 live results](AFW-v48-live-results-20260918.md). V49 is the next correction.

V47 loaded correctly but never started its benchmark. All 20 installed hashes
matched; the game was stopped when logs were frozen in
`tests/artifacts/v47-live-scene-20260918-112747/`. At 11:25:45.595, the first
world frame reported `AFW EngineEye unexpected draw observer failure`.
No phase boundaries followed, no eligible geometry was counted, and candidate
remained false. There is no valid V47 performance comparison.

That message was shared by several checks and did not identify its caller.
The exact live cause remains unproven. In particular, zero state-failure
receipts and failure before the native baseline do not establish a b7 or
mono-state regression.

## Reproduced defect and correction

The scene controller treated the five shader/target binding function addresses
captured at installation as immutable. A standalone test on both hardware and
WARP changes the public context threading mode and demonstrates all five
addresses changing. Binding constant buffers produces another table change;
checking only before the eye-constant binding misses that transition too.
This is a demonstrated flaw consistent with the failed run, not proof that
this was its unlabelled failure.

`AFWSceneBindings.h` now discovers the current public function bodies at the
native state-flush boundary and again after the eye constants/native refresh.
Each discovered address has its own original trampoline. The before-binding
callback restores the mono lease once, including through nested native refresh
calls. Discovery is bounded to eight addresses per operation. A changed hook
patch, unknown hook owner, exhausted capacity, context mismatch, or MinHook
failure still disables the experiment. No production code changes a context's
threading mode or writes its vtable.

Discovered entries contribute to the existing benchmark epoch, so an unfinished
comparison restarts after an entry change. Readiness is based on observed state;
no fixed warm-up delay was added. Every fatal controller call now identifies
its source and reports binding/compute/draw observer diagnostics. After failure,
the zero-frame receipt spam and misleading "no eligible shaders yet" messages
are suppressed. The analyzer exposes the fatal message in its invalid reasons,
even when no phase started or a later schedule restart appears.

The native/scene, V45/scene, and separate coverage-audit schedules are unchanged.
AFW preparation and generation remain off. V48 addresses benchmark startup
and observation; it does not establish greater GPU savings or complete one-eye
rendering. V46 remains the last valid scene-controller result: roughly 30.55%
gross savings versus native, with no incremental gain over V45 and increased
pixel-shader invocations that still require investigation.

## Validation and next live check

- Release DLL and affected standalone targets build successfully.
- 96 Python report/contract tests pass, including first-frame failure and
  failure retention across benchmark restarts.
- Hardware and WARP entry-discovery tests each pass 549 checks: 12 mode
  transitions, 60 exactly-once callbacks, real VS/PS/GS/RT/UAV forwarding,
  b7/stereo restoration, foreign-context exclusion, and rejection of a removed
  hook. Each discovers 20 distinct operation addresses without unbounded growth.
- Eight hardware/WARP eye tests pass 8,192 pixel comparisons each, across
  Lighting, Effect, Water and Sky contracts.
- Draw-observer tests pass on both drivers; menu/compute tests each pass
  49,222 checks on hardware and WARP.

Artifacts and deployment hashes are in
`tests/artifacts/v48-scene-entry-discovery/`. No shader/cache/settings changes.
The installer verifies all 20 existing paths, backs up the four DLL/INI
destinations, deploys, and verifies those four plus 16 unchanged controls.

The planned live validation used the same outdoor save/view for about 90
seconds: native/scene blocks, matched V45/scene blocks, separate native/scene
diagnostics, then native output. It now passes complete receipts for both eyes,
zero state faults and verified deployment hashes; detailed results are linked
above. It does not demonstrate additional performance from scene control.
