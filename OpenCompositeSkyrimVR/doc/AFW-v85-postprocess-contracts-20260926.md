# V85: identify the remaining post-processing contracts in one run

The user asked to prioritize larger rendering savings and minimize headset
tests. V84 proved the main geometry groups issue one instance in AFW, versus
two natively. It measured 11.0742 ms native versus 8.1025 ms AFW total GPU
intervals (2.9717 ms / 26.83% saved), with 0.78% native-phase drift. Its
remaining small full-resolution draw groups cost 0.8690 ms diagnostically,
but their unnamed shaders prevented safe attribution. Named lighting added
about 0.6850 ms, including required real-eye/native-player work. These budgets
are neither fully removable nor additive to their inclusive parent timings.

V85 addresses that attribution gap before changing another rendering policy.
It is an Input-only diagnostic change; backend V84 and all rendering shaders,
settings, caches, settling rules and ordinary timing markers stay unchanged.
It does not claim another speedup. V80/V82/V83 stay offline.

## New evidence

- Enable the existing VS/PS bytecode fingerprint/length tags during runtime
  profiling, including disk-cache shader creation. FNV is a search aid, not
  proof sufficient to replace bytecode. An offline helper preserves matching
  cache bytecode with SHA256; zero identities remain explicitly unknown.
- Reflect declared PS texture/sampler slots once at shader creation. Sampled
  draws inventory declared, currently bound inputs rather than stale unused
  material bindings. Failed/missing reflection conservatively inventories all
  bindings; unsupported PS writes are explicitly counted.
- Direct draws with 1-6 elements per instance get actual viewport/scissor
  arrays, raster/depth/blend descriptors, blend factors, sampler descriptors,
  every RTV and the DSV with view formats/ranges. Their resources join the
  existing copy/compute ledger by lifetime-specific IDs. This is a candidate
  filter, not a claim that these primitives fill the viewport.
- Attach the existing image-space method label when scoped; unhooked methods
  remain `unscoped` and can still be identified through shader fingerprints.
- Preserve ordered small-draw, compute and transfer events on the existing
  excluded diagnostic frames. Frame identity comes from the validated world
  sequence/eye, never a guessed future eye. Ordinal gaps include other draw
  and detail markers. Full draw timings and counts still use the V84 keys;
  do not allocate the whole key's GPU cost to every context variant.

This is not whole-frame liveness analysis. VS/GS resource inputs, constant
values, PS UAVs, clear-resource identities, unobserved transfer APIs and
deferred-list contents are outside this addition. Compute bindings remain a
per-shader union observed before accepted substitutions. A declared/bound
slot is a potential dependency, not proof every invocation accesses it.

## Bounds and validation

The new catalog holds 1024 states, 128 diagnostic frames and 32768 events in
static storage. No per-draw heap allocation, reflection, readback, GPU command
or log IO is added. Metadata getters run before the draw timestamp, inside
the excluded enclosing diagnostic interval. Unknowns/overflow invalidate
the corresponding evidence; every original operation continues unchanged.
The ordinary-frame draw callback remains null. Emission happens after the
comparison completes. Shader reflection occurs only at object creation.

Hardware and WARP debug-device tests pass 101 draw checks each: all six draw
APIs remain pixel-identical; nested forwarding counts once; ordinary and
foreign/deferred contexts are excluded. New checks distinguish input mips,
MRT1, viewport, sampler and method changes; verify high slot 127/15 reflection,
ignore unused stale bindings, check frame/event order and exercise bounded
state overflow. Native-hand integration passes 1584 checks on each device.
117 Python report tests pass, including the new report's identity, ordering,
resource, count and overflow rejection tests. Existing six V84 reports must
reproduce exactly before deployment. No headset validation is claimed yet.

## Next run and analysis

One normal outdoor native/AFW/AFW/native comparison, headset worn and view
reasonably steady for about 90 seconds, no menu or reload during comparison,
then exit. Both eyes remain visible; occasional diagnostic hitches are
excluded from ordinary averages. Do not clear caches.

Capture with `tests/capture_afw_run.py tests/artifacts/v85-postprocess-contracts
native-afw`. Run the six existing reports plus `afw_post_draw_report.py`.
Require complete zero-failure catalogs, exact ordered compute/transfer counts,
per-state draw conservation and matching diagnostic frame identities.
Run `match_afw_graphics_cache.py` against the captured post report and installed
`Data/ShaderCache`; optionally scan `Data/Skyrim_VR - Main.bsa` for unmatched
native DXBC. It only reads those inputs and writes a new evidence directory.

Rank each draw key once, attach its context variants, map matched shaders to
source, and use the source/consumer contracts to select a connected reduction.
Preserve native hands/UI, temporal history, sky motion/normals, cubemap input
and filter support. No arbitrary half-width dispatch, bloom disable or menu
AFW disable is authorized as a solution. Additional shader identity alone
does not establish that partner-eye output is unused.
