# V54: selected-eye depth accumulator — September 20

V53 live handoff validation passed: 48 joined early-eye traces, six per eye per
phase, complete depth partitions and all 20 installed hashes matching. Gross
render timing was 9.773019 -> 6.845083 ms (29.9594%). V53 did not reduce depth.
See [V53 results](AFW-v53-live-results-20260920.md).

V54 adds a bounded depth reduction experiment to the fourth window. The first
three windows retain their existing native/scene, V45/scene and coverage
comparisons. The fourth uses the scene world policy in **all four phases**, with
depth stereo/single/single/stereo. It uses the reserved upcoming eye established
at player entry, before the compositor advances the current frame. It neither
changes camera indices nor clips already-rendered partner geometry.

## Native and shader boundaries

Only the depth accumulator at global RVA `34859d8`, pre phase with flags `21`,
may acquire a depth lease. The saved native code verifies this dispatch reaches
slot `2A`. The object-instanced helper `dbdf60` calls the native state update
before reading stereo and choosing either N or 2N instances. Input-layout dirty
bit `400` selects the corresponding instance-data step rate. V54 reuses the
scene state controller and its native nested-region, binding and compute guards.
It restores b7, stereo state and input layout before leaving the accumulator.

The actual bound VS/PS must reflect a **separate** Utility or DistantTree depth
contract, with matching family, and no GS. Utility permits a null PS; trees
require their alpha-tested PS. The exact registered main-depth resource must be
bound, with no color targets, a single-sample 2:1 packed D24S8 texture, writable
depth, LESS_EQUAL, and no stencil. Utility shared shadow-map/mask, local-map,
stencil and other permutations are excluded by preprocessing and runtime state.
Depth contracts cannot qualify the world controller. Grass owns b7 and remains
native. The small auxiliary depth pass remains native.

The shader overlay changes only Utility, DistantTree, and the named cbuffer
branches in Common/VR. Native inactive depth output remains pixel-identical in
offline fixtures. Tested excluded permutations, including existing Lighting,
Effect, Water and Sky, compile byte-for-byte identically. Shared shadows are not
authorized by the mere presence of a Utility technique.

Current installed settings have SSGI disabled, screen-space-shadow stereo sync
disabled, and VR stereo blend disabled. Deployment verifies those settings;
they are not changed. This is a fixed-configuration experiment. SSR edge
sampling, native depth culling, temporal effects, and visual behavior still need
live assessment before generalizing to other settings or production AFW.

## Measurement and failure handling

The fourth window omits V53's full per-draw metadata audit. It records qualified
draws, actual public D3D index counts multiplied by instance counts for each
family, native/mono draw kinds, scope restoration and early/world identity joins.
Forwarding guards prevent counting one D3D call twice. The report requires both
families, retained work, balanced eyes, a restored scope, and approximately half
the submitted index work per draw in the treatment. Counts are submitted work,
not unique vertex shader invocations after GPU cache reuse.

`tests/afw_depth_eye_report.py` uses the full existing untraced-comparison and
coarse-timer checks with an explicit matched-world policy. It joins early
lifecycles, depth receipts and GPU traces; missing, duplicated, reordered,
stale, leaking or inconsistent records invalidate the result. Old early-eye
reports deliberately do not certify this new treatment. Full depth audits in
the matched timing interval are rejected.

Depth and world GPU intervals are reported separately. Their timestamps include
qualification, state changes, markers and possible scheduling gaps. The full
player span includes waiting and must not be interpreted as removable GPU work.
The primary gross rendering comparison still excludes the depth treatment;
do not add cross-run percentages or call this net AFW performance/a ceiling.

Unexpected guards stop further reductions and invalidate the experiment. If
depth has already been reduced and world identity still matches, the diagnostic
keeps its partner blank even if later world reduction stops. Future frames are
native. A broken frame identity or corrupted active-eye draw has no certified
same-frame rerender recovery here; successful receipts and visual validation
are required before production integration. This does not weaken validation or
silently count failed frames as savings.

## Offline checks and deployment

- Input Release build passes; backend remains the validated V53 DLL.
- Hardware and WARP each pass 16,384 real installed-shader D24 pixel comparisons:
  static/null-PS Utility, alpha-tested holes, skinned Utility and three separate
  instanced trees, both eyes and native-inactive equivalence.
- 104 native/patched shader compilations pass on both devices, including
  byte-identical excluded variants and distinct reflected depth contracts.
- Hardware and WARP tests for each new family pass 9,216 per-eye fixture pixels,
  input-layout/constant/stereo restoration, subsequent native output, native
  timer ownership and early reservation checks. Fixed-world phase joins and
  target/null-PS rejection checks are included.
- All 127 Python tests pass. Synthetic integration adapted from V53 joins all
  48 traces and preserves its untraced comparisons; it is not V54 live evidence.
- Saved native depth/instance-order audit and frame-entry byte audit pass.

Artifact: `tests/artifacts/v54-depth-eye/`.
V53 rollback: `build_clean_vs/afw_backups/20260920-v54-depth-eye/`.
Ten destinations updated and all 24 tracked installed hashes verified: Input
DLL/INI in game and Vortex owner, and three shaders in both locations. Only
Utility and DistantTree cache directories were archived; the next launch
recompiles and caches those changed families. No repeated/fixed warm-up delay
was added. Compilation/discovery changes restart measurement using readiness
epochs. CS DLL, settings, backend and other shader caches remain as installed.

Input SHA256: `997527A0FC29886F0B85CD5A8FDD33E107BDFACBB9E50919D25208373816780B`.
AFW preparation/generation remain off; alternating partner blanking is part of
the experiment. **Live V54 validation is pending.** Load the same outdoor save,
let shader compilation finish, hold one position/view for about 90 seconds
after phase switching starts, watch geometry/trees/shadows, and exit normally.
Then freeze logs/settings/installed hashes and run the new depth report.
