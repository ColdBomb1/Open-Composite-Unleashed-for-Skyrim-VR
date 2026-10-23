# v22 results: menu fallback is not the performance solution

User report: menu looked normal, but opening it removed AFW's performance gains.
User explicitly rejects that tradeoff as the intended solution. Treat v22's
native-output gate as a correctness fallback/diagnostic, not completed menu
support. No additional production changes or capture requests in this audit.

## Live receipts

Installed OC is v22 `3BFA1B03760ACB3F656D4AF49042CB6CBD8BEB47BD40F22AA0DA7C91475F4B8B`;
Input remains v21 `79B912CB6EBA25C1CB6E8CDCD92828BBE0E96629CDE68EB9540B5322943C3766`.

`AFWCaptures/ParallaxAudit-143756-2482232546` completed all four samples with no
deadline expiration. Samples at 10.015/12/35/37.015 seconds, eyes 0/1/0/1,
2578-square full eyes, unscaled 1280-square crops at (649,1035). Each payload is
83,609,314 bytes (about 79.74 MiB), less than the worst-case format budget.

Input logs on 2026-09-10:

- 02:45:00.071 warmup, 02:45:10.062 priming, 02:45:18.061 active.
- 02:46:54.376 Journal Menu opened; 02:46:54.383 persistent mode waiting.
- 02:47:08.873 close; 02:47:08.932 warmup.
- 02:47:18.912 reopen; 02:47:18.916 waiting.
- 02:47:32.446 close; 02:47:32.509 warmup.
- 02:47:36.151 reopen; 02:47:36.156 waiting.

No timed diagnostic ownership or expiry. Capture was during persistent active
gameplay, before the menu. Menu reentry interrupted the later qualification
periods as designed. The reports certify state, not measured GPU savings.

## Why undoing only v22 is not a performance fix

Before v22, ordinary menus already prohibited world skipping independently at
curated `dx11compositor.cpp:399-402,1541-1548`, Input `Main.cpp:8052-8060`, and
native-hand/Fog eligibility. V22 newly avoids replacing a native menu eye with
AFW at `XrBackend.cpp:1237-1240`. Removing only that final gate would restore
warped/duplicated UI without restoring second-world-eye rendering savings.

Required architecture for ordinary **world-backed** menus:

1. Cache world RGB before UI composition; otherwise historical UI ghosts survive
   even if fresh UI is drawn afterward.
2. Keep the current already-rasterized UI for each eye.
3. Reconstruct the world with AFW, then apply current same-eye UI using its original
   screen coordinates and original blend. No scene-depth reprojection for UI.
4. Enable world skipping only with a sequence/resource/grid-valid UI layer.
   Update mirrored OC and Input gates consistently. Main/loading/resource-invalid
   and non-world presentations still need distinct fail-closed handling.
5. Acceptance requires preserving second-eye world-color suppression and measuring
   the incremental layer copy/composite cost, not just observing correct menus.

Existing OCMenuTransform exports plane/cursor/pose, not UI color. CS's menuTexture
is its own ImGui UI, not Skyrim Scaleform/HUD. Native renderer targets named
kPROJECTEDMENU/kHUDMENU/kFADERUI/kWORLDUI0..6 are candidates, not certified layers.

The existing original ISCopyDynamicFetchDisabled boundary is promising: prior v13
captures certify a full-SBS t0 source and submitted destination, no DSV/scissor,
and ONE/SRC_ALPHA blending. Empty t0 was (0,0,0,1), a neutral layer. The observed
equation is `after = sourceRGB + before * sourceAlpha`; alpha is destination
transmittance here, not ordinary opacity. Do not assume conventional source-over.
Those empty crops do not establish that all affected game/mod UI is in this pass.

If a live UI probe is needed, record two bounded original draw-time menu samples:
resource identity versus native named targets, source/view/sampler, actual
geometry/constants, viewport including depth range, blend/scissor, t0 and
destination-before/after and Submit crops for both eyes. Original calls and
render policy remain unchanged. Existing NativeFinalColor belongs to a gameplay
trial that suspends/aborts on menus; do not reuse that lifetime. A passive menu
observer must not grant native rendering/HDR/Fog exemptions.

## Parallax capture: earlier depth failure, not hand overlay corruption

Full analysis and original stage previews are in
`tests/artifacts/v22-parallax-audit/README.md`, `ownership.json`,
`depth-and-camera.json`, `previews/`, and `maps/`.

All four exact current native hand tuples pass color/depth/motion checks. Accepted
history is protected from stereo overwrite; accepted stereo world is protected
from final overwrite. Most of the ground is rejected **before stereo**:
1,362,117 / 1,377,409 / 1,351,430 / 1,404,556 pixels have usable hand-free history
but fail depth agreement. CPU reproduction matches recorded acceptance except
1/0/1/0 pixels, within floating-point implementation differences. Median
projected same-eye movement is only 0.597/0.180/0.192/0.070 pixels.

The resulting stereo stage shows repeated/stretched ground. Final approximation
fills the offset hand-shaped region. Almost all of that region had hand-free
same-eye history that was rejected on depth. A full native world goal is absent;
this is measured stage/validation attribution, not a native-goal quality score.

Two distinct depth-contract clues:

- Captured current/historical renderer view-projection matrices factor to near
  approximately 13 engine units; warp and stereo constants say 5/100000. Stereo
  linearizes using the latter. `XrHMD.cpp:92-98` takes these globals from API
  GetProjectionMatrix arguments/defaults, whereas Skyrim can build its actual
  render projection from ProjectionRaw. This is not a reliable render-pass contract.
- History-first uses the captured clip-to-clip matrix, **not** those scalar
  constants. Correcting scalars alone will not cure its depth rejection. Right-eye
  depth-complement ratios around 1.625 suggest a different retained depth encoding,
  but a near=8 hypothesis is unproven. Left-eye ratios are mixed. Do not hardcode
  13/8 or broaden tolerances to hide the mismatch.

NativeSceneDepth currently retains original qualifying depth-only draws with no
projection provenance. Utility and Lighting both use b12 per-eye view-projection
matrices at equivalent offsets despite different field names. Need actual
draw-time matrix, viewport MinDepth/MaxDepth, depth bias, resource/eye rectangle,
and write ordering to establish what produced retained depth versus final depth.
Installed fNearDistance/VRIK nearClipDistance=13 supports camera evidence but does
not certify every depth pass. Capture producer facts before selecting a conversion.

Next priorities: establish a coherent retained/history depth contract using this
capture and producer evidence; preserve native hand rendering; then isolate the
actual UI layer for performance-preserving menu/HUD composition. No more hand-mask
expansion or fill heuristics until the earlier depth inconsistency is resolved.

Offline tests: 30 world-stage tests plus 9 new depth/camera tests pass. No runtime
overhead added by the analysis. Existing v22 remains installed; no new live test
has been armed by this turn.
