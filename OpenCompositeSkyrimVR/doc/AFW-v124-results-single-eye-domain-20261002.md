# V124 results and compact source-eye investigation

V124 completed and its baseline was restored. Subsequent V125 implementation
and installed read-only allocation mapping are described in
`AFW-v125-compact-domain-foundation-20261002.md`. The verified V124 restoration receipt
at `tests/artifacts/v124-lazy-post/restoration-latest.json` records restoration at
2026-10-02T07:47:00.4486850-04:00 of the V93 backend, V88 Input in game/Vortex,
and exact prior INI including the DLSS preference. The user supplied “run
complete”; no additional visual feedback was supplied for this run.

The latest steering is to investigate making the renderer operate on a single
real eye throughout its pipeline, rather than continue individual pass pruning.
The final requirement remains native rendering and postprocessing of one
alternating physical eye, then warp generation and direct submission of both
eyes. Correct per-eye UI remains required. DLSS is deferred.

## V124 measurement

Authoritative archive: `tests/artifacts/v124-lazy-post/run-20261002-074644`.
It was archived before restoration. `lazy-post-report.json` and
`run-result.json` contain the analysis.

| Mode | Settled interval | Reduction from native |
| --- | ---: | ---: |
| Native | 19.865088 ms | — |
| Rendering only, blank partner | 13.246464 ms | 6.618624 ms / 33.3179% |
| Rendering only, solid partner | 13.243904 ms | 6.621184 ms / 33.3308% |

Engine intervals were 19.731968, 13.195776, and 13.194752 ms respectively.
Solid minus blank is -0.002560 ms: ordinary variation, not a negative clear
cost. Repeat drift was 0.1185% native, 0.3281% blank, and 1.0951% solid.

All six 512-pair blocks completed. Each block excluded its first 120 query
samples, leaving 784 settled samples per mode. Source and real XR output were
3647x3647 for each physical eye, at identical FOV in every mode. There was no
post audit, warp generation, history, overscan, image readback, or player SO.
These are player-entry-to-second-XR-image-queued command intervals. They include
GPU queue idle, exclude pre-player work, and are not app GPU busy time or final
AFW timings. This does not establish the savings cap.

Original tone shading was cropped on all 2048 reduced-mode pairs, evenly split
between eyes, with no full-pass fallbacks or pending work at exit. Issued pixels
were 27,262,054,400 versus 54,479,294,464 before cropping: 49.9589% less tone
pixel work. This is a work counter, not an isolated tone GPU-time measurement.
The original tone shader, exposure, and bloom were retained.

V123's interval reduction was 32.7138% blank / 32.8017% solid. V124 improves the
relative reduction by about 0.60 / 0.53 percentage points. Its native baseline
also changed; the full raw reduced-mode time difference cannot be attributed
to tone cropping.

The first report incorrectly rejected textual `ready=true` and `pending=false`
emitted by C++ fmt. The parser now accepts the corresponding numeric and
textual booleans, while still rejecting failure and unknown values. Raw logs
are unchanged. Twelve parser tests pass, including the actual archived run,
numeric/textual failure cases, and unknown values.

## Earlier renderer boundary

`tests/afw_single_eye_domain_audit.py` inspects existing archived unpacked code
and current local shader/Community Shaders sources. Its report and creation
disassembly are in `tests/artifacts/v125-single-eye-domain`. All 24 reviewed
instruction anchors passed; the report records hashes for 150 shader files.
It is offline evidence only; V125 is not deployed and does not claim a working
single-eye pipeline or measured savings.

The native target creation body at RVA 0x1325d10 reads the requested per-eye
dimensions through the VR interface. At 0x1325d9e, `lea r8d, [rax + rax]`
explicitly doubles the requested width. That packed width seeds the main color,
copies, normals, motion vectors, refraction/temporary families, full-size depth,
and temporal accumulation targets. The main image currently has 7294x3647
pixels, representing two native 3647x3647 slots. A compact source-eye main
image would retain 3647x3647 pixels for the selected eye; it would not halve the
resolution requested from OpenVR.

This creation entry and several creation calls were already hooked by
Community Shaders in the archived session. The audit explicitly records those
detours rather than treating their missing destination code as native evidence.
The local source hooks creation, calls the original, then reinitializes feature
resources. `State::SetupResources` obtains its screen dimensions from the
actual main texture's `GetDesc`. This is a promising propagation boundary for
compact feature targets and their dispatch extents, but requires live lifecycle
validation. It is not a justification to replace or bypass the existing hooks.

The drawing flag at RVA 0x3181708 is a separate control. Player entry explicitly
sets it to one at 0x5b936d. Disabling it does not remove stereo storage or shader
coordinates. Installed `Common/VR.hlsli` still maps per-eye UVs into halves,
infers the eye from x >= 0.5, and forces packed geometry placement for the
existing qualified AFW families. `FrameBuffer.hlsli` also clamps to eye halves.
`ISFullScreenVR` has a two-eye radial screen-coordinate effect. All need a
consistent compact-domain variant; changing dimensions alone would be wrong.

Removing the compile-time VR define is also wrong. Native VR constants keep
two camera arrays, with projection at c8 and frame parameters at c84; non-VR
has a different layout (c4 and c42). Preserve that ABI and distinguish physical
eye identity from the one texture storage slot.

Shadow, face-tint, projected-menu, HUD, and world-UI dimensions have independent
producers in this creation function. Not every target belongs to the packed
scene domain. A blanket width-halving hook is unsafe and would not establish
correct UI composition.

## Implementation direction

Build a coherent compact source-eye mode at creation and view setup. The
view-dependent color/depth/normal/motion/post families should have one storage
slot, with original per-eye resolution and FOV. Preserve unrelated shadow,
cubemap, UI, and lookup allocations. Record actual target identities and
dimensions across initialization/reload rather than classify by size alone.

Use compact shader variants that retain VR constant layouts and select the
alternating physical eye, draw once, place it across the full source texture,
and use unit-range texture coordinates. Feature screen dimensions and compute
dispatches should follow that compact main image. Unknown or stale packed
shader variants must not be allowed into a compact frame. Shader readiness
must remain evidence based, with distinct cache identities for the variants.

Temporal history and previous matrices need explicit ownership: the previous
source frame often belongs to the other physical eye. Reusing slot zero as
“left eye history” would reintroduce motion and peripheral artifacts. Preserve
the measured source's identity and camera metadata for both temporal effects
and later AFW generation.

Keep UI's per-eye projection/composition boundary explicit, using its separate
targets. Do not globally substitute flat-game camera state or disable AFW
during menus as the finished solution. Finish Skyrim postprocessing before
AFW synthesis. The submission contract must accept the full compact source
image while producing two native-sized XR subimages; existing native packed
Submit bounds cannot simply be applied to a compact texture.

First validate compact allocation/coordinates on local GPU fixtures, then a
single coordinated rendering-only headset trial with actual dimension/FOV
receipts. The reference still needs two native eyes at the same per-eye grid.
Allocation changes may require initialization rather than hot toggling; do not
claim a same-run comparison before its lifecycle is proven. Progress from
blank to solid partner and finally warp only after the compact rendering path
is measured. No new headset test is requested by this investigation.
