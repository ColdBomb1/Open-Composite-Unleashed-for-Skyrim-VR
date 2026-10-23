# AFW native hands v14: preserve the original HDR transfer

## v13 capture result: the final-color break is localized

Capture `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-151476-2374143656` completed both samples: sequence 2845 / real eye 1 and sequence 2996 / real eye 0. Each has 73 planes and 27,834,312 payload bytes. All 16 named hooks installed without errors. Both samples saved before the later gameplay-interruption abort; no false failure receipt was produced.

In all four eye/sample crops, original post-deferred RGB, `ISCopySubRegionCS/Dispatch` t0, and its u0-after are byte-identical. This transfer preserves the freshly retained hand color.

The following `ISHDRTonemapBlendCinematic` draw43 is a full-screen DrawIndexed(6,0,0). Captured VB/IB describe the four clip-space corners and indices 0,1,2,0,2,3. It reads full-grid R11G11B10 scene color from t1 (t0 is small bloom) and writes a full-grid RGBA8 target. The original game requests scissoring disabled and a full 5156x2578 viewport. Depth testing is disabled, but the main DSV remains bound for a read-only NOT_EQUAL-255 stencil test.

AFW nevertheless enables a one-eye scissor because its raster scope follows the main DSV binding. Sample 1 has the right-half scissor; sample 2 has the left-half scissor. HDR output changes 261,733 and 259,334 real-eye pixels respectively, and **zero omitted-eye pixels** in each corresponding 512-square crop. This is not an instance-count or hand-mask alignment problem: the actual full-screen HDR transfer is clipped.

The subsequent `ISCopyDynamicFetchDisabled` draw44 is a neutral black/alpha-one overlay with ONE/SRC_ALPHA blending. Its before/after/Submit are byte-exact. HDR-after to that destination differs in only 3-156 pixels by one UNORM LSB, not a hand-sized replacement. Some processing between the scene copy and HDR is unobserved; this capture does not certify every upstream stage or all reported ghost/UI/border symptoms.

Audit outputs: `build_clean_vs/afw_eval/final-color-151476/`. The PNG stage sheets show original crop pixels; HDR has gamma applied only for display. They are not newly generated warps. Metadata intentionally omits 330/351 unscoped events; the three named transfers are captured in full within the crop budget.

## Narrow candidate fix

- New shared `AFWNativeImageSpace.h` / `OCUAFWNativeImageSpaceDrawV1` routes only original HDRTonemapBlendCinematic or Fade draws identified by the native engine scope. Six indices or a main-depth binding alone never opts a draw in.
- Input keeps these named scopes active for the whole explicit visible native-hands candidate, including after the two capture bundles finish. Baseline, menus, other passes, synthetic replays, and expired trials do not request the exception.
- OC independently requires the current visible/material lease, current control sequence and main-depth resource, enabled AFW/render skipping/native depth, matching raster-scope context, and ordinary gameplay. A missing new OC export disables the candidate instead of silently assuming correction.
- Conservative classifier requires the observed full-grid t1/RTV0/DSV formats, full viewport, small native indexed quad, original VS/PS with no GS/HS/DS, no depth writes, unchanged read-only hidden-area stencil or disabled stencil, no blend, predicate, stream output or UAV side effects. Unsupported layouts retain the ordinary AFW draw.
- Original callback runs once under the saved game raster/scissors using OC's original setter trampolines. All effective AFW raster/scissors restore immediately. No additional world draw, shader replacement, mask dilation, resource allocation/copy, depth modification, or global skip override is introduced.
- Capture records issued DrawIndexed raster state inside this exception, before restoration. Existing DrawIndexedInstanced observation remains supported.

This fixes a proven stale-color producer boundary. It does not certify perfect native hand shading, resolve every disocclusion or UI artifact, or establish DLSS compatibility. No warp algorithm, DLSS setting, or Community Shaders file changed. Both existing INIs stay unchanged.

## Performance and validation

The incremental GPU work is processing the omitted half in the existing native tone-mapping draw. Expensive second-eye world-color rendering stays skipped. CPU validation occurs only for the named candidate HDR draw, not for every world draw. No readback is added outside the existing two diagnostic samples. Live cost is not yet measured; capture readback contaminates whole-phase comparison.

GPU regression reproduces stale color with an eye-clipped full-screen draw, verifies fresh exact output in both eyes through the shared correction, exactly-once callbacks, restored clipping for the next ordinary world draw, preserved depth/stencil, and conservative rejection. Hardware and WARP use the D3D debug layer, with no warnings/errors: NativeImageSpace passes 131,289 checks / 24 original callbacks; final-color oracle passes 299 checks including issued DrawIndexed metadata; existing native-material integration passes 143,396 checks / 4 original callbacks. Native-hook lifecycle tests pass all 16 Render/Dispatch paths; Python final-color audit passes 27 tests. Export lease gates and Input observer-chain recursion were separately reviewed in source; they are not mocked by the standalone GPU fixture.

Production Input Release and isolated OC Release built successfully. OC uses only `build_capture_review_source` into `build_capture_review`; the broad development OC binary must not be deployed. Header copies are byte-identical; only the new header/include/export were added to the isolated OC source. Existing unrelated dirty changes are preserved. No commit or push this turn.

## Next run

Arm only `AFWNativeHands.request` plus `NativeFinalColor.request`. Load the save and wait about 20 seconds. With both hands visible near the lower middle, slowly turn the headset and move the hands, with brief stationary pauses. Also check strafing/thumbstick rotation afterward. Remain in gameplay about 2.5-3 minutes to let the 120-second candidate finish and return to baseline, then quit. Exact timing or a felt hitch is not required.

Success evidence: native HDR acceptance logs, captured issued game raster, fresh omitted-eye HDR/Submit hand color, and no extra hand-colored trails on headset/hand movement. Separately report whether invisible hand-shaped background ghosts, UI duplication, or outer borders persist; this fix need not explain every symptom.

## Deployment receipt

Deployed to game and Vortex staging, with SkyrimVR closed, and verified SHA256 against the built artifacts:

- OC v14: `91A320F88E53D89A5FDF4563BC3079E3A8C9F75543CE35DB77CC3CF03D5357B4`.
- Input v14: `D01D7A098FE4345CE53A14C1585A8B157765E1B74096C9778FB9AB55070ABB92`.
- Both unchanged INIs: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Previous binaries, both INIs and current logs are backed up in `build_clean_vs/afw_backups/20260908-native-hands-v14-hdr-transfer/`. Armed only `AFWNativeHands.request` and `NativeFinalColor.request` in the game directory. AFW/world skipping/native depth remain enabled, upscalers/ASW remain disabled. Live acceptance/visual improvement/performance are still unverified; this is the next user test.
