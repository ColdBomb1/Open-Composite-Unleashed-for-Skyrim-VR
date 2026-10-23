# Compact camera shader bank and direct presentation

Implemented two more components of the whole-pipeline single-eye path. They are
**offline components, not connected to live rendering**. No new game candidate
or headset test is ready, and no performance saving was measured here.

The normal V93 backend/V88 Input and exact prior INI remain installed. All 150
installed shader sources match their frozen V125 copies. No installed shader
cache was changed, and Skyrim was not launched by tools.

## Shader selection and persistent cache

`OpenCompositeInput/src/AFWCompactShaderBank.h` separates compact image storage
from physical camera selection. Every permitted native shader object maps to
two precompiled compact variants, for physical eye 0 and 1. A frame latches the
camera using its allocation generation and alternating sequence. No new
constant-buffer register is claimed; the native VR arrays remain intact.

This avoids an observed Community Shaders cache boundary: the inspected source
looks up graphics shader objects by descriptor, and its compilation claim key
contains local shader defines without the global defines appended at actual
compilation. Merely switching a global `AFW_COMPACT_EYE` macro would not create
a coherent pair of in-memory material variants. This implementation does not
modify Community Shaders or assume its installed binary matches that source.

The new cache uses SHA-256 identities for native DXBC, effective frozen include
contents, compiler DLL contents, complete macro/settings recipe, entry/profile,
flags, domain revision, stage and physical eye. Macro order is canonical;
duplicates and caller-supplied eye overrides reject. Blob lengths/checksums are
validated, writes use an atomic rename, and Windows long paths are supported.
A content change invalidates the entry even with an unchanged file timestamp.
There is no time-based readiness delay. A miss must be resolved before entering
a compact epoch, rather than compiling inside a frame.

Creation observations tag the actual COM object with its input DXBC identity.
The bank retains references so recycled object addresses cannot match an old
shader. It checks stage, device, constant-buffer field offsets/types (including
structure members), and resource bindings before accepting both variants.
Permitted compact shaders are explicit. Missing coverage rejects epoch startup;
an unknown shader requested during a compact frame invalidates the epoch and
returns no shader. The caller must abort that frame and recreate a coherent
native allocation epoch if it cannot recover qualification. Returning a native
packed shader against a compact target is not a fallback.

The bank is not a complete live shader catalog or hook. Successful GPU fixture
qualification does not set `shaderVariantsComplete` for the game. Independent
targets have a separate explicit native domain and keep their original shader.

## Direct finished-image presentation

`AFWCompactPresentation.h` owns both finished images before either physical eye
is copied/released. The source completion boundary is Skyrim post plus its
per-eye UI; the partner completion boundary is AFW world/player reconstruction
plus the partner's per-eye UI. The future live producer must witness these
boundaries; the GPU tests supply synthetic completed-image receipts.

The pair validates current physical camera identity, generation, scene epoch,
sequence, display time, native reference grid and FOV. Compact textures cover
the full native per-eye grid. No packed canvas or inward crop relocation is
involved. It supports separate single-slice XR destinations or two slices of
an array, enforces ordered left/right copy and release, and rejects destination
reuse that would overwrite the first eye. Replacing an incomplete pair after
a copy rejects. The only GPU operation is an encoded-byte subresource copy;
sRGB declarations do not invoke a sampled color conversion. HDR/resize/filter
paths reject, preserving the completed image boundary.

This is a separate component from the V115 partner-only canvas path. Actual
OpenXR acquire/wait/release and compositor bypass routing are not wired to it
yet. It requires original runtime grid/FOV references supplied by the live
owner; it does not infer them from the smaller texture it is asked to submit.

## Verification

Evidence: `tests/artifacts/v125-single-eye-domain/compact-boundaries-20261002-095322-291256/verification.json`.
Source snapshots and executable/cache hashes are included. The reproducible
entry point is `tests/verify_afw_compact_boundaries.py` after building
`OCUAFWCompactDomainTests` and `OCUAFWCompactPresentationTests`.

- Hardware fresh-cache, hardware repeat and WARP: 12 GPU camera-selection
  frames each, including sequence wrap. Both physical cameras write full-image
  UVs and use the expected selected projection.
- Ten installed material stage pairs: Lighting, skinned Lighting, skinned
  Effect, Water and cloud Sky VS/PS. All pass native CB/resource compatibility.
  These are representative permutations, not complete shader coverage.
- Fresh cache compiles 22 camera variants (20 material and two helper variants).
  Warm executions compile zero camera variants except one deliberately corrupted
  helper entry per execution. Only that entry is repaired. Native reference and
  coordinate-comparison shaders are deliberately recompiled by the test harness;
  those are not runtime cache misses.
- Existing coordinate, native-bytecode equivalence and actual ISFullScreenVR
  pixel tests still pass: 24 helper cases per execution, preserved 1392-byte
  PerFrame and 48-byte VRValues layouts.
- Hardware and WARP: 12 presentation pairs each across odd/non-square grids,
  either physical source, separate XR-like textures and array destinations.
  Both images are byte-exact, source textures remain unchanged, and bound
  shader/CB/viewport state is preserved. GPU pipeline statistics report zero
  shader invocations during completed-pair presentation. These are D3D fixture
  destinations, not observations of an actual XR runtime.
- Both devices produce no D3D debug warnings. Baseline binaries/INI and all 150
  installed shader sources are verified before and after the suite.

Next coupling work remains: complete shader permutations/native fallback
coverage, camera and viewport/scissor state, feature allocation/dispatch,
cross-eye source ownership, temporal history per physical eye, independent
targets and UI, and compositor integration. The V125 creation readiness gate
remains closed until these domains qualify together. No further read-only
allocation headset run is needed.

The earlier V124 ~33.3% rendering-only interval reduction remains the current
performance anchor; these components establish no new savings or final AFW GPU
cost. Later live comparisons must retain the same native physical grid/FOV.
