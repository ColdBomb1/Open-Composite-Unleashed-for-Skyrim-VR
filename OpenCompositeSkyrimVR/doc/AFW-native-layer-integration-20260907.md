# Native player layer: coherent compositor prototype

## Status and scope

Follow-up: [original stereo scene-depth retention experiment](AFW-native-scene-depth-20260907.md)
implements the first original-pipeline prerequisite, off by default and not
deployed. The final native shading producer described below is still unfinished.

The revision-3 native-player capture established exact same-stage raw player
color/depth/motion in the sampled real-eye coverage. It did not establish final
shading, full coverage recall, current target-eye world visibility, or temporal
motion endpoints. See [producer results](AFW-native-player-producer-probe-20260907.md).

This step implements and tests the **consumer's pixel ownership rule**, not a
live producer. Nothing was deployed or armed. The current game DLLs, INI,
world skipping, AFW display, DLSS and capture-only producer are unchanged.
Do not present the synthetic fixture outputs as a new Skyrim warp result.

Files:

- `OpenOVR/Compositor/AFWNativeLayerContract.h`: proposed internal metadata
  contract; no exported ABI, bridge changes or auto-promotion of raw probe data.
- `tests/AFWNativeLayerComposite.{h,cpp}`: isolated GPU integration prototype.
  Its header has a test-only compilation guard. Not linked into OC or SKSE.
- `tests/AFWNativeLayerTests.cpp`: independent synthetic shaded inputs and
  exact expected output tuples, not native target images from a game capture.
- CMake target `OCUAFWNativeLayerTests`, excluded from normal builds.

## Rules implemented

The consumer and player layer must share a validated frame/history epoch,
current and previous same-eye frame/view keys, processing-pipeline identity,
eye, render size, orientation, current/previous jitter, exposure scale, depth
convention, color encoding and motion convention. The motion convention is
previous minus current **unjittered single-eye UV** with a verified endpoint
at the consumer's actual previous evaluated image. Raw game MV equality is
not that verification. Unknown/zero identities and first/reset history without
a valid prior endpoint are rejected; initialization remains separate work.

Layer metadata must explicitly declare:

- Fully shaded pre-temporal color (not raw diffuse or post-upscaled history).
- Current target-scene visibility, not just self-occluded private player depth.
- Opaque player coverage, not inferred transparent/HUD coverage.
- Verified motion endpoints and Ready or explicitly ReadyEmpty status.

These are producer assertions, not facts the consumer can prove from a texture
pointer. No current producer issues them. A future bridge must independently
establish each assertion and all per-plane lifetime/generation information.

All inputs are already normalized single-eye textures on the same pixel grid.
Unexpected crops, sizes, view formats, mips, arrays, sample counts, devices,
implicit sRGB views and missing planes are rejected. Supported prototype
color formats are RGBA32F, RGBA16F and RGBA8 UNORM; depth R32F; motion RG32F
or RG16F; integer coverage/provenance. No implicit raw R11G11B10 conversion.

Each destination invocation loads exactly one pixel. Visible opaque coverage
equals 1; absent coverage equals 0. Other values are unsupported, not opacity
weights. On valid coverage, **color, depth, motion and native-player ownership
are replaced together**. NaN/Inf or out-of-range device depth rejects the whole
native tuple. There is no forward scatter, interpolation, feather, dilation,
speed threshold, cross-eye pixel lookup or historical-hand blend.

Coverage must already account for fresh target-world occlusion. The consumer
does not compare native player depth with potentially stale base warp depth
and call that comparison visibility. It supports ordinary and reversed depth
because it does not reinterpret or reproject the producer's target depth.

Outside accepted native coverage it preserves the complete base tuple and its
owner. A separate integer decision plane marks copied base, native player,
unsupported coverage, invalid native tuple, or explicit empty layer. Preserving
base data does NOT certify that the existing world color/depth/MV were coherent.
Historical-player/HUD provenance outside the new layer is deliberately retained
in tests: this operation does not magically remove existing ghost silhouettes
or duplicate HUD. That remains a world reconstruction / HUD ownership task.

## GPU execution / lifetime constraints

The prototype validates before recording, allocates independent private
outputs, and records a self-contained compute pass. No source texture is
modified. Output is published only after a successful command-list submission;
failure clears the result, so an old hand layer cannot appear successful.
`queued` means submitted, not GPU-complete or production-quality.

A private deferred context and
[ExecuteCommandList with state restoration](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-executecommandlist)
isolate the caller's pipeline. Command lists are finalized with
[FinishCommandList](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-finishcommandlist).
Recording failure drops the deferred context and requires reinitialization;
ClearState alone cannot discard recorded work. Predication is explicitly
disabled in the private recording and on the immediate context around execution
(then restored with its original value): a caller's
[rendering predicate](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-setpredication)
must not suppress the layer composite.

No runtime readback, Map, Flush or wait is used. Outputs are bounded to 512 MiB
per call. They are currently allocated independently per result so a still-owned
prior result cannot silently mutate. This is **correctness scaffolding**, not
a performance-ready allocation strategy: bounded pooling, history lifetimes,
device loss, in-game hook bookkeeping and measured command-list overhead are
required before adoption. Tests do read back synchronously to verify results.

## Original-pipeline producer: what to implement next

The raw-versus-final capture shows why simply copying private MRT0 into AFW
would be wrong. Read-only local CS source inspection shows the observed opaque
MRT pass followed by deferred work (SSGI, SSS, cubemap/deferred composite), then
forward passes and later game processing. Source inspection is not proof of
the exact loaded binary; no CS source or configuration was changed.

Prefer an **early in-pipeline native-player path**, retaining original shader
and postprocessing execution, over a private imitation of a mod-dependent
lighting renderer. This requires more than a scissor exception:

1. Establish fresh current target-eye scene depth before native player shading.
   A stereo depth-only prepass is worth testing as a bounded quality/cost option;
   the current Utility-player proof does not establish all-world prepass
   coverage, ordering, alpha-discard or cost. Stale skipped-eye depth is invalid.
2. Keep original Utility/EQUAL ordering and both-eye instances for exact player
   geometry. Preserve actual game raster/scissor state only in a validated
   player scope. No recycled geometry IDs or whole-world color-render bypass.
3. Reconstruct required world material context on the current omitted-eye grid
   before downstream lighting. Prior *final* tone-mapped color is not a valid
   replacement for albedo/normal/specular/material MRTs. Native player material
   outputs must survive this reconstruction as a coherent protected owner.
4. Let the original game lighting/forward/post passes process that scene. The
   consumer tested here expresses the required ownership behavior; it is not
   permission to mix raw, differently lit, or differently jittered layers.
5. Verify actual opaque coverage and the contribution of the eighteen later
   alpha-blended player draws. Private Utility depth alone cannot be promoted
   into a complete original-PS coverage or transparent-alpha contract.
6. Capture a final native target-eye oracle and a short consecutive sequence
   **once the candidate producer is functional**. Exercise both parities,
   hand/world occlusion, crossed arms, start/stop and rapid hand motion. Keep
   oracle data out of synthesis. Measure native input vs synthesized pixels
   by owner and test history endpoints before enabling DLSS.

There is still an approximation boundary: missing world material/visibility
data can affect screen-space lighting of otherwise exact native player geometry.
Rendering only a rectangle around hands does not by itself prove correctness
for GI/reflections that sample outside it. A fully native world reference may
be used in diagnostics to bound that error, never silently as the runtime
solution. Final shading fidelity and steady-state performance both need evidence.

The forward-only/no-CS renderer needs its own observed stage boundary; this
design must not introduce a mandatory CS integration. Do not revive the disabled
FinishAccumulating hook with its documented coexistence/crash history.

Keep HUD separate (intended eye placement, alpha and depth/order). Reconstruct
newly exposed world without old player/HUD samples; the outer-eye overlap seam
is also a separate world-owner transition, not fixed by a native hand layer.

No additional repeat of the revision-3 stage-fidelity capture is useful yet.
The next live test should exercise the above final-shading producer, not ask
the user for more poses against the already-proven raw replay.

## Reproduction

```powershell
cmake --build build_clean_vs --config Release --target OCUAFWNativeLayerTests
./build_clean_vs/tests/Release/OCUAFWNativeLayerTests.exe --warp --debug
./build_clean_vs/tests/Release/OCUAFWNativeLayerTests.exe --hardware --debug
```

Tests check exact color/depth/MV and owner for both eyes, both texture origins,
both depth conventions, stationary/onset/moving/stopped phases, single-pixel
tips/holes, non-multiple-of-eight extents, supported color/MV precision, explicit
empty layers, stale/partial/wrong-eye/pipeline/history/grid rejection, bad values,
device mismatch, source preservation, old-output lifetime and D3D state restoration.
Synthetic coverage is supplied as already visibility-resolved; these are not
end-to-end tests of game scene occlusion, original alpha or DLSS quality.

### Verification result

Release build succeeds. Both WARP and hardware runs with the D3D11 debug layer
pass 61 metadata-contract checks and 94 GPU/harness cases, including 15,823
exact pixel-tuple comparisons per run. No debug-layer warnings or errors.

The hardware test initially failed under a false immediate-context rendering
predicate; WARP passed. Recording a null predicate inside the command list
alone did not fix hardware execution. Explicitly disabling the immediate
predicate around execution and restoring it afterwards fixed the failure.
The sentinel verifies the original predicate/value plus graphics, compute,
viewport and scissor state. This is a prototype state-handling finding, not
evidence that predication caused the user's existing hand artifacts.

Existing native-player replay suites pass on WARP and hardware with the debug
layer. All seven Python same-stage audit tests pass. `git diff --check` passes
(existing LF/CRLF warnings only); no commit or push was made.

Game file SHA256 remains:

- OC: `5CE6A550878DBFD2EFFF82D0A06EC8925F47FE2D44E3EED922D85059113E206C`
- Input: `999C9A05D59AAE653F6D5F485E6BA361D4A3F696439B25F68BF1255FCBDB2734`
- INI: `597A01D1A3AE1410D758CE1AFBE5F044E59726CE3E271776231E42784136B77E`

No game-root capture request is present. No new live run is requested at this
checkpoint; final-shading producer integration remains the next implementation.
