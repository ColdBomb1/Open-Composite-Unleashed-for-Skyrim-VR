# AFW stage isolation — September 5, 2026

## Scope and deployment

The user confirmed the persistent vertical border and hand-area wobble occur
with AFW alone, without DLSS. Investigate those independently from the reported
AFW + DLSS stationary parallax accumulation defect.

This investigation changes only offline replay/test infrastructure and this
report. No runtime shader, game configuration, installed DLL, or Community
Shaders code was changed. The previously deployed DLSS contract fixes remain
in place. The main-source filtered-world candidate is still **undeployed**.

The live log shows standard-Z NGX flags `0x42` and subsequently reports reuse of
the authoritative eye's normal DLSS output in the two-pass path. Initial feature
creation alone must not be mistaken for the steady-state AFW history selection.

Replay was postponed until Skyrim exited. It uses the retained
`AFWCaptures/Temporal-20260905-083624` recording: no additional capture was needed.
Native target color is used only for scoring, never as a synthesis input.

## What the deployed stages actually do

1. The base pass backward-samples previous-same-eye color, with a separate
   current-other-eye gather fallback for selected rejected/low-confidence pixels.
2. The world depth pass forward-projects eligible current-other-eye samples into
   a target z-buffer. The deployed world color pass then writes a source texel
   directly to its integer target pixel. This is **not restricted to holes**:
   it replaces valid temporal color throughout eligible stereo overlap.
3. The body pass forward-projects depth, including neighbor coverage joins,
   then backward-samples current-other-eye color with bilinear filtering.
4. The late world/body passes replace color without updating the matching
   output depth or motion vectors from the base pass.

Thus forward geometry/visibility and forward color scattering are different
questions. The deployed point-color writer quantizes sampling and may leave
coverage gaps; it does not itself average a broad neighborhood. The body color
resolve is already a backward gather. Do not attribute every soft or distorted
region to the mere presence of forward projection.

## Reproducible ablations

Added excluded CMake target `OCUAFWRuntimeReplay`, and flags
`--no-world-scatter` / `--no-body-resolve` to the existing production-shader replay.
These disable stages for diagnosis; neither is a proposed production fix.
`--no-gather` also disables the base cross-eye gather for a backward-only control.

From the OpenCompositeSkyrimVR directory, for example:

```powershell
& ./build_clean_vs/tests/Release/OCUAFWRuntimeReplay.exe `
  'C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/Temporal-20260905-083624/frame-000' `
  './build_clean_vs/afw_eval/stage-ablation-20260905/frame-000/no-world' `
  --no-world-scatter
```

All outputs are under `build_clean_vs/afw_eval/stage-ablation-20260905/`.
Each variant retains `color.bmp`, raw color/depth/motion/ownership, and
`metrics.json`. Nine repetitions per replay test identical-input stability.

Baseline replay versus saved output has RGB MAE approximately zero for frames
000/006, and 0.000200/255 for frame 001. Tiny point-scatter writer differences
remain; do not describe every baseline as bit-exact.

### Native-goal RGB MAE (0–255; lower is better)

| Variant | 000 stationary, eye 0 | 001 stationary, eye 1 | 006 moving, eye 0 |
| --- | ---: | ---: | ---: |
| Deployed shader baseline | 3.99222 | 5.47031 | 9.99614 |
| No world scatter | 3.52858 | 5.35555 | 11.12545 |
| No body resolve | 3.99222 | — | 17.98149 |
| Backward only, no base cross-eye gather | 3.54890 | — | 24.70559 |
| Existing filtered-world candidate | 3.71252 | 5.18585 | 9.99156 |

The simple removals are not acceptable fixes. The moving capture also contains
known bad mask semantics and timestep-dependent locomotion rejection, documented
in the capture audit; its scores do not establish normal gameplay performance.
GPU timings here are short, separate micro-runs, not a controlled performance
comparison. No DLSS history is evaluated by this stage replay.

## Findings

### 1. The stationary vertical seam is introduced by world replacement

For frame 000 the visible sky seam disappears when only the world stage is
disabled. Body handling is inactive in this frame; disabling it changes nothing.
The unchanged base pass still includes its own cross-eye fallback.

Captured FOV tangents predict a far-field overlap boundary at target U=0.21758
for eye 0, and U=0.78399 for eye 1. The first value predicts x approximately 460
at width 2114. The observed frame-000 seam lies between columns 459 and 460.
This matches the source-coverage boundary, not the outermost texture pixel.

For the first 250 image rows, the mean absolute RGB step across columns 459/460,
after subtracting the native image's own step, is:

- Deployed baseline: 10.820 levels.
- No world scatter: 0.367 levels.
- Filtered-world candidate: 10.823 levels.

This local measurement and visual inspection isolate the stage introducing the
seam. They do not yet identify every underlying discrepancy between the source
images (projection, sampling phase, shading, and source generation still matter).
Filtering alone does not fix it, and whole-image MAE would conceal that failure.

### 2. The body layer is not confined to hands

In frame 006, final body ownership covers 62.34% of the image. Final world
ownership, excluding body, covers 8.73%. Removing body resolve changes 59.56%
of all pixels. This is consistent with the previously established all-scene
"first-person" mask, not a small hand-edge problem.

The latest normal-run log again adopts different same-sized depth targets.
That supports auditing the same ambiguous selector outside oracle capture,
but does not replace a normal-run mask verification. Do not claim this replay
alone proves the exact temporal mechanism of the user's hand-area wobble.

The existing disabled FinishAccumulating hook explicitly documents historical
Community Shaders coexistence crashes. Do not simply re-enable it to obtain
pass identity. Verify a safe draw/pass identity mechanism instead of using
resource dimensions, occupancy, or a new near-depth cutoff as proof of identity.

### 3. Color/metadata mismatch is directly observable

Disabling only world or only body leaves output depth and motion **bitwise
unchanged**, even though substantial color changes occur. The filtered-world
candidate also leaves depth/MV unchanged. This independently demonstrates the
late replacement contract problem identified in the design review.

The parallax-history symptom remains unproven by these single-frame tests.
This mismatch and mixed sampling phases are concrete things to repair/test
before tuning DLSS bias masks or repeatedly resetting history.

### 4. Filtering is useful, but not sufficient

The existing target-centered, depth-aware filtered-world resolve lowers RGB MAE
on both stationary eyes. It leaves frame-006 body-owned pixels unchanged and
barely affects that frame's aggregate score because world ownership is small.
The stationary seam remains. This supports keeping the sampling improvement
as one component, not deploying it as a complete border/hand/parallax fix.

## Next implementation sequence

1. Establish verified first-person ownership and the correct projection/depth
   convention; preserve working hand behavior as a regression case, not proof
   that the current mask is correct.
2. Separate visibility reconstruction from color reconstruction. Use forward
   depth/coverage to choose a surface, then resolve color at continuous source
   coordinates without interpolating across foreground/background layers.
3. Replace unconditional overlap-wide color replacement with a validated
   per-pixel source decision. Prefer valid same-eye history where appropriate;
   use the current other eye for newly visible or demonstrably better samples.
   Do not hide disagreement with an arbitrary edge fade or unconditional blend.
4. Generate color, target-camera depth, previous correspondence and sampling
   phase from the same surface/source decision. Explicitly reject unavailable
   correspondence instead of pretending filled pixels have valid old metadata.
5. Validate raw AFW silhouette coverage, both-eye border continuity, hand/world
   separation, and transition stability. Then test warm DLSS sequences, including
   stationary parallax, with DLSS-only as the independent control.

Floating silhouette borders remain to be isolated. Point coverage and competing
foreground/background samples are candidates, but this report does not prove
the user's suggested "last few unfilled pixels" explanation. Do not enlarge
fill radii until source visibility and ownership are correct.
