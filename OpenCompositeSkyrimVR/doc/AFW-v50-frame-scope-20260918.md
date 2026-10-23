# V50: measure the earlier frame boundaries together

V49 establishes 31.1787% gross render savings, with recovered Effect coverage
and no extra matched PS work. The next unknown is the cost outside its world
accumulator. V50 adds a coarse diagnostic pass around the earlier native frame
stages. It keeps V49's rendering policies, shader files, cache and settings.
AFW preparation and generation remain off.

## Boundaries and scope

The diagnostic begins at native player-view entry `5b9330`, before depth. All
wrappers call their originals and preserve existing entry detours. Runtime
installation verifies bytes against the saved loaded-code capture. Shadow
masks has a CS entry jump, so its native continuation is checked and MinHook
retains the jump. CS call-site wrappers outside a native entry remain in the
enclosing residual interval. The installed RC59 DLL is unchanged; the newer
reference source tree is not built or deployed.

| Scope | Native entry RVA | Argument handling |
|---|---|---|
| Player view | 5b9330 | Pointer, full uint32 EDX, bool R8B |
| Depth prepass | 1323250 | Two bools |
| Shadow masks | 1323680 | Bool; existing CS entry chain retained |
| Light projection | 1323740 | No arguments |
| First person | 13218c0 | Two bools |
| Water effects | 5b9c00 | Preserve caller's RCX pointer |
| World | 1323b10 | Existing bool wrapper |

The player-view code saves EDX as a DWORD, so V50 preserves all 32 bits despite
the reference annotation declaration using bool. The static audit checks this,
all six new installation byte patterns, the installed address-library mapping,
and the nested call from shadow masks to light projection at `132371e`.
Light projection time is exclusive of its parent, avoiding double counting.
Depth's accumulator remains `34859d8`; no eye suppression is added there.

## Measurement and validation

Existing native/scene timing, matched V45/scene timing, and coverage diagnostics
run first. A fourth native/scene/scene/native window follows, with 256 qualifying
frames per block and up to six sparse traces per eye per block. There is no
fixed-time readiness delay. Shader/entry changes restart the active attempt.

The pass uses the existing render-to-Submit timer's disjoint/frequency and
timestamp pool. It adds no disjoint query, GPU wait, flush, image readback or
render-state change. The pool allocation frame is omitted. Fine-grained draw,
compute, Utility and image-space observation is not enabled by frameProfile.
Hooks used by the rendering policy remain active.

The new backend export `OCUAFWRenderFrameTraceV1` gates the extended stage
vocabulary. Earlier clients retain their original logged stage list. All
durations partition the whole render interval into pre-player residual,
pre-world residual, named stages, world and post-world residual. Native scopes
can nest. Exactly one world invocation and matching sequence, eye, phase,
attempt and policy are required. Invalid transitions, changing shader sets or
duplicate player-view calls invalidate the sample.

Receipts use diagnostic scene phases 60–63 so they cannot contaminate phases
0–3, 20–23 or 40–43. The report checks GPU and CPU receipts, actual mono draws,
all three compute policies, complete nonoverlapping stage durations, and at
least three samples per eye per block. Missing depth/world boundaries fail
validation. Optional stages with no calls have unknown cost, never zero cost.
No theoretical ceiling or achievable reduction is inferred from scope cost.

Validation completed before deployment:

- Release Input and OpenComposite backend builds pass; new and original trace
  exports verified in the backend DLL.
- Hardware and WARP debug tests pass 9,216 eye-pixel comparisons each, existing
  trace/overflow/compute tests, and six new coarse-frame scenarios: valid scope
  partition, wrong frame identity, missing/duplicate world, wrong policy and
  recovery after invalid samples.
- 107 Python tests pass. New cases reject incomplete/duplicate receipts, wrong
  eyes/policies, changed attempts, missing depth, bad/overlapping timings,
  insufficient eye coverage, and instrumentation from the detailed pass.
- Static loaded-code boundary and installation-byte audit passes.

## Deployment and live run

Artifacts and deployment receipts: `tests/artifacts/v50-frame-scope/`.
V49 rollback: `build_clean_vs/afw_backups/20260918-v50-frame-scope/`.
Updates: both Input DLL destinations, both experiment INIs, and the game's
OpenComposite backend. All 20 installed files are verified; 15 controls remain
unchanged. No shader recompilation is expected from this change.

Load the same outdoor save and keep the same view for about 90 seconds after
the phase switching begins. The extra diagnostic window also alternates native
stereo and the deliberately blank partner eye. Native output resumes once all
four windows finish. Exit normally, then collect the logs and run
`tests/afw_frame_scope_report.py` plus the existing scene report.

Live result (September 19): the three existing windows pass at 31.9853% gross
render savings; the new coarse profile records no traces and fails validation.
See [V50 live results](AFW-v50-live-results-20260919.md). No earlier-stage cost
or maximum savings can be inferred from this run.
