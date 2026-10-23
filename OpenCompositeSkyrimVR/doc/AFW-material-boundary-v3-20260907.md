# AFW depth trial result and material-boundary follow-up

## Completed v2 run

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/MaterialBoundary-99252-2245161250`.
The user completed the stationary depth-cost trial. Both parity samples saved.

| Phase | Frames | Retained depth draws | Missing clears | GPU samples | Mean elapsed GPU span |
| --- | ---: | ---: | ---: | ---: | ---: |
| Baseline | 600 | 0 | 0 | 297 | 10.8947 ms |
| Stereo depth | 600 | 311,282 | 0 | 297 | 10.4099 ms |
| Recovery baseline | 600 | 0 | 0 | 297 | 10.7396 ms |

Mean control-frame intervals were 13.3389, 13.3348 and 13.3335 ms. The depth
phase actually executed, unlike v1. Two clear entry variants were observed;
the current-clear prerequisite stayed intact. Diagnostics added 646,881
retained draws; after the trial the issued count stopped at 958,163.

There is no measurable incremental cost demonstrated by these aggregate
numbers in this capped stationary scene. This does NOT prove free depth,
a speedup, complete coverage, or acceptable cost in all scenes. Timestamp
spans include CPU submission gaps, not solely GPU busy time. Do not turn this
experiment into a permanent full-stereo requirement based on this one run.

`tests/afw_material_depth_audit.py` checks raw depth layout and byte counts and
produces shared-scale previews. Output is in
`build_clean_vs/afw_depth_trial_v2_audit`. D24 depth is 5156 x 2578. Nonclear
coverage: sample 1 real eye 0 92.1777%, retained eye 1 92.4397%; sample 2
retained eye 0 92.2161%, real eye 1 92.4700%. No invalid device depths.
There are 542 and 541 retained draws inside the two sampled frames. Both
eyes show coherent scene/hand silhouettes. These are NOT native-oracle
comparisons; differing stereo images cannot be compared pixel-for-pixel
to prove visibility. No physical distance inferred without projection data.

## Unresolved boundary

The trace found eight main-domain MRT attachments and later pixel-shader
dependencies, but **zero recorded compute dependencies**. Sample event 32,
`draw ... mrt0@0 mrt1@2`, triggered the depth copy. It is not certified as
the first material consumer or pre-lighting boundary. Resources bound as
SRVs need not be used by a shader. Pointer/RT IDs are per-run, not constants.

Local CS source suggests deferred compute material consumers, but the loaded
DLL is not guaranteed to match that checkout. Logs show renderer and captured
immediate contexts both `0x29782654368`; a simple different-context hypothesis
does not explain this run. No CS source, DLL or settings were changed.

The v2 compute observer only checked the two dispatch entries at frame
boundaries. Bind operations can select another public entry within the frame.
It also guarded the callback but not nested original dispatch forwarding.
These are verified observer limitations, NOT yet proof of why this game's
compute events were absent. The next capture distinguishes missing callbacks,
different contexts, no matching resources, and actual candidate dependencies.

## v3 changes (Input only; no new displayed warp)

- Bounded public-body discovery for Dispatch, DispatchIndirect and five CS
  bindings (SRV, UAV, shader, sampler, constant buffer). Refresh after original
  bindings and frame boundaries, at most eight entries per kind. Never replace
  a runtime vtable or change threading mode. Never hook private driver APIs.
- Original arguments and work forward exactly once even through nested
  observed entry bodies. Unknown/conflicting hooks disable observation rather
  than assume coverage. Foreign/deferred contexts are counted, not queried.
- Pause observation/discovery once diagnostics finish. Installed forwarding
  trampolines remain process-lived; no diagnostic state queries after pause.
- Two sampled frames record up to 64 unique compute binding sets each, even
  when no known MRT is bound. Include optional debug labels, input/output
  resource identities/layouts, shader identity, predicate, dispatch dimensions
  or indirect buffer/offset, caller module and RVA. No indirect argument map.
  Labels/callsites are attribution clues, not shader reflection or execution
  proof. The dependency trace has a separate budget so early unrelated compute
  work cannot consume it. Dropped-record/callback/entry counters are explicit.
- Existing single depth-plane staging/readback budgets and asynchronous
  DONOTFLUSH/DONOTWAIT behavior unchanged. No material/color readback, new
  geometry replay, native oracle render, native layer publication or CS dependency.
- New one-shot `AFWMaterialBoundaryOnly.request`: 10 s warmup, 16 s diagnostics,
  then ordinary AFW. Samples approximately 20 and 22 s after gameplay starts,
  gated on opposite eye parities and completed previous readback/write.
  Fixed retention end at 26 s. Menu/target/observer failures fail closed.
  No A-B-A repeat and no timestamp lease in this mode. Report explicitly says
  `gpu_measurement=not_requested_boundary_only`. The old full trial remains
  available via `AFWMaterialBoundary.request`; simultaneous requests reject.

## Verification

Input Release build passes (existing unrelated Main.cpp warnings remain).
Native-depth suite passes 18,581 checks, 8,664 exact depth pixels, 38 original
draw callbacks on WARP and hardware, both with and without D3D11 debug.
No debug-layer warnings/errors. Tests include within-frame entry replacement
after binding, nested forwarding, direct/indirect args, zero dispatch, foreign
context exclusion, pause/resume, conflicting-hook failure, all five bindings,
real direct/indirect GPU results, capture labels/callsites, and short-mode
timing/reporting. The fixtures do not establish Skyrim's material semantics.
`git diff --check` passes (existing line-ending warnings only).

## Next live test

Same outdoor save, face a fixed scene with hands and nearby geometry visible.
Stay approximately still for **35 seconds after loading**, then quit normally.
No precise movement/button timing needed. Avoid menus; stop if uncomfortable.
There may be brief capture hitches. This is to locate original material/lighting
boundaries before implementing reconstruction, not to judge a new warp fix.

Only OpenCompositeInput.dll needs replacement. OC and INI stay byte-identical
in game and Vortex. Previous Input DLL, OC DLL, INI and v2 run logs are preserved
under `build_clean_vs/afw_backups/20260907-material-boundary-v3` before deployment.
Capture inputs remain untouched. No commit, push or unrelated file deployment.

Expected hashes:

- OC: `B544672121A51E7A097D5F6FCAEDE6C28A340EB4DA7B74A280A340E52F56F558`
- Input v3: `158EB5BD3EF79866FC212DD8FDB91AB7257CA1AA33EC532C554A38A08C5881AC`
- INI: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`

2026-09-07 09:29 local: deployed Input v3 with Skyrim exited; all six game/
Vortex file hashes verified. OC/INI unchanged. The sole request in the game
root is `AFWMaterialBoundaryOnly.request` (663 bytes). Awaiting the user run.

## Implementation gate remains

The final native-player producer is not functional yet. Do not replace raw
MRT0 with shaded color or call the retained depth a complete native visibility
oracle. Resolve the observed material boundary first; then preserve native
target-eye player materials while reconstructing omitted world material
context before original lighting. Keep final color/depth/motion provenance
and DLSS history endpoints coherent, HUD separate, and measure the total
steady-state cost against ordinary AFW. The no-CS/forward path needs its own
observed boundary. Do not revive the disabled FinishAccumulating hook.

## v3 completed — compute observation recovered

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/MaterialBoundary-138364-2261006828`.
Both samples complete: sequences 2128/source eye 1 and 2279/source eye 0.
Each has 35 direct dispatches, 33 unique compute records, zero dropped records,
zero foreign/indirect/zero dispatches and no observer failure. Fourteen public
entries were learned versus the initial seven. This supports within-frame
entry variants as the missing-observation explanation, not universal coverage.

Observed order, checked against installed Data/Shaders source, read-only:

1. TerrainBlending/DepthBlend: main D24 plus terrain depth -> blended R32 and
   R16 depth plus main-depth copy. Screen-space shadows use the derived depth.
2. First higher-MRT consumer: SeparableSSSCS, t0=MRT0 irradiance, t1=blended R16,
   t2=MRT6 masks, t3=MRT3 albedo, t4=MRT2 normal/gloss. One dispatch observed;
   its debug label does not identify the BURLEY/HORIZONTAL compile definitions.
3. DeferredCompositeCS: t0=MRT4 specular, t1=MRT3 albedo, t2=MRT2 normals,
   t3=MRT6 masks, t4=blended R32, t5=MRT5 reflectance, t9=MRT7 masks2.
   u0=MRT0 color, u1=normal/TAA mask, u2=MRT1 motion. Environment/probe inputs
   also bound; SSGI's t10–13 absent in this sample.
4. The later PS `mrt0@0 mrt1@2` event observed in v2 follows these compute stages.

Eight MRTs: 5156x2578, formats 26,34,24,24,26,28,26,56. Do not hardcode pointers
or RT IDs. Persistent bound SRVs can be unused; binding is not execution proof.
Depth copies now precede SSS: 490/505 retained calls, zero invalid device depth,
about 91.78%/92.52% nonclear left/right. Audit and previews:
`build_clean_vs/afw_material_boundary_v3_audit/`. These are experimental retained
depth, not a native visibility oracle. v3 retained 581,304 draws with zero missing
clears and returned to ordinary AFW at 26 s. No GPU timing was requested, so no
new performance claim is made from this run.

Next: [native material/original-submit reference](AFW-material-oracle-20260907.md).
The boundary is now known, but its actual material values and matching camera
constants/native goals have not been saved. Do not repeat the binding-only test.
