# AFW parallax and UI audit after persistent v21

Implementation follow-up: `AFW-native-hands-v22-menu-parallax-audit-20260909.md`
records the subsequent menu fix and passive capture deployment. The diagnosis
below describes the pre-v22 state.

Diagnosis only. No production code, shaders, DLLs, configuration, or capture markers
changed. The hand path remains the user-validated v21 deployment. References to OC
below use `build_capture_review_source/OpenCompositeSkyrimVR`, not the broader
development implementation. Installed shaders are under
`C:/SteamLibrary2/steamapps/common/SkyrimVR/Data/Shaders/`.

## Confirmed code facts

1. Installed `Lighting.hlsl:2193-2195` and related landscape/PBR branches shift UV
   to a parallax ray hit. Its output structs at 338-353 have no SV_Depth, and motion
   at 4215 uses input WorldPosition/PreviousWorldPosition. AFW receives main scene
   depth separately from final submitted RGB (`dx11compositor.cpp:8060,8170,8226`).
   No live displaced-hit/correspondence field is connected to AFW.

2. Installed Lighting 4627-4632 contains a POM offset export, but it is guarded by
   `VR_STEREO_OPT`. Searches found no live declaration/definition/binding for that
   field; installed StereoBlendCS consumes only RGB and main depth. Installed
   `Data/SKSE/Plugins/CommunityShaders/SettingsUser.json:519` disables StereoBlend.
   This is an inactive leftover, not an available AFW sidecar. Installed shaders
   differ from local cs-pl-vr/package. Local CS builds do not match the installed
   DLL, so local CPU implementation is supporting evidence, not binary proof.

3. Native history-first (`ASWProvider.cpp:132-165,247`) protects accepted same-eye
   history from subsequent stereo overwrite. Geometry rejects still reach stereo
   fill and, if that fails, hand-free spatial search (`647-675`, radius 1-128).
   The latter does not establish parallax surface correspondence. The v20 sky fix
   deliberately affects clear-depth sentinel 1, not these geometric cases.

4. The native hand mask represents opaque player coverage, not all HUD/UI. Current
   pixels are copied directly only inside that mask; HUD elsewhere remains in
   world-history/final RGB without a distinct UI projection or layer depth.
   Reprojecting text at underlying scenery depth is a credible duplication risk.

5. A separate ordinary-menu gate is concretely incomplete. `ASWProvider.h:236`
   implements SetMenuOpen as a no-op. Render control disables skipping for
   isMenuOpen (`dx11compositor.cpp:393-396`) and persistent native mode suspends,
   but SetPaused at 7951 only handles main/loading menus and an ASW size mismatch.
   `XrBackend.cpp:1225-1242` can therefore replace one fully rendered ordinary-menu
   eye with baseline AFW. Fixing this should preserve native menu output and avoid
   redundant warping; it does not require another gameplay world render.

## What is not yet established

Parallax-colored pixels and mesh-depth correspondence can disagree during viewpoint
changes and cross-eye filling. That is not proof of this whole symptom, and does
not by itself explain a perfectly static identity warp: identical same-eye color,
depth and masks should be accepted unchanged. A stage capture must distinguish
rejected history, wrong stereo correspondence and spatial approximation from a
problem already present in the renderer's input.

Installed POM uses eye-local noise and FrameCount for mip/step sampling. However,
current SettingsUser Upscaling methods are NONE, periphery TAA is false, SkyrimPrefs
bUseTAA is zero, and OC temporal upscalers are off. Local CS code gates FrameCount
by temporal state. There is no present evidence that accumulating TAA/DLSS history
caused this AFW-only run; do not assume active stochastic temporal noise either.
Runtime metadata is needed to certify the installed shader permutation/constants.

Menu duplication and near-hand HUD duplication need not have the same cause. The
menu gate is actionable independently; in-game HUD may require separate ownership.
Sky success does not demonstrate correct parallax geometry or UI-layer separation.

## Next bounded work

1. Fix and regression-test ordinary-menu native-output gating, retaining the
   existing loading/resource/lifecycle fail-closed rules. No such fix is deployed
   by this audit.
2. Use a controlled parallax on/off comparison in the same scene (diagnostic, not
   a recommendation to permanently disable parallax). Include hands outside view,
   then stationary hands/HUD over that surface, followed by slow head translation.
3. Record current native target reference, previous same-eye and current opposite
   RGB/depth/masks, current camera and jitter metadata, and stage results plus
   per-pixel history validity/rejection/source ownership. Attribute the first
   divergence before tuning depth tolerance or expanding hand masks. Keep capture
   bounded; native references/readbacks are diagnostics, not production overhead.
4. Inspect the existing `ISCopyDynamicFetchDisabled` full-SBS layer boundary while
   the affected HUD is visible. Prior captures show t0, depth off, and ONE/SRC_ALPHA
   blending; they do not establish that every affected HUD/menu uses this layer.
   If confirmed, cache pre-UI world and composite current same-eye UI afterward.

If POM correspondence is the measured failure, prefer exporting it from the
existing material shading over restoring the entire second world-eye render.
Raw pixelOffset is NOT linear depth: installed ExtendedMaterials uses centered
height, scale/fade, modified tangent ray denominator and optional refraction.
Derive a declared virtual-surface/correspondence model in renderer units and keep
geometric visibility depth separate. Correct depth alone cannot create unseen
texels or exact new view-dependent shading.

Buffer storage also needs a real contract: prior captures have eight MRTs, motion
RG16_FLOAT and Masks2 R16_UNORM, so shader-declared unused channels are not free
physical storage. Do not simply enable the orphan u7 branch. An extended existing
target or dedicated supported sidecar needs binding/format/lifetime validation and
bandwidth/performance measurement before adoption. No resource layout is changed
here.
