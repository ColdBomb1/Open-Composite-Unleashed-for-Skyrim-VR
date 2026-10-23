# V55: vegetation world rendering - September 20, 2026

V54's existing world policy saved 30.6383% gross render time (9.801572 ->
6.798538 ms). Its separate depth reduction did not improve performance:
Utility depth submissions grew enough to cancel the per-draw saving. All 48
lifecycle/GPU traces and 24 installed hashes passed, but the optimization was
rejected. See [V54 results](AFW-v54-live-results-20260920.md).

## Consumer evidence and decision

The four auxiliary depth/occlusion shader fingerprints from V53 match DXBC
extracted from the installed Skyrim_VR - Main.bsa. The native depth-copy shader
conservatively downsamples the packed depth via the maximum of 16 samples.
The occlusion VS selects an eye from the instance parity and the object from
instance/2. Its early-depth PS writes visible=1 into that object's UAV slot.
Both eyes therefore contribute to visibility. A cleared partner cannot provide
occlusion, consistent with V54's phase-aligned draw increase and delayed return
to normal after restoring stereo depth. Merely changing the occlusion VS to one
eye is not a validated fix for alternating views and delayed visibility results.

V55 preserves the native stereo depth producer, auxiliary depth copy and
occlusion test. It instead reduces grass and distant-tree **world color** work,
using the existing scene controller to change native stereo expansion before
the engine chooses its instance count and input-layout step rate. This extends
real geometry elimination, without claiming all remaining work can be halved.

## Boundaries and implementation

A separate reflected contract identifies RunGrass (32) and DistantTree world
(64). Both actual bound VS/PS must match, no GS may be bound, color target 0 must
exist, and the exact registered main depth must be active. Only the world scene
accumulator can acquire this lease. Depth contracts and legacy helper contracts
remain separate. Grass TRUE_PBR is excluded: the installed native source's PS
does not compile that test permutation (missing PBR::SurfaceProperties). A
WATER_LIGHTING fixture also fails in the unchanged native source because its
include is absent; it is not claimed as validated. Supported full-feature
fixtures omit these invalid native permutations.

The new control uses b9, leaving grass's native b7/b8 fade data intact. SceneEye
now restores the preceding slot before switching between b7 and b9. It preserves
newer external bindings, verifies the native stereo cache, repairs bindings after
native refresh, and releases for compute, native nested regions and scope exit.
Shader creation/discovery contributes to readiness epochs. There is no new
fixed startup delay. Shader-cache regeneration happens only for changed families.

Actual public indexed/instanced draw arguments supply per-family total index
work. Forwarding guards avoid duplicate receipts. The scene state flush ensures
bounded public draw-entry discovery for the qualified vegetation pair. Missing
coverage, mismatched state or failed discovery invalidates the run.

## Batched measurements

Four windows, each four 256-frame phases:

1. Native stereo / enhanced scene / enhanced scene / native stereo: gross total.
2. V45 helpers / enhanced scene / enhanced scene / V45 helpers: scene improvement.
3. Native / enhanced scene / enhanced scene / native: state/coverage diagnostics.
4. Existing scene in all phases; vegetation stereo / single / single / stereo:
   matched incremental vegetation cost, with native stereo depth throughout.

The fourth window retains exclusive player-boundary GPU timer ownership and
six samples per eye per phase. Frame policy and treatment are explicit in
`afw_frame_scope_report.py` and `afw_vegetation_eye_report.py`. The latter requires
balanced family coverage, matching sequence/token/eye/attempt, valid state,
roughly stable draw counts, and approximately half TOTAL submitted index work.
It does not normalize away the V54 visibility feedback. The existing depth
report now exposes draw-count and total-work ratios separately from per-draw
ratios, plus totalSubmittedWorkReduced.

AFW preparation/generation remain off. The partner is intentionally blank in
candidate phases. The primary result is gross rendering savings; sparse GPU
stage intervals include instrumentation and scheduling gaps. No theoretical
ceiling, net production AFW gain or visual correctness is certified offline.

## Validation and deployment

- Input Release build succeeds; backend remains V53.
- Hardware and WARP each pass 1,440 components from actual installed vegetation
  VS output: both eyes, three distinct objects, native-inactive equivalence,
  positions, world/previous-world fields, wind and fade. Fixtures verify that
  changing wind/fade changes native output. This is vertex output, not full PS
  image validation.
- Each device passes 68 native/patched shader compilations. New VS/PS reflect b9;
  tested depth/shadow/legacy shader bytecode remains identical. Included features:
  grass lighting/collision, screen-space shadows, clustered lights, terrain/cloud
  shadows, skylighting and dynamic cubemaps/IBL.
- b7/b9 switch, external binding repair, retained arm, compute and exit restore
  tests pass. Existing scene tests pass 9,216 pixels and 549 binding checks per
  device, including native nested-region restoration.
- All 135 Python tests pass; full frozen-log integration with synthetic vegetation
  receipts joins all 48 GPU frames. Synthetic times are explicitly not V55 data.
- Ten destinations updated, 16 unchanged hashes verified (26 total), including
  game and Vortex owners. Only RunGrass and DistantTree caches archived.

Artifact: `tests/artifacts/v55-depth-culling/` (also contains native consumer audit).
Rollback: `build_clean_vs/afw_backups/20260920-v55-vegetation-eye/`.
Input SHA256: `078B82BDD552FFE5DCE0C8DDB75485B370E740DFCB46E1A71E108104AF601027`.
Settings, CS DLL, backend, resolution, and other shader caches are preserved.

**Live validation pending.** Let changed shaders finish compiling, load the
same outdoor save, hold one position/view for about 90 seconds after switching
starts, watch for missing/flickering grass or trees, and exit normally. The
90 seconds is test coverage duration, not a renderer warm-up gate. Freeze logs
and installed hashes before changes; run `afw_vegetation_eye_report.py` against
OpenCompositeInput.log and OCUnleashedSKSE.log. Do not use the V54 depth report to
certify V55's different fourth-window treatment.
