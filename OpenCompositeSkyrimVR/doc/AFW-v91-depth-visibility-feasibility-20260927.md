# V91 offline depth/visibility feasibility

Keep V90 installed. V91 adds two standalone experiments and analysis tools;
it does not change production shaders, rendering policy, DLLs or settings.
No headset test is requested. The direct depth-reuse prototype is not ready
for production, and neither experiment demonstrates a large new saving.

## Actual visibility boundary

The V90 draw inventory still contains the exact native occlusion shaders
previously extracted from `Skyrim_VR - Main.bsa`. The installed archive's
SHA256 remains `ef23dcbd511c9ada7f21a964cc2bbc73f84a899db015eebaa9d245dafdbc84ca`.
V90 shader identities 37/38 match the 2,044-byte VS and 316-byte PS. Draw 27
uses those shaders against a 1289x644 D24S8 depth target, without color targets.
Draw 26 uses the matching 768-byte depth-copy PS (identity 35).

The native VS maps stereo instances to object `instance/2` and eye `instance%2`.
The early-depth PS writes visible=1 into that object's UAV slot when either eye
passes. The depth-copy shader takes the maximum of sixteen sampled depths.
Thus unknown depth filled with far/clear values opens visibility; substituting
an incorrectly near depth risks rejecting visible geometry. Merely switching
the occlusion test to one eye does not establish correct delayed visibility
for alternating eyes or partner-eye native hands.

On V90 queued diagnostic frames, the occlusion draw averages 0.116608 ms and
the depth-copy draw 0.032384 ms. These costs are already contained in larger
render intervals and must not be added to them. The previous V54 omission
experiment expanded Utility draws and did not save depth time.

## A concrete replacement-depth prototype

`tests/AFWMonoDepthReplay.cpp` and `tests/fixtures/mono-depth/reproject.hlsl`
produce current partner-eye depth from the rendered eye's depth and optional
previous same-eye depth. The GPU sees no native target depth, color or mask.
Native target depth/mask are read afterward by the Python scorer only.

The producer uses the existing captured stereo calibration and source masks,
nearest-depth atomics, and infinity-ray handling for clear-depth sky. History
is projected with the inverse captured camera transform and may only fill
unknown pixels; it cannot overwrite current projected depth. It excludes
historical player pixels. No current target depth exists to validate history
or moving objects in this proposed replacement.

Eight full-resolution 2578x2578 V64/V66 snapshots cover both eyes, turning and
locomotion. Current-eye depth alone leaves **23.90-28.16%** of the target world
pixels unknown. This includes nonoverlapping view coverage, disocclusions,
excluded player pixels and point-projection gaps; it is not a count of pixels
that require expensive pixel shading.

| Captures | Unknown after history | Too-near depth | Too-far depth |
| --- | ---: | ---: | ---: |
| V64 turning, 4 samples | 2.09-5.12% | 0.47-1.14% | 0.25-0.63% |
| V66 locomotion, 4 samples | 0.004-1.50% | 0.45-0.67% | 0.21-0.35% |

Percentages exclude native target hand pixels. Near/far scoring uses the raw
depth equivalent of approximately 1% relative view depth plus two float ulps;
even errors smaller than this threshold are not certified safe for culling.
The errors are not confined to the excluded 26-pixel history border. The
reports also retain interior-only scores and a conservative 4x4 depth proxy;
the proxy is not the actual captured low-resolution visibility buffer.

These snapshots contain later scene depth, not original prepass inputs or the
engine's delayed visibility results. They provide a feasibility counterexample
to this direct substitution, not validation of a complete mono-depth renderer.
They do not rule out other depth/visibility architectures.

## Cost and correctness limits

Release hardware GPU timing uses 24 observations per variant per capture in
ABBA order, retaining raw observations. The measured interval includes clears,
constant updates and producer dispatches:

- Current-eye depth projection: 0.0625-0.0656 ms median.
- Current projection plus history gap fill: 0.1080-0.1108 ms median.

The timing helper calls these `baseline` and `optimized`; here they mean
current-only and current-plus-history. **Neither is native game rendering.**
These times also omit combining the two outputs into a consumable depth
surface, copying/writing D24S8, repairing uncertain surfaces, native hand
occlusion, visibility integration and resource/state restoration.

Half of V90's roughly 0.6 ms shared depth interval is only an optimistic
0.3 ms opportunity, not measured removable work. This producer would consume
about 0.11 ms before the missing correctness and integration work. It is not
currently a strong candidate for a large net performance improvement.

Hardware and WARP each pass the synthetic identity, exclusion, invalid-depth,
sky and gap-only-history checks and replay all eight captures with no D3D
debug warnings. Each four-capture debug run passes 6,909 checks. Four Python
scoring tests pass. Hardware and WARP outputs are **not bit-identical**: 11,012
coverage differences occur across the sixteen compared output planes, with
depth discontinuities magnifying subpixel rounding differences. Both devices'
scoring reports and their comparison are retained. These tests validate the
experimental implementation, not native image or object-visibility equivalence.

## CPU state-query alternative

Existing live SceneEye receipts contain approximately 1,300-2,000 state flushes
per sampled frame. A second standalone fixture benchmarks the actual production
shader-family metadata readers, bound-shader queries and main-depth identity
queries. It retains real D3D objects while caching immutable metadata/resource
associations; it does not omit querying the current bound objects.

| 2,000 query pairs | Original CPU time | Cached CPU time | Difference |
| --- | ---: | ---: | ---: |
| Unchanged bindings, optimistic case | 0.1461 ms | 0.0674 ms | 0.0787 ms |
| Bindings change every eight calls | 0.1522 ms | 0.0907 ms | 0.0615 ms |

This is CPU time in a fixture, not GPU time or an in-game speedup. Actual cache
hit rates, threading, invalidation and driver contention are not established.
It measures a small component of the state controller, not the entire original
engine/Community Shaders flush. It does not explain the full native/AFW CPU
rendering difference. Keep it offline rather than spending a headset run on it
alone or weakening current qualification checks.

## Decision and evidence

Retain stereo depth and the accepted V90 reconstruction. Do not enable old
depth suppression, substitute guessed depth, disable effects, or deploy the
experimental caches. No new performance improvement is claimed.

The next larger opportunity needs a coordinated color-resource or shading
reuse design, with native hands and all downstream readers accounted for.
V89's sparse late-color experiment already showed that copying full inputs
can consume more than its shading savings; any new design must budget the
whole producer/consumer chain before another live test. Depth reuse may be
revisited if a low-cost correctness repair is established.

Evidence: `tests/artifacts/v91-mono-depth-feasibility/`, including source/tool
snapshots, hardware/WARP reports, raw GPU and CPU samples, installed-state
verification and a hashed manifest. The prior V90 native/AFW comparison remains
9.878475/8.355465 ms in that session; this offline work does not change it.
