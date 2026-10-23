# Compact GI temporal ownership and pass coupling

The next component of the single-eye pipeline is implemented and GPU-tested
offline. It is not connected to Skyrim's live Community Shaders feature graph.
No compact creation readiness gate was opened, no headset test is ready, and
no new performance saving was measured. V93 backend/V88 Input, the exact prior
INI and all 150 installed shader sources remain unchanged. Tools did not launch
Skyrim or access its ShaderCache.

## Two different history contracts

An alternating source eye needs its own shading history from sequence minus
two. AFW's partner reconstruction uses the other eye's completed color/depth
from sequence minus one. Those histories cannot share ownership or camera
receipts just because both are called previous-frame data.

The current CS GI producer advances global ping-pong indices and both previous
camera transforms every frame. The native motion target also describes only
one frame of camera and object motion. Separate per-eye textures alone would
leave those inputs paired with the wrong time interval.

## Implemented producer and pass

`OpenCompositeInput/src/AFWCompactTemporal.h` provides an owned GI history domain:

- Configuration requires an actual, explicitly tagged compact source SRV on
  the same device and creation generation. Its parent/view determines native
  full, half or quarter mip dimensions. Packed/independent, unknown, stale or
  cropped source views reject; arbitrary configured widths are not accepted.
- Each physical camera owns internal-resolution AO, accumulation and optional
  irradiance/chroma/specular ping-pong images. Geometry uses one image per
  camera: disocclusion reads it before the subsequent GI pass replaces it in
  the same immediate command stream. AO and other simultaneous read/write
  roles remain separate. History footprint is equivalent to the corresponding
  native packed history roles, rather than retaining two packed stereo banks.
- A frame loan supplies only the selected eye's sequence-minus-two image and
  camera snapshot. Camera transforms, position adjustment, projection-to-view
  coefficients and image ownership publish together after queued feature
  writes. No history texture copy or GPU readback is needed.
- Scene/save, effect or dynamic-resolution policy changes, sequence gaps,
  aborts and explicit resets invalidate history. Unsigned sequence wrap works.
  Generation and physical-eye parity errors reject. Abort cannot publish an
  unfinished image, and commit cannot occur while its history read scope is
  active.
- `HistoryScope` supplies history t3/t5..t9 and its exact pass-owned b7, then
  restores prior compute bindings. Native b1/b12 camera arrays are unchanged.
  Buffers/resources are allocated before frame work. Binding does not compile,
  reflect, hash, copy textures or synchronize the GPU with readback.

The caller must run disocclusion before replacing geometry, keep these internal
history roles out of full-resolution upsampling/sync scratch, unbind pass UAVs
before restoring SRVs, and commit only after all history writes are queued.
These are command-stream ownership rules, not an invented GPU completion fence.

## Shader behavior

The frozen overlay now has 14 files, extending the V126 eleven-file domain with
the radiance-disocclusion adaptation, its owned history include and the motion
helper default-camera adaptation.

Compact `radianceDisocc.cs.hlsl` reprojects static world positions through the
same eye's actual history view-projection. History geometry reconstructs with
that frame's inverse view, position adjustment and projection coefficients,
instead of the native previous-frame camera. Bilinear taps outside the image
reject rather than duplicating edge texels. World-position and normal agreement
reject disoccluded or incompatible history. Invalid/cold/first-person outputs
are initialized deterministically, and fresh scene radiance remains available.
The original accumulation limits and motion-dependent cap remain present.

The pass compares native one-frame motion with one-frame camera-only motion.
An object-motion residual above 0.75 native-eye pixels rejects temporal history
for that pixel; the subsequent GI pass supplies its fresh effect. This preserves
history for static world geometry under camera translation and rotation without
pretending native velocity is a two-frame animated-object velocity. The current
policy is conservative; it does not reconstruct animated object motion, prove
all cases where an object moved and then stopped, or establish live visual
quality. A material/reactive ownership path may still be needed for those cases.

The source audit found Water calling `MotionBlur::GetSSMotionVector` without
an explicit eye argument. Its default now selects the immutable physical eye
in compact mode. Native mode retains camera 0's original default and identical
bytecode. Current and previous model positions retain native one-frame meaning.

`AFWCompactShaderBank.h` permits the additional pass bindings only with an exact
explicit owner: b7 name, slot, size, every field offset/type/matrix order, and
the already supplied source-normal t2 that native optimization had removed.
Unlisted bindings, collisions, changed native active CB fields, malformed
owners or wrong registers reject. Ordinary material/camera variants still
use the original strict contract. Source-content fingerprints invalidate
cached variants when these adaptations change.

## Verification

Final evidence:
`tests/artifacts/v127-compact-temporal/20261002-121242-227216/verification.json`.
Reproduce by building `OCUAFWCompactTemporalTests` and the existing compact test
targets, then running `tests/verify_afw_compact_temporal.py`.

- Hardware and WARP each pass 290 GPU dispatches and 144 alternating temporal
  frames: AO and GI/specular at full, half and quarter odd grids. Synthetic
  plane scenes test camera translation, rotation and floating-origin changes;
  native motion with an object-motion residual; geometry/normal disocclusion;
  scene changes; cold and first-person pixels; offscreen/behind-camera history;
  invalid eye/generation controls and separate physical histories. The absent
  current camera's matrices deliberately differ from the selected camera.
- Actual native-format history resources are populated on the GPU and sampled
  through the owner. The shader bank selects prepared camera variants; scoped
  history bindings supply their inputs and restore prior caller state. Tests
  reject missing ABI owners, changed slots/matrix order, tampered leases,
  overlapping scopes, double commits, sequence gaps and aborted frames.
- Both selected-camera/default motion-helper outputs agree with explicit-eye
  velocity, including a previous model-position change. Native-mode temporal
  and helper bytecode matches the frozen original. Additional GI, half-rate and
  non-specular recipes pass compilation and explicit binding checks.
- Prior checks remain passing on the 14-file overlay: 120 feature dispatches,
  60 raster draws, 24 material/bank camera frames, ten material stage pairs,
  warm cache reuse, native full-eye allocation/view contracts and 24 finished
  pair presentation fixtures with no post shader invocations.
- Both devices report no D3D debug warnings. Baseline binaries/INI and all 150
  installed source files match before and after. Source snapshots, executable
  hashes, shader manifest and replay properties are recorded in the receipt.

This qualifies synthetic GPU ownership and pass coupling, not the live engine
pipeline. Core GI visual quality, TAA/upscaling/reflection and other temporal
consumers, full live shader coverage, cached engine camera/viewport state,
actual feature producers, independent targets/UI and finished-pair XR
integration remain to be coupled before a compact creation epoch is allowed.
V124's approximately 33.3% rendering-only command-interval result remains the
performance anchor, not a new GPU measurement or a final AFW savings cap.
