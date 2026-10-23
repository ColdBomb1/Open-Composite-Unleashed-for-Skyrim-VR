# V71: less depth and UI bandwidth

V71 includes the pending V70 identity-copy and omitted-camera-field changes,
then removes two further sources of redundant GPU work. V70 was not live tested;
this combined build supersedes its unconsumed comparison request.

Normal AFW depth extraction now processes the submitted eye's rectangle instead
of processing the entire stereo texture twice. Each submission still reads the
current game depth. No cross-submit or cross-frame depth reuse is assumed.
Camera motion, player-mask resolution, native-hand visibility and cache copies
consume that same rectangle. The optimization requires matching motion/depth
grids and an even stereo width. Full-frame diagnostics, experimental ASW and
other extraction callers keep full extraction. Constant-buffer ranges and compute
state are restored; workgroup padding cannot cross the eye boundary.

UI composition uses an in-place typed UNORM UAV load/store on independently
owned output textures when the device supports this exact format. It evaluates
the same `ui + world * ui.a` expression, removing two full-eye scratch copies.
Devices without support, or outputs without UAV binding, keep scratch composition.
World history remains separate. Current native per-eye UI, depth and hands remain
present. No rendering features or quality fixes are disabled.

All seven reconstruction shader entries are unchanged from V70/V69. The new
depth helper uses the existing source-keyed compositor shader disk cache. The
optional UI kernel initializes with the existing UI composer. No game shader
cache is reset and no fixed startup wait is added.

## Validation

- Hardware and WARP: 13,293,422 UI pixels match the previous compute path
  exactly, including nonopaque alpha, saturation, distinct eyes and odd dimensions.
  The native blend comparison, menu-boundary/state/invalidation tests also pass.
- Hardware and WARP: 86,405,163 depth checks cover actual R24 depth-stencil SRVs
  and R32 depth, both eyes, full extraction, changed depth between submissions,
  5156x2578 stereo images, padding, invalid bounds, restored state and actual GPU
  invocation counts. Exact extraction comparisons are bit-for-bit; changed-source
  checks allow the depth format's quantization.
- Both GPU implementations: 451 timer/ABBA checks, including rejection of native
  controls containing AFW depth extraction. No D3D warnings in these fixtures.
- 40 targeted Python tests pass. The updated comparison parser accepts V71's
  additional `depth_extract` stage and still reproduces the frozen V69 report.
- Release backend builds; seven reconstruction shaders reused, zero compiled.

Standalone hardware microbenchmarks use 24 samples per mode in ABBA order,
eight calls per sample, at 2578x2578 per eye. UI pair median: 0.612320 to
0.244458 ms; two depth submissions: 0.280294 to 0.165652 ms. These isolated
fixture measurements include different cache/clock/CPU conditions than Skyrim.
They are not an in-game saving or a prediction to add to V69's timings.

## Rendering savings remain under investigation

V59's blank-partner experiment saved 3.3199 ms before reconstruction; V69's
complete AFW path saved 2.0031 ms in its rendering interval. Different runs do
not isolate a regression. Restoring DeferredComposite, Burley and shadow
raymarch for native player materials is one known difference. Earlier per-pass
diagnostics measured roughly 0.44 ms combined for their second-eye work, not the
entire 1.32 ms gap. Native depth/material/coverage retention and UI snapshots also
run before submission in full AFW. Do not attribute the whole gap to lighting.

An empty-material DeferredComposite fast path was investigated but not installed:
SSGI is disabled in the saved configuration and the existing shader already
branches around reflections with zero reflectance. That shortcut would not
recover the intended lighting saving. Player lighting reductions still need
validated ownership at their earlier boundaries, preserving neighbor reads.

## Next live comparison

Load the usual outdoor save, keep the same reasonably still viewpoint for about
90 seconds without menus or reloads, then briefly check menus, moving NPCs,
strafing and turning. Exit normally. Both eyes stay visible throughout; the
automatic native / AFW / AFW / native comparison restores AFW on completion.

Inspect V71 UI `direct=1 scratchCopies=0` and depth `regional=1` receipts for
both eyes. Each accepted AFW frame needs current_copy=1, history_kernel=1,
camera_motion=1, cache_textures=2, depth_extract=2 and the existing complete
AFW pipeline. Native samples require zero AFW work. Report native render and
total times, AFW render and total times, generation/preparation cost, and net
savings. Only the live run establishes the net improvement.

Artifact: `tests/artifacts/v71-preparation-bandwidth/`.
Marker bytes: `V71 native-afw-abba\n` in `NativePerformanceCompare.request`.
