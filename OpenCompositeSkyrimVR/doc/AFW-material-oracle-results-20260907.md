# Material-oracle result: correct stereo correspondence and cheaper skin context

## Outcome

Both native stereo samples succeeded. Continued offline using their actual
materials, depth and camera buffers; no repeat game capture is needed to finish
this stage. No new runtime warp or native-player producer is deployed.

The useful design result is narrower than reconstructing the entire skipped
eye's eight world material targets: **native player material inputs may be
sufficient for the observed skin-diffusion stage**. A GPU ablation confirms this
on 477,022 support-verified pixels across both samples/eyes. Removing surrounding
nonselected materials changes none of those output floats. This is conditional
on the tested installed-source Burley variant, not proof of all original final
shading, scene visibility, temporal upscaling, transparency or performance.

Do not spend AFW's saved world-render cost rebuilding every G-buffer before
testing this narrower original-pipeline path. Conversely, do not treat this
result as permission to skip required native depth, reuse stale masks, render
unshaded hands or mark the unfinished native-layer contract Ready.

## Capture integrity and stages

Directory: `AFWCaptures/MaterialOracle-148228-2276042406` under SkyrimVR.
Sequences 2248 and 2997, exactly two isolated native stereo frames. Each bundle
has 30 planes / 145,447,440 bytes. Both saved, with no error in the capture log.
Warmup/capture requests are no longer active. All decoded material/depth planes
are finite; camera inverse residual <1.8e-7; dynamic-resolution ratios 1.

Native previews visibly contain hands and consistent raw albedo/normal silhouettes.
Same-pixel pre-SSS main-depth vs submitted-depth 99th-percentile absolute
difference is <=2.91e-8 in each eye/sample. Sample 1 has a small tail of actual
later-stage differences up to .01347; sample 2's max is <2.99e-8. Pre-SSS vs
submitted motion is byte-equivalent per decoded component in every crop.
This does not certify temporal endpoints or full target-eye depth-retention
coverage on ordinary skipped frames. Native Submit VP-valid flags were recorded,
but its matrix values were not serialized; captured b12 gives the material-stage
matrices. Do not claim independent Submit-matrix equality from these files.

Corrected the offline R10G10B10A2 decoder to retain its 2-bit alpha: the skin
shader uses albedo alpha for sampling radius. Raw capture bytes were already
intact. RGB diagnostic previews and runtime rendering are unaffected.

## Same-time stereo correspondence experiment

`tests/afw_material_stereo_audit.py` uses native target depth to unproject,
converts camera-relative origins by `targetOrigin - sourceOrigin`, then projects
with the source view-projection. It performs a backward four-tap gather with
per-tap source-depth and reciprocal-pixel checks. Normals decode to vectors,
transform source-view -> world -> target-view, and normalize after gathering.
No splats, target-color fallback, hole fill, cross-eye MV copying or UV clamping
to invent support. Source crop omissions remain unknown, not disocclusions.

Native **target depth is an oracle diagnostic input**. Target color/albedo/
normal only score results. This is not a temporal AFW output or an end-to-end
runtime proposal. Only ~39–43% of each 1024-square crop has accepted source
material support because the source crop is narrow and frusta are asymmetric.
Most hand material falls outside the opposite *crop*, not necessarily outside
the opposite eye. These samples therefore cannot benchmark full-hand stereo
reconstruction quality. Do not present the magenta holes as production failures.

On the SAME common-valid pixels for all three origin controls, RGB MAE
(0–255 scale) is:

| Sample / target eye | Correct origins | Omit origins | Reverse origin delta |
| --- | ---: | ---: | ---: |
| 2248 / 0 | 6.867 | 13.586 | 15.581 |
| 2248 / 1 | 6.931 | 13.885 | 15.720 |
| 2997 / 0 | 6.823 | 17.757 | 19.418 |
| 2997 / 1 | 6.813 | 17.762 | 19.641 |

Raw albedo MAE is 2.22–2.68 for correct origins vs 9.58–9.78 when omitted.
Controls use the same threshold and intersection pixels; none are selected by
fitting the native goal. A .0025/.01/.025 relative-depth sensitivity sweep is
recorded without recommending any as a production disocclusion threshold.
Final RGB discrepancy can include shading and sampling/view dependence; this
metric is not proof all residual error is disocclusion or a coordinate bug.

Captured eye view-rotation bases differ by <4.9e-8 from identity. Correct basis
handling is necessary in general, but its omission cannot explain a large
artifact in these particular samples. This does not locate the deployed
overlap seam or prove the existing live warp uses this new offline mapping.

## Conditional Burley dependency ablation

Read-only installed sources:
`SubsurfaceScattering/SeparableSSSCS.hlsl`, `Burley.hlsli`,
`Common/{SharedData,FrameBuffer,GBuffer,Random,VR,Game}.hlsli`.
Captured b1 contains 16 Burley samples, FOVy 98.6078 degrees, human mean-free-path
(1, .37, .30, 2.67); b5's sample seed frame is 0 in both samples.

`afw_burley_support_audit.py` traces the source's PCG/profile/address calculations
in float32, conservatively examining a 5x5 neighborhood around each predicted
sample texel. It finds large connected *human-SSS material* regions; these are
offline experimental selections, **not production player identity or coverage**.
Any needed region outside the crop remains unknown. Small disconnected SSS
components are not silently attributed to the same hand. No weight-based
assumption declares unknown samples negligible.

Large components contain 523,976 pixels total. Of those, 477,022 have only
same-component or zero-mask support under the tested seed/variant; the rest
are unknown or possibly dependent on another SSS component. The fully contained
sample-2 left-hand component has 125,312/125,312 such pixels. Measured sample
radii can reach ~297 pixels; a fixed tiny hand rectangle would NOT be justified.

`AFWBurleyContextTest.cpp` compiles the **unmodified installed source** with
BURLEY/VR/CSHADER, binds the captured b1/b5/b6/b12/b13 and original-format inputs,
and evaluates on a standalone D3D11 device:

1. Reference: captured native material crops, zero outside unavailable crops.
2. Candidate: same depth and constants, but zero irradiance, masks, albedo and
   normals outside selected material components.
3. Negative control: candidate context with diffusion sample count set to zero.

Only independently support-verified pixels enter comparisons. No claim is made
for missing crop data. Output is float32 RGBA to avoid hiding differences in
output quantization. No game render hook, shader edit or runtime GPU readback.

| Sample / eye | Compared pixels | Changed by context removal | Changed by negative control |
| --- | ---: | ---: | ---: |
| 2248 / 0 | 135,400 | 0 | 135,400 |
| 2248 / 1 | 91,837 | 0 | 91,837 |
| 2997 / 0 | 125,312 | 0 | 125,312 |
| 2997 / 1 | 124,473 | 0 | 124,473 |

Both hardware and WARP with D3D debug pass, zero warnings/errors. Maximum and
mean context-removal channel errors are zero. Negative control proves that
diffusion actually affects the tested output, not merely a no-op pass.

**Limits:** The capture's shader label does not identify compiled defines or
bytecode. This proves a property of the tested installed-source Burley variant
with these native material inputs, not its equality to captured final Submit
color. No actual SSS output plane was captured. Separable SSS, SSGI, reflections,
other postprocessing and later alpha/player/HUD passes remain separate. No
perfect-warp or production performance claim follows from this experiment.

Tested source SHA256:

- SeparableSSSCS.hlsl: `940C2F18535D7401EC28FFA0BB3BEAA32CA6E3F1075E8BA2CFF65D3B8895F6B2`
- Burley.hlsli: `3291C27242143FDD54EB03AD5EC9C5B53F618E14288D5A0F0CA878345DA054C9`

## Next implementation / test gate

Implement the narrow native-player route first, separately from displayed AFW:
retain required original stereo depth; allow only ancestry-proven player
material draws into the omitted eye with original discard/depth/state semantics;
preserve those native target-eye inputs through original downstream shading.
Do not fill a hand from other-eye final color or force whole-world material
reconstruction simply to provide zero-mask Burley neighbors. Unsupported
material/shader/pipeline conditions need explicit unavailable status, not
silent success or an unbounded full-world-color fallback.

The candidate still needs exact opaque ownership, later alpha/HUD handling,
player-free world repair, final color/depth/MV coherence, per-eye temporal
endpoints and full visibility. The original-pipeline producer is UNFINISHED;
existing consumer and raw replay tests do not make it production-ready.
The outer overlap seam is not established to be the same defect as hand ghosts.

Before the next user run, validate actual final-player production in a bounded
candidate, then request a short live quality/cost test with AFW skipping active.
Benchmark total retained depth + player/material/postprocessing costs, not
private replay GPU time alone. Keep DLSS off initially; test its own history
contract after coherent native-layer output is proven. Keep Community Shaders
optional: these installed-source tests are one deferred renderer case; the
no-CS forward path needs its own integration validation. No more identical
material-reference capture is armed or requested at this checkpoint.

## Reproduction and handoff

Analysis outputs:
`build_clean_vs/afw_material_oracle_20260907/` (native reference cards/audit),
`build_clean_vs/afw_material_stereo_20260907/` (stereo and Burley support reports,
explicitly oracle-depth gather cards, standalone component/support masks).

Python suites: material oracle (6), stereo (9), Burley support (3) tests.
CMake standalone target: `OCUAFWBurleyContextTest`, excluded from normal builds.
Arguments: capture directory, `sample-1` or `sample-2`, mask output directory,
installed shader root, `hardware` or `warp`. Run from the installed shader root
for its source-relative includes. The executable only reads installed shaders.

No runtime implementation, DLL, INI, installed shader or capture data changed.
No commit or push. Preserve the large pre-existing dirty tree. Do not deploy
`build_clean_vs` OC; live OC remains the isolated `build_capture_review` build.
Verified game SHA256 remains:

- OC: `919A61DD6F6B6F6819AE56E3B028FDAF61D5A1CAEB07BFBF80BEE1D7EF7BA962`
- Input: `09C2798B1F867EFD7CFFD8D3DAA2517DA4064163A0A99C246A38D2BF08790005`
- INI: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`
