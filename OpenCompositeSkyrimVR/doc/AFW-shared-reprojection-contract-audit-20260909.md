# AFW shared reprojection contract audit — September 9, 2026

## Scope and immediate conclusion

This is a source/data audit, not a new warp experiment. No shader, DLL, setting,
or capture marker was changed. Source references below are to the deployed
isolated source tree, **not** the development copy:

- `A`: `OpenCompositeSkyrimVR/build_capture_review_source/OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp`
- `D`: `OpenCompositeSkyrimVR/build_capture_review_source/OpenCompositeSkyrimVR/OpenOVR/Compositor/dx11compositor.cpp`

Line numbers describe the tree inspected on this date.

**The newest v18 run did not activate the native-material candidate.**
`C:/Users/JLWel/Documents/My Games/Skyrim VR/SKSE/OpenCompositeInput.log:202`
records `AFW MaterialOracle stopped: fog_technique_hook_unavailable` at
15:13:01.334. The run has no `AFW NativeHands v11: COMPOSITED` receipts.
`OCUnleashedSKSE.log:557,615` instead records baseline `AFW PlayerRoute v2`
with both masks present, `bodyResolve=1`, `loco=0`, and `turn=0`. DLSS is off.

Consequently, the latest stationary hand-shaped background ghosts cannot be
attributed to the v18 native/history-first path, and that run cannot validate
its brightness correction. Startup verification is a separate prerequisite.

## Proven behavior and contract risks

### 1. Baseline stereo replaces background, not just disocclusion holes

The later forward-stereo pass runs whenever stereo is available and the ordinary
display mode is selected (`A:3749–3752`, dispatches `A:3308–3311`). Its depth
winner writes opposite-eye RGB at `A:1017–1022`. Protection for an already-valid
same-eye output exists at `A:1000`, but is enabled only by the native
history-first flag (`A:3219–3220`). Baseline does not have that protection.

Thus eligible, covered baseline pixels can replace good same-eye history across
the stereo overlap. The earlier inline gather's disocclusion restrictions
(`A:495–598`) do **not** restrict this separate later pass. Source masks also
activate the baseline body route without locomotion (`A:3244–3258,3313–3339`),
consistent with the stationary log receipts.

This supplies a credible mechanism for an overlap seam or wrong-eye appearance
near hands. It is not yet stage-level proof of the pictured artifacts.

### 2. Final RGB is not uniformly described by main scene depth

The DLSS-off color source is the final submitted game texture (`D:7969`). Main
depth is extracted separately (`D:8079–8084`) and cached with it
(`D:8377–8385`). This tuple has no distinct UI-layer depth, coverage, or
projection contract. In-game UI, transparency and view-dependent material color
are therefore not guaranteed to follow the main geometric depth underneath.

A UI symbol may be reprojected at the scenery's depth. The color of a parallax
material may correspond to a displaced texture hit rather than its underlying
mesh position. Changing source eyes can expose these differences even with
perfect mesh reprojection. A sharp overlap boundary can expose a switch between
the two source appearances.

Supporting **local source**, not proof of every installed shader variant:
`C:/Users/JLWel/Documents/GitHub/cs-pl-vr/package/Shaders/Lighting.hlsl:337–355`
declares no `SV_Depth` output. Parallax changes texture coordinates at
`:1254,1287,1429`; motion at `:3728` uses `WorldPosition` and
`PreviousWorldPosition`. This implementation does not export the displaced
parallax hit as the warp's depth/motion correspondence.

### 3. Some source changes update RGB alone

The main warp writes motion/depth at `A:606–611`. The later stereo world and
body-resolve passes write color (`A:1022` and `A:976–978`) without corresponding
output motion/depth UAV writes. A different eye/time can therefore become RGB's
owner while the output retains another correspondence's depth and motion.

That is a concrete temporal-upscaling contract risk. It does not establish the
cause of a DLSS-off artifact, nor prove that every replaced pixel is wrong.
Future fixes should select a coherent **color/depth/motion/eye/time/jitter**
tuple, not independently repair those planes.

## What the audit did not find

The examined cache flow does not demonstrate a simple eye swap or stale-slot
publication bug. Eye 0 starts the pair (`A:2957–2980`), eye 1 publishes it
(`A:3075–3083`), mask attachment follows the corresponding slot
(`A:2882–2890`, `D:8437–8449`), and AFW selects the previous same-eye partner
(`A:3141–3149`). This is source evidence, not exhaustive runtime certification.

The native path is materially different: history-first requires same eye,
adjacent generation, compatible orientation and camera metadata, including exact
previous/current VP agreement (`A:3543–3555`). Its direct current-hand composite
copies same-pixel current color, depth and motion under the native mask
(`A:641–648`). Its separate approximate history fill (`A:650–669`) should be
audited once this candidate actually runs; it cannot explain screenshots from
an aborted candidate. Current retained color **outside** the native mask is not
a freshly rendered world oracle when world-eye rendering is suppressed.

## Geometry: available data and missing validation

The stereo path uses OpenXR relative poses/FOV and an empirical translation
scale of 27 (`A:3190–3214`; another occurrence at `A:3512`). Existing gameplay
capture `HandTrail-90228-2355782328/sample-0-eye-0` reconstructs renderer
projection coefficients near `A=1.0000367`, `B=-13.000478`, `w=z`: near about
13, far about 354,000, with a precision-sensitive far estimate. Its warp
constants instead use near 5/far 100,000. This discrepancy is already recorded
in [the September 5 audit](AFW-capture-audit-20260905.md), not a newly proven
cause. The scale may partly compensate the depth mismatch. **Do not change only
near/far or only scale 27.** Startup/menu projections are not gameplay evidence.

Renderer data needed for a better contract is already accessible. Local
CommonLib declarations in `cs-pl-vr/extern/CommonLibSSE-NG/include/RE/` identify:

| Data | Existing location |
| --- | --- |
| Current/previous per-eye position adjustment | `R/RendererShadowState.h:223–229`; RSS `+0x3A4`, `+0x3BC` |
| Per-eye camera data | RSS `+0x3E0`, stride `0x250` |
| View, actual projection, actual VP | `S/State.h:19–49`; view data `+0x30`, `+0x70`, `+0xB0` |
| Unjittered VP / previous VP / projection | View data `+0x130`, `+0x170`, `+0x1B0` |
| Viewport / depth range | View data `+0x230`, `+0x240` |

Input already reads related raw RSS data in
`OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/Main.cpp:822–882`.
The existing capture record does not preserve the full per-eye adjustment tuple.

**Do not substitute a naive `otherVP * inverse(targetVP)` stereo transform.**
In the inspected older capture, RSS views have zero translation; that product
recovers an eye-FOV difference but lacks depth-dependent eye disparity. The
renderer uses a camera-relative origin convention. `posAdjust` is not an
absolute world-space camera position: observed values are small while actor
coordinates are large. `cs-pl-vr/src/Utils/Game.cpp:104–109` uses it as an eye
adjustment. Per-eye differences can cancel a common origin, but temporal changes
also require the correct common-origin displacement, basis and sign.

Likewise, the current injected temporal origin delta (`D:8112–8179`) combines
actor XY with camera Z; do not call it a certified complete head-pose transform
without measurement. Camera metadata is currently sampled at Submit
(`D:8095–8109`): verify its association with the actual world-depth producer,
rather than assuming a late UI pass cannot have changed the active camera.

## Lowest-risk next steps

1. Verify activation and receipts, then separate baseline/active comparisons.
   Do not infer candidate correctness from an aborted test.
2. Add bounded metadata at the identified world-depth producer and Submit:
   both eyes' matrices/adjustments, previous counterparts, common-origin data,
   viewport/depth range, jitter, grid, stage, eye and control sequence. Reuse
   existing captures; obtaining this metadata does not require another full
   world-eye render.
3. Validate renderer-derived stereo/temporal correspondences on stable opaque
   interiors at several depths and head orientations, with round-trip checks.
   Do not calibrate only against hand silhouettes or tune one constant in
   isolation.
4. Prefer validated same-eye history; use opposite-eye data for genuinely
   unknown, semantically compatible regions. Make each winner own the coherent
   tuple and explicit validity/source provenance. Attribute the hand ring to
   its first producing stage before changing the whole warp.
5. Identify native UI ownership and retain/composite the correct same-eye UI
   layer separately where feasible. Exact view-dependent/parallax reconstruction
   needs displaced-hit/material information or selective fresh shading; mesh
   depth alone cannot recover unseen or differently shaded color.
6. Preserve AFW's performance purpose. Measure any retained pass, bandwidth,
   metadata and selective shading costs. Avoid restoring full second-eye world
   rendering as a quality fix.

The shared contract is a useful unifying audit direction, **not proof that the
hand-shaped distortion, UI duplication, vertical border and parallax instability
all have one root cause**. Perfect warping also cannot reconstruct surfaces never
observed in either source, or new view-dependent shading, without additional
scene information or rendering.
