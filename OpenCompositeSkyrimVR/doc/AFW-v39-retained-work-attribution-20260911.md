# V39: retained rendering work attribution

User target: investigate at least 35% rendering reduction. V38 established
10.1008 -> 7.4065 ms (26.67%) with preparation/generation disabled. Reaching
35% on that baseline requires 6.5655 ms, another 0.8410 ms. Full AFW must also
pay for preparation/reconstruction; these diagnostic scopes do not certify
that target or any additional saving.

## Change

New optional `attribution=1` in Input's `[Experiment]` section, used only with
profile mode and OC rendering isolation. The original 1024-frame ABBA remains
first. A separate 1024-frame ABBA then repeats native/candidate/candidate/native
and samples a detailed trace every 17 frames. Both runs restore native stereo
on completion. Readiness/shader/draw-entrypoint changes restart incomplete
windows; no fixed shader warmup or cache invalidation was added.

GPU traces reuse the existing TrialGpuTimer disjoint frequency and first-Submit
render endpoint. At most one trace/query set is pending. The query pool is
bounded to 8192 timestamp transitions, nesting to 32 scopes; queries allocate
only during the second pass and that allocation frame is not traced. Polling
uses DONOTFLUSH with no GPU waits or Flush. Overflow, mismatched/unclosed
scopes and nonmonotonic timestamps reject the entire trace. Same-category
nested scopes avoid redundant markers. Scope durations are exclusive and
partition the pre-Submit render interval.

Observed categories:

- Qualified Lighting indexed engine helpers (same qualification as suppression).
- Other indexed engine helpers inside RenderWorld.
- Utility original SetupGeometry through RestoreGeometry, including helpers;
  this is not a claim that every Utility call is main-view depth.
- Observed direct/indirect D3D compute dispatches.
- Existing named image-space copy, tonemap, fog and other final method scopes.
- Remaining world and outside-world intervals, explicitly unclassified.

Compute inside a named final pass is assigned to compute, not double counted
in the parent. Unobserved instanced/indirect geometry and shader families are
not individually identified: they remain residual or within observed scopes.
Query/observer overhead and GPU scheduling can inflate these scope durations.
Use the second pass for prioritization; use the first, untraced ABBA to confirm
real savings after any optimization. Do not sum scopes as guaranteed removable
second-eye time. Shared work and correctness dependencies remain to be audited.

Isolation Utility callbacks forward originals directly and bypass production
AFW instrumentation, like the existing isolation Lighting path. Compute and
final observers attach only after the primary benchmark ends. No shader,
CommunityShaders DLL, warp, UI, NPC or rendering suppression change is included.
New trace exports require current frame/eye and the existing render thread.
The Input trace-active state is thread-local. Missing diagnostic exports or
hooks do not authorize new suppression.

## Report and next run

Artifacts: `tests/artifacts/v39-attribution/`. Run after the game exits:

```powershell
python tests/afw_attribution_report.py OpenCompositeInput.log OCUnleashedSKSE.log --output attribution-report.json
```

The report requires the original isolation comparison to pass, all second ABBA
boundaries, three or more complete traces per eye/block, exact stage accounting,
current-attempt sequence ownership, and matching mono draw receipts. It keeps
instrumented scope costs separate from the original benchmark. Freeze the three
SKSE logs before another launch overwrites them.

Live test: load the same save, face the same scene and remain roughly still for
about 60 seconds. The intentionally black partner-eye portion occurs twice,
then the experiment returns to ordinary stereo. Frame counts bound measurement,
not readiness. No shader recompilation is expected. Inspect the report to pick
the largest retained category; investigate/expand that specific rendering path
before requesting another identical measurement. Live outcome is pending.

## Validation and deployment

Release Input and OC builds passed (existing warnings only). Hardware and WARP
debug tests each passed 1024 exact per-eye pixel comparisons, six Lighting
variants, stereo/state restoration, asynchronous pipeline/statistics timing,
exclusive nested GPU traces, allocation-frame omission, mismatched/unclosed
scope rejection, capacity overflow rejection, and recovery/reset. Nine new
attribution report tests plus 13 existing benchmark report tests passed. The
existing persistent integration executable passed 1486 WARP debug checks.
OpenVR and all four isolation exports verified with dumpbin.

Installed Input, game and Vortex: `0292D892DB086936DDF209E018820FD27AD81B28840265D7B13653A2F9BFCE1B`.
Installed OC: `FB01FA20DDE8AE19D40E513830D8D86EE64DA1085886ECEEA538B6CAF5804FE9`.
Game and Vortex AFWEngineEye.ini add only `attribution=1`. Game opencomposite.ini
is unchanged with isolation still enabled. Installed VR.hlsli and CS DLL hashes
match V38; the build reused all seven core shaders. Backup of both Input DLLs,
OC and all three configuration files:
`build_clean_vs/afw_backups/20260911-v39-attribution/`.
Deployment receipt: `tests/artifacts/v39-attribution/deployment.json`.
Live trace coverage and retained-pass costs remain unverified until the next run.
