# V87: real late-color pair capture

V87 is installed and a one-shot `AFWLateColorCapture.request` is armed in the
game directory. This is a capture build, not an enabled late-color optimization.
Input SHA256: `160198fa7e281885833e512bec4f2d14074c59a99569fc02410efdc378a00d02`.
Backend V84, settings and shader cache remain unchanged. Native performance
comparison is not rearmed; capture overhead must not become a performance claim.

## Why this run

V86 established synthetic retained-pixel correctness and approximately
0.162-0.181 ms standalone savings for 10% hand coverage. Before enabling that
omission in the game, we need a reproducible real tone-map/FullScreenVR pair,
including exact shader constants, filtering, separate hidden stencils and
native-hand coverage. V85 captured binding provenance but not this complete
full-resolution input/output pair. Two real frames can support many subsequent
offline correctness and timing experiments instead of repeated headset runs.

## Engine findings and remaining contract

The saved, hash-verified loaded engine code identifies FullScreenVR's direct
owner at RVA 0x132c530..0x132c8a3, called from 0x12d2225 in the final image-space
chain. It calls the shader directly rather than the Render vtable hook we were
monitoring. No additional engine hook is installed by V87. Exact bytecode tags
and the D3D draw observers identify the actual final draw, joined to the preceding
tone-map output by resource identity and frame/eye identity.

The owner constructs UpsampleParams from current width/height ratios at
0x3186d14/18 and override at 0x3186d28. With unit ratios, its upper clamps are
(width-1)/width and (height-1)/height, not literal 1. The earlier comments in
ISFullScreenVR source calling these previous-frame ratios are not the behavior
of this inspected engine routine. verified-fullscreen-owner.txt contains the
explicit entry-to-ret disassembly. The exploratory engine-final-color.txt used
incorrect function bounds for leaf functions and is not evidence for those
leaves; its limitations are retained in the verified file.

The V86 synthetic fixture now additionally supports `engine-clamp`; both
implementations still match 1,977,534 retained pixels per device with the actual
unit upper clamps, and preserve original depth/stencil. Disabled-wrapper scaled
output and deliberately unsafe scaled positive controls remain covered. This
is not yet proof of live frame ordering or all consumers.

Native-hand history invalidation clears native-hand validity; it does not by
itself prevent temporal reconstruction. V86 poison tests cover that temporal
consumer. The real unresolved fallback is XrBackend::SubmitFrames: failed
PrepareAlternateFrame, UI composite, or output submission (and late native-menu
selection) can use current native stereo swapchains. Do not enable selective
late color until that path has an explicit complete-color contract or repair.
Settings, last-frame unity, or a fixed wait do not establish that contract.

## Capture behavior

Only two qualifying AFW frames are saved, one per authoritative eye, with the
original draws unchanged. Both initial DrawIndexed interception and discovered
public draw entrypoints are covered. Tone-map state is captured inside the
existing original-raster callback. FullScreenVR is observed after its unscoped
original draw. Unknown shaders, absent coverage, wrong frame/resource identity,
extra shader stages, unsupported topology and predication cannot produce a
complete accepted bundle.

Each pair records full-resolution output and depth/stencil, all three tone-map
inputs, current coverage, exact original PS/VS bytecode, constant-buffer bytes
and binding ranges, samplers, viewport/scissor, depth/blend/raster state and quad
geometry. GPU copies use staging resources and an event query; no runtime Flush
or blocking GPU wait is added. Readback copies at most 8 MiB of rows per eligible
frame and writes files on a background worker. A full-plane CPU allocation may
still hitch; this diagnostic is not suitable for frame-time measurement. The
bounded budget is 512 MiB of payload per pair, plus readback/driver overhead.

The request is moved into the capture directory so it cannot repeat next launch.
Results: game/AFWCaptures/LateColor-<pid>-<tick>/status.txt and eye-0/1 bundles.
Analyzer: tests/analyze_afw_late_color_capture.py. It verifies bytes/hashes/layouts,
reports observed mapping and coverage, and explicitly does not claim whole-frame
safety or performance. Capture does not itself turn on the selective shaders.

## Validation

- Input release build passed (existing compiler warnings).
- Capture tests: 78 checks on RTX 4090 and 78 on WARP, both D3D debug devices.
  Exact two-eye pixels, shader bytes, coverage, unchanged bound resources,
  asynchronous multi-tick readback, one-shot completion and rejection controls;
  zero D3D warnings/errors.
- Capture report: valid fixture and reproduction accepted; eight malformed or
  corrupted cases rejected (10 checks total).
- Engine clamp fixture: 1,977,622 checks per device; 1,977,534 retained pixels,
  1,555,776 disabled-wrapper pixels. Deliberate unsupported-scale mismatches:
  98,469 hardware / 98,470 WARP. No D3D warnings.
- All 32 baseline installed file hashes checked before deployment. Both input
  destinations backed up before either overwrite. After deployment, the other
  30 files and SettingsUser.json still match the baseline.

## Required user run

Launch normally, load the usual outdoor save with AFW on, keep hands or weapon
visible and play normally for about 20 seconds, then quit. No phase change or
new shader compilation is expected. No specific NPC tracking or stationary
head position is needed. Inspect status and analyze both bundles before further
runtime omission. Native-vs-AFW settled comparisons resume when an actual
performance candidate is enabled, with capture disabled.
