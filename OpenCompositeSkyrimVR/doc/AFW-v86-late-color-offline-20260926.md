# V86 offline: selective late color processing

Two implementations now run against the captured tone-map and FullScreenVR
shaders. The shader-wrapper version is the better candidate: in the final
5156x2578 standalone test with 10% native-hand coverage it saves 0.162-0.181 ms.
This is a reduction in rendering work, before warp generation. It is **not an
installed optimization or a measured whole-game gain**.

Input V85/backend V84 remain installed. No game shader, cache, setting or DLL
was changed. No comparison request was rearmed and no headset test is pending.

## What was implemented

`AFWLateColorStencilTests.cpp` runs the original cached vertex shader and the
original two pixel shaders, then compares two selective implementations:

1. A private stencil generated separately for each pass. The original pixel
   shaders execute unchanged where the stencil admits them. Both mask draws,
   stencil clears and binds are inside the measured work. Each pass preserves
   its original hidden-area stencil; neither game-equivalent depth/stencil
   texture is modified.
2. A wrapper around each original pixel-shader source. It retains the real eye
   and native-hand pixels, with a one-texel mask dilation and stereo-seam halo,
   then calls the original shader math. It keeps the original depth/stencil
   states and eliminates the private stencil passes.

Full HDR exposure, bloom and refraction inputs remain available. Both variants
preserve the RGBA8 intermediate, filtering, tone mapping, radial brightening,
dither and fade. No visual effect is disabled. The extra registers/control
block are fixture-only, not a published runtime ABI.

The unwrapped rebuilt pixel shaders have byte-identical SHEX instructions,
input/output signatures and statistics to the captured shaders. Every other
RDEF byte is also identical except for one flags bit (35074 versus 35072).
Separately, reflection verifies original resource bindings, constant-buffer
sizes, variable offsets/defaults, and recursive member types/offsets against
both rebuilt and wrapped shaders. The wrappers add only their two declared
resources; existing binding contracts remain identical.

## Correctness and consumer tests

The final debug-device tests pass on RTX 4090 and WARP, without D3D warnings:

- 1,977,534 retained pixels compared bit-for-bit against the original shaders
  on each device. Tests cover both eyes, odd eye widths, narrow/full-width
  surfaces, empty/sparse/full coverage, boundary pixels, two tone-map branches,
  different original hidden stencils, and poisoned intermediate/output color.
- 1,555,776 pixels per device compared with clipping disabled and non-unit
  final sampling. The complete output matches the original.
- The enabled unit-halo implementation intentionally fails a non-unit mapping
  positive control: 98,469 retained pixels differ on hardware, 98,470 on WARP.
  These are expected evidence of an unsupported case, not a qualified fallback.
- The exact embedded production world/hand shaders pass 67,494 checks on each
  device. New tests poison all current partner color outside the hand mask with
  NaNs and compare color/depth/motion outputs byte-for-byte. They cover legacy
  temporal, camera-history and specialized native-world paths, including a
  temporal case without native-hand composition. Changing current hand colors
  does change output, providing a positive dependency control.

The poison tests establish the tested temporal shader consumers' dependencies.
They do not prove the entire Submit lifecycle. Current-eye/non-temporal paths,
debug oracle modes, cache failures and domain rejection still need explicit
runtime handling before earlier color can be omitted safely.

## Rendering timings

The baseline is original full two-eye tone mapping plus FullScreenVR. The
candidate column includes both corresponding selective passes. These are GPU
elapsed timings for synthetic inputs and constants, not native full-frame
render times, AFW preparation times, headset timings, or runtime hook overhead.

Final wrapper results, milliseconds:

| Real eye | Hand coverage | Original two passes | Wrapper | Saving |
| --- | ---: | ---: | ---: | ---: |
| Left | 0% | 0.433646 | 0.220608 | 0.213038* |
| Right | 0% | 0.402048 | 0.218992 | 0.183056 |
| Left | 10% | 0.434354 | 0.272574 | 0.161780 |
| Right | 10% | 0.454720 | 0.273600 | 0.181120 |
| Left | 50% | 0.401072 | 0.336812 | 0.064260 |
| Right | 50% | 0.455744 | 0.343976 | 0.111768 |
| Left | 100% | 0.401654 | 0.413440 | -0.011786 |
| Right | 100% | 0.404672 | 0.455208 | -0.050536* |

Each result is the median of 24 samples per mode, four ABBA phases with
12 samples each and eight pass pairs per query. All 768 raw samples for both
variants are preserved in `benchmark-final.log`. `analysis.json` recomputes
medians, verifies printed results and reports each phase's median and drift.
No sample or phase is discarded. Asterisks mark a greater-than-10% difference
between like-mode phase medians: 18.86% candidate drift in left/empty coverage,
10.02% baseline drift in right/full coverage. The 10% cases remain below this
threshold in both modes; that check alone is not proof of stationarity.

The private-stencil variant saves 0.106-0.127 ms at 10% coverage, has mixed
results at 50%, and loses about 0.098-0.101 ms at full coverage. It is not the
preferred integration route. The initial runs are preserved as exploratory
results; use the final run for the table and sample-level checks.

Both implementations become slower with full coverage. A practical runtime
policy needs to account for that case. The fixture uses contiguous coverage
bands and boundary points; it does not represent every hand silhouette or
screen-space distribution. The apparent sparse saving cannot be added directly
to V84/V85 whole-frame results from different workloads.

## Runtime decision and remaining contract

Keep the wrapper as an offline candidate. Do not install either prototype yet.
The current settings have game automatic dynamic resolution and CS upscaling
disabled, but those settings do not prove the actual final-pass sampling map
for every eligible frame.

The important dependency is the map from FullScreenVR output pixels to the
tone-map texture. A one-texel source halo is sufficient for the tested unit
mapping. At tone-map time the later FullScreenVR constants have not yet been
bound. Checking those constants only at FullScreenVR is too late to undo
omitted tone-map pixels. A previous frame's unity mapping is also insufficient.
Do not add a gate based only on last frame or a fixed waiting period.

Integration needs a current-frame, pre-tone-map guarantee of the final mapping
and shader/resource chain, or a dependency-mask design that derives all later
sample taps before tone mapping. Unknown mapping must retain original work
before any output is discarded. Delaying and replaying tone mapping would
also require preserving constant/resource versions and covering all intervening
consumers/writes; the observed consecutive passes alone do not authorize that.
The sibling CS source is a useful reference, not proof of the installed binary.

The other required boundary is late compositor rejection: selective output
must not reach a consumer that needs full current partner color. The new poison
tests narrow this issue but do not remove it. Exact shader identity, current
coverage/domain ownership, state restoration and dense-coverage behavior also
belong in a runtime implementation. No further diagnostic headset run is
needed merely to establish these code contracts.

## Reproduction

Build `OCUAFWLateColorStencilTests` and `OCUAFWNativeHandsRuntimeTests` from the
Input CMake project. The new target is `EXCLUDE_FROM_ALL` and changes no plugin
source. `build_afw_late_color.py` prepares a **new** offline directory from
shader sources and V85 `matched-graphics`; it refuses an existing output.

Run the late-color executable with `new-directory hardware`, `new-directory
warp`, and `new-directory hardware benchmark`, sequentially. It writes rebuilt
bytecode into its fixture directory, so do not run it against frozen evidence.
The consumer executable takes `ASWProvider.cpp` and optional `--hardware`.

`analyze_afw_late_color.py` reads the saved logs/bytecode and reproduces the
report without a GPU or live game access. Seven report checks verify valid
reproduction and rejection of changed shaders, missing/duplicated timing data,
missing printed savings, an absent unsafe-mapping control and a failed consumer
test. Original/rebuilt shaders, source dependencies, executable and logs are
preserved in `tests/artifacts/v86-late-color-stencil/`.
