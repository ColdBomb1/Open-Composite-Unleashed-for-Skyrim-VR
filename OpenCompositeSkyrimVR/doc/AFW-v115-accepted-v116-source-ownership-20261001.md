# V115 displayed quality acceptance and V116 source-copy ownership

V115 completed 1,536 reconstructed stereo pairs and passed the user's active
quality check: "No flashing or new visual problems." Both physical source eyes
alternated, both XR images were released each pair, and one menu reset produced
523 accepted post-reset pairs. The run, original logs, deployment hashes and
acceptance are in `tests/artifacts/v115-finished-presentation/run-20261001-042034`.
The V93/V88 baseline and exact prior INI were restored at 04:20:35 after exit.

The new path now displays the completed partner after Skyrim's original source
postprocessing and bypasses further partner compositor filters. It still runs
unused upstream partner postprocessing and retains unsupported native work.
The diagnostic native-menu/reset path is also not the final AFW menu solution.
This quality pass does not establish whole-frame performance improvement.

## Copy change implemented in working source

The final UI boundary previously copied both packed world halves and both UI
halves. Finished presentation uses the selected world half for history and
reconstruction, and the opposite UI half for the generated eye. The physical
source is submitted unchanged from Skyrim's original final image, so it needs
neither the unused world half nor a cached copy of its own UI.

`AFWUILayer::Layers::Before` now accepts an optional physical source eye.
Its default value retains the old complete stereo capture. Selected mode copies
only the source world rectangle and partner UI rectangle into their existing
packed locations. The consumer validates exact sequence/eye ownership before
reconstruction. The unused halves remain stale and confer no read permission.
Shared world snapshots reject partial capture; their existing full-image
contract is preserved. Original draw, game inputs, shader/raster bindings and
the actual stereo UI producer are unchanged. Depth-stencil copies are unchanged.

Hardware and WARP tests call the actual collector with its native boundary
contract. Four alternating selected captures carry different prior-frame
values in unused halves, proving exact copied pixels and no unintended writes.
They also check unchanged game inputs/bindings, continued producer qualification,
stale/wrong-eye rejection, full capture after partial capture and rejection of
partial shared snapshots. Existing depth and completed XR presentation tests
still pass, with no D3D warnings. The backend builds successfully.

## Isolated copy measurement

Eight hardware phases use ABBA ordering, with 16 warmup copy pairs and 32 timed
pairs per phase at V115's packed 7,188 x 2,683 grid. Allocation/setup is outside
the timestamp interval. Two complete copies average 0.458174 ms; the selected
rectangles average 0.209344 ms. Traffic decreases by 77,141,616 bytes per frame.

This is a standalone copy benchmark with uninitialized test textures. It
measures these copy commands, excludes all game rendering/reconstruction and
cannot establish a net frame saving. Results may differ for live game textures,
GPU contention and cache state. No new headset run is requested for this small
cleanup. Bundle it with the next substantial pipeline change.

The new source, compiled backend, tests and final proof logs are frozen in
`tests/artifacts/v116-source-ownership/checkpoint`. The validation manifest is
under `local-validation`. This working build is not installed or deployment
ready; the previous V115 preparation/deployment manifests do not authorize
the new hashes.

## Remaining structural work

Removing partner color consumers enables broader postprocessing reduction.
The next boundary to resolve is the whole late chain: volumetric composition,
fog, refraction, luminance/adaptation, bloom, tone mapping and FullScreenVR.
Shared reductions and filter sampling must use valid selected-eye inputs.
Clipping each output half independently is insufficient: FullScreenVR's current
sampling scale can cross tone-map halves, and luminance reads precede tone
mapping. A fixed startup delay, last-frame scale or configuration setting alone
cannot establish the current sampling footprint.

The V85 recovered inventory gives observed bindings and order, but covers a
filtered stream, not every consumer or resource write. It is useful evidence
for the group, not permission to discard arbitrary copies or regions. V86
already demonstrates the unsafe nonunit mapping and must remain part of the
pre-tone-map contract. Prefer a current-frame dependency contract for the group
over additional individual pass experiments.

Overscan also affects the ordinary native comparison. V115's 3,594 x 2,683
physical source canvas has about 1.48 times the pixels of the 2,554 x 2,554
display eye. The near-coverage frustum protects close hands and NPCs. Reducing
partner work does not by itself halve ordinary native pixel work, and area
ratios are not a GPU timing prediction. A visibility-based guard shading policy
could reduce unused source-canvas shading while retaining near coverage, but
would require conservative current-depth, transparent-surface, post-filter and
history dependency proofs before implementation. Blindly shrinking the frustum
would risk the earlier edge holes and hand artifacts.

The requested performance report remains ordinary native, accepted V93 and
the new pipeline at equal display output with settled sampling. Any native
reference using the wider source canvas must be labeled separately. Include
engine rendering, preparation/copies, reconstruction and submission; component
timers cannot be substituted for total frame time. DLSS remains deferred.
