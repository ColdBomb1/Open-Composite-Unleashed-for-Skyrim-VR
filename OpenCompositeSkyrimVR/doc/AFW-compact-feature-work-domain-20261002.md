# Compact feature image ownership and actual-view work sizing

The next components of the single-eye pipeline are implemented and verified
offline. They are not deployed or connected to Skyrim's live cached render
state. No headset test is ready, and no new performance saving was measured.

Normal V93 backend/V88 Input and the exact previous INI remain installed.
All 150 installed shader sources are unchanged. No installed shader cache was
modified, and tools did not launch Skyrim.

## Current-image ownership

`tests/prepare_afw_compact_domain.py` now stages eleven overlay files in a fresh
workspace tree. Existing verification trees cannot be overwritten. Native mode
keeps the original behavior; only `AFW_COMPACT_EYE=0/1` selects the new storage
and camera semantics. Native two-camera constant-buffer arrays remain intact.

- `Common/VR.hlsli` distinguishes physical camera availability from current
  image ownership. Only the selected camera owns current scene pixels. An
  offscreen ray stays offscreen, requests for absent partner image data fail,
  and stereo exchange returns invalid with zero blend weight. Pure camera
  projection math remains available for reconstruction.
- GI pixel/UV clamps and depth/radiance prefilters use the full compact width
  at image origin zero for either physical camera. Effect half/quarter
  resolution remains separate from stereo image packing. Their compact bounds
  and reciprocals follow integer mip sizes, avoiding fractional half/quarter
  bounds on odd native eye grids.
- GI's view-space blur keeps its local samples; offscreen samples cannot be
  fetched from the unrendered partner. SSR retains its source-image raymarch
  and fades against its actual source bounds.
- GI/AO and final-color stereo exchange preserve their source result.
  Screen-space shadows retain the local bilateral filter that runs before
  stereo exchange. Foveation coordinates use the full compact image rather
  than subtracting a packed half-image offset for physical camera 1.
- Deferred composite and Burley diffusion omit the old packed-eye dispatch
  wrappers in compact mode. Those wrappers otherwise halve the width of an
  already compact image or write a nonexistent partner strip. Their original
  pixel programs remain present; native-mode wrappers remain unchanged.

These are source-domain adaptations, not a switch that disables GI, shadows,
reflection raymarching or diffusion. Core GI/SSR/diffusion visual quality and
temporal history still require live qualification. An absent partner exchange
does not supply new scene visibility; AFW reconstruction is a later boundary.

## Raster and compute work domain

`OpenCompositeInput/src/AFWCompactWorkDomain.h` uses explicit resource provenance
and creation generation. Texture identity is stored on the actual D3D resource;
an unknown, retagged, stale or independently owned target cannot silently become
a compact scene output.

Raster plans derive the viewport and scissor from actual RTV descriptors and
their parent texture/mip. Physical camera 1 starts at image X=0. Simultaneous
outputs must have matching dimensions. A scope restores the previous D3D
viewport/scissor state, but this alone does not synchronize Skyrim's CPU-side
cached state; that integration remains required.

Compute kernels are prepared from the exact compact DXBC before frame work.
They retain its SHA-256 identity, reflected group dimensions and explicit
per-thread pixel coverage. The live-sized planning operation performs no
shader compilation, hashing or reflection. It obtains actual UAV mip dimensions
and computes ceiling-divided group counts. GI prefilters use 8x8 threads with
2x2 coverage, while normal pixel passes use 1x1 coverage. Blindly halving old
dispatch counts or using numthreads alone is insufficient.

The future live owner must connect prepared kernel identities to the selected
shader bank entry and supply each feature's output/constant-buffer recipe.
Array/MSAA/3D work domains and unrelated independent passes are not covered by
this compact 2D planner. No global creation readiness bit was opened.

## Verification

Final evidence:
`tests/artifacts/v126-compact-features/20261002-104704-217739/verification.json`.
The receipt includes source snapshots, executable hashes, all overlay hashes,
baseline verification and device output. Reproduce by building
`OCUAFWCompactFeatureTests`, then running `tests/verify_afw_compact_features.py`.

- Hardware and WARP each compile 21 representative feature permutations with
  both physical-camera variants. Native-mode bytecode is identical to the
  frozen installed source compiled with the same recipe. Reflected native
  constant-buffer/resource ABI compatibility passes.
- 120 GPU dispatches total: actual depth/radiance prefilters across five odd
  mip sizes; min/max/average depth modes; GI/AO/chroma source preservation;
  full/half-resolution and center-dispatch paths; local shadow filtering;
  color source preservation; Burley non-skin write-through with a nonzero
  stale legacy eye-control buffer; explicit absent-partner rejection and
  integer mip bounds/reciprocals at full, half and quarter resolution.
- 60 raster draws and 60 corresponding compute coverage cases within those
  totals use actual mip views of 97x53, 53x97 and 128x64 resources. Both
  physical cameras cover the full image, and viewport/scissor state restores.
  Invalid parity/generation, unknown/independent images, mixed MRT dimensions,
  non-compute bytecode and deferred-context raster scopes reject.
- Existing shader bank/material/final-post fixtures also pass against the new
  overlay: ten material stage pairs, 48 coordinate cases and 24 GPU camera
  frames. Warm WARP loads compile no new camera variants, apart from the
  deliberately corrupted fixture entry. Native VR layout remains unchanged.
- Both devices report no D3D debug warnings. Baseline DLLs/INI and all 150
  installed source files match before and after the batch.

Remaining coupling work: complete live shader catalog and native coverage,
engine camera/viewport cached state, actual feature allocation/dispatch/CB
producers, temporal history per physical camera, independent targets and UI,
and the direct finished-pair compositor path. The seven creation-epoch
readiness domains must qualify together. No repeated allocation-mapping run
is needed. The V124 approximately 33.3% rendering-only command-interval saving
remains the existing performance anchor, not final AFW GPU cost or a savings cap.
