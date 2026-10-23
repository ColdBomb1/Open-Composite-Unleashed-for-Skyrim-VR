# V38: rendering isolation, first coverage stage

User wants the attainable rendering savings with AFW preparation/generation
removed, then to account separately for preparation and warp. V38 establishes
an independent native-stereo/qualified-single-eye comparison. It does **not**
yet establish complete second-eye elimination or the theoretical limit.

## Runtime boundaries

- `afwRenderIsolation=true` overrides effective AFW/ASW enablement and native
  AFW depth/hands retention. The production provider/cache/warp path is not
  enabled. Original INI preferences are retained for restoration.
- Separate versioned control exports provide a frame sequence and alternating
  source eye. Candidate decisions are sequence/eye checked and cleared at every
  frame start. AFW readiness, history and successful reconstruction are not
  prerequisites. Missing client decisions leave native stereo presentation.
- Input uses the existing qualified Lighting/main-depth shader contract,
  without publishing production AFW skip control. Normal menus suspend the
  trial. Its isolated Setup/Restore and draw paths bypass AFW mask/replay/input
  collection while preserving original engine calls and draw observation.
- ABBA uses native stereo baseline and engine-eye candidate, 256 frames/block.
  Incomplete attempts restart when shaders, observed D3D entrypoints or
  readiness change. Completion returns to native stereo, not perpetual blank
  partner output. There is no fixed renderer warmup delay.
- The omitted eye's normal compositor image is cleared to black immediately
  before swapchain release. The standard copy is retained in both arms, so
  presentation changes are not mislabeled as engine rendering savings.
- The existing asynchronous OC trial timer gets an additional timestamp at
  first eye submission (Skyrim's packed target has already been rendered).
  It reports render and submission/presentation portions with a common origin;
  no additional disjoint interval, blocking GPU read, or Flush was introduced.

## Coverage and V37 discrepancy

V37 fed confirmations only from the initially hooked D3D functions. Existing
DrawObserver code explicitly documents public entrypoint changes after IA
binding. Its callbacks now also feed mono receipts, deduplicated per helper.
Isolated Setup and Restore discover these entrypoints; new discovery restarts
the comparison, and observer failure disables the candidate. The completed live run below verifies receipt agreement for the qualified
candidate draws.

The candidate currently covers qualified indexed Lighting helpers only.
Utility depth, other shader families, object instancing/indirect work, compute,
postprocessing and shared preparation remain. Both world pipeline counters
and full pre-submit rendering time are collected. The report explicitly sets
`theoreticalLimitEstablished=false`. These remaining passes are the next
coverage targets, not costs that can be assigned to warp.

## Validation and deployment

- Release Input and OC builds passed; existing warnings only.
- Hardware and WARP debug tests passed: 1024 exact per-eye comparisons each,
  six installed Lighting shader variants, stereo/b7/GPU restoration, pending
  pipeline sample discard, staged GPU timestamps, independent eye alternation,
  stale decision rejection, suspension and benchmark restart/completion.
- Eight existing report tests and five isolation report tests passed. The new
  tests distinguish render savings from presentation cost, reject missing
  markers/reconstruction contamination/unconfirmed draws and never claim the
  full theoretical limit.
- Persistent native integration passed 1486 checks with WARP debug.
- Shader source unchanged; core build reused all seven precompiled shaders.
  The installed Lighting shader cache was retained.

Installed Input (game + Vortex):
`36BB2DA2F7B6A987823A7E556F6AB1F3A10B6E5658F60F7284850CE21DFB05ED`.
Installed game openvr_api.dll (built as vrclient_x64.dll, verified OpenVR and
isolation exports):
`86A4E20667CC83A19BD36139FC290E9AA520856EA48D1302FF9E32CD886D1F67`.
CommunityShaders.dll and shader files unchanged. Input config enabled/profile
remain 1. Game opencomposite.ini adds only `afwRenderIsolation=true`.

Backup: `build_clean_vs/afw_backups/20260911-v38-isolation/` contains original
game/Vortex Input DLLs, game OC DLL, complete prior INI and original hashes.
Artifacts and deployment receipt: `tests/artifacts/v38-isolation/`.
The first live run is now validated; see the completed-run results below.

Original test procedure (completed): launch, load the same save and keep the view roughly fixed for 45 seconds.
The candidate intentionally alternates a black partner eye; it should return
to ordinary stereo after completing the comparison. Read the current logs and
run:

```powershell
python tests/afw_render_isolation_report.py OpenCompositeInput.log OCUnleashedSKSE.log --output report.json
```

Verify the isolated-mode declarations, absence of provider/cache/warp activity,
all ABBA boundaries, both source eyes, mono receipt equality, and positive GPU
render markers before reporting savings. Normal AFW testing resumes by setting
afwRenderIsolation=false (with game stopped), or restoring the backed-up INI.

## Completed live isolation run: September 11, 15:06

The archived run passes the strict isolation and draw-validation report. One
incomplete attempt was discarded after shader/entrypoint discovery changed;
attempt 1 completed native/candidate/candidate/native blocks from 15:06:15 to
15:06:29 with stable 37 VS/733 PS. There are 579 accepted GPU stage samples
(121/136/202/120 by block), excluding 100 ms at each boundary. Phase 4 returned
to native stereo. Both source eyes are represented.

Equal-block GPU averages:

| Measured interval | Native stereo | Qualified single eye | Saving |
| --- | ---: | ---: | ---: |
| Rendering before first eye Submit | 10.1008 ms | 7.4065 ms | 2.6943 ms / 26.67% |
| Submission/copy/blank presentation | 0.0492 ms | 0.0430 ms | 0.0062 ms |
| Combined measured interval | 10.1500 ms | 7.4495 ms | 2.7005 ms / 26.61% |

Native rendering blocks were 9.9305 and 10.2711 ms; candidate blocks were
7.3034 and 7.5095 ms. Baseline drift was 0.3406 ms, much smaller than the
observed difference, though this is still a single scene/run, not a universal
performance estimate or a controlled confidence interval.

World pipeline counts fell 31.28% for IA vertices/primitives, 29.73% for VS
invocations, and 15.74% for PS invocations. World CPU was essentially unchanged
at 1.5209 -> 1.5367 ms (+1.04%). Candidate sampled eligible/mono/confirmedMono
counts agree exactly, averaging 510.97 per world frame. Cumulative counters
ended at 261401 mono and 261401 confirmedMono and stopped increasing after the
candidate blocks. The dynamic observer receipt correction is now live-verified.

Both mode declarations confirm native baseline, AFW/ASW providers disabled,
preparation disabled, and generation disabled. The isolation report found no
production reconstructed-submit/composited records. Together with the code
paths and pipeline counters, this establishes real engine rendering savings
with warp absent. It does not assign the difference from previous production
runs to warp: those were different measurements and preparation must be
reintroduced and timed separately.

This remains qualified indexed Lighting coverage, not complete second-eye
elimination. Utility depth, other shader families, object-instanced/indirect
work, compute/postprocessing, and shared preparation remain. Next expand or
attribute those retained paths using this validated isolation baseline before
measuring preparation and warp separately. No identical repeat run is needed.

Frozen logs/report: `tests/artifacts/v38-live-isolation/`, including
`report.json` and `work-comparison.json`. The nested draw-validation report
inherits legacy AFW metric names; the outer isolation comparison provides the
correct native-stereo/qualified-single-eye labels. No DLL/config/cache change
was made after this run; V38 isolation remains enabled, returning to native
stereo after its completed comparison.
