# AFW native hands v18: v17 provenance and brightness audit

## Important correction after the v18 user run

`NativeMaterial-118376-2440706609` aborted at 15:13:01 with
`fog_technique_hook_unavailable`, before the native candidate became active.
Its report has zero player/coverage/shadow draws and no completed sample
bundles. OC logs contain baseline `AFW PlayerRoute v2` receipts, not native
history-first composite receipts. The earlier conversational claim that this
run confirmed the brightness fix was premature: absence of flashing in the
fallback baseline does not validate v18. New sky-background hand screenshots
must be treated as baseline evidence. The v17 capture audit below remains valid.

The hook initially attached at 15:12:55 while the menu was still loading. Both
the probe and an inactive Fog lease SetFrame permanently claim their first
caller thread. A later different-thread Attach fails without incrementing the
old error counter. This is the leading startup explanation, not proven by the
old logs, which did not record the rejection branch or thread IDs. See v19 for
deferred ownership binding and explicit failure diagnostics.

## Capture validity and reproducibility

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-154572-2433412046`.

Both samples completed with 180 planes / 55,181,080 bytes each; no failure files were present. Sample 1 is sequence 2839, real world eye 0; sample 2 is sequence 3026, real world eye 1. These are original game processing snapshots, not generated AFW outputs or full native-world reference frames.

The existing auditor successfully validated both bundles and generated original stage PNGs and metrics in:
`OpenCompositeSkyrimVR/tests/artifacts/v17-independent-final-audit/audit.json`.

```powershell
python OpenCompositeSkyrimVR/tests/afw_final_color_audit.py C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-154572-2433412046 OpenCompositeSkyrimVR/tests/artifacts/v17-independent-final-audit
```

The exact factor-and-quantization script from `AFW-native-hands-v16-20260909.md`, pointed at this directory, again returns:

```text
1 0.8333333134651184 262144 0.0
2 0.8333333134651184 262144 0.0
```

This means every real-eye crop pixel exactly matches captured t0 RGB multiplied by PS b2 float index 7, followed by truncation to R11G11B10 mantissa precision. This finite-positive-value check is not a general texture encoder.

## Same-eye brightness and original hand-write coverage

The first observed gap draw remains `final-draw43`: original `DrawIndexed(6,0,0)`, empty scope, phase `post_copy_pre_hdr`. Effective scissors cover only the real eye; saved original game raster has scissoring disabled. Its original return is recorded, with no corrected issued draw observation. All 262,144 RGB pixels change in the real-eye crop; zero change in the skipped-eye crop, in both parities.

Original post-deferred → Copy 42 t0 → Copy 42 destination-after → draw 43 t0/destination-before remain byte-exact within all four eye crops. Thus this is the same localized dimming operation, not a new inference from the final display.

| Sample / eye / role | Hand-write coverage pixels | Covered pixels changed by draw 43 | Mean covered RGB before → after |
| --- | ---: | ---: | --- |
| 1 / 0 / real | 84,835 | 84,835 | .54726, .39948, .34656 → .45398, .33129, .28643 |
| 1 / 1 / skipped | 54,438 | 0 | .48594, .35180, .30567 → unchanged |
| 2 / 0 / skipped | 84,529 | 0 | .55064, .40169, .34883 → unchanged |
| 2 / 1 / real | 55,901 | 55,901 | .49191, .35738, .31101 → .40807, .29648, .25687 |

Every row compares one frame's original before/after pixels at the same eye coordinates and mask. Do not treat the rows as stereo or temporal correspondence. The mask denotes original pixel-shader finite-write coverage; it is not certified semantic segmentation or final visibility.

The earlier SSS → deferred interval has much smaller covered-pixel mean changes: eye 0 approximately +.0011 to +.0017 per RGB channel and eye 1 approximately -.00009 to -.00024, in each separate sample. These measurements neither prove identical stereo lighting nor reveal another uniform 17% step.

## New runtime provenance

Both samples retain exactly one callsite record, with 24 captured/resolved module-relative frames, record flags 0, and `attempted=1`, `retained=1`, `omitted=0`. The latest returned technique observations have indices 91 and 83 respectively. In both:

- Name: `BSImagespaceShaderISSAOCompositeFog`; original name: `ISSAOComposite`.
- Type 5, vertex/pixel descriptors `0,0`, skip-pixel flag 0, successful return.
- All four read-status fields are 1; neither name is truncated.
- Returned pixel shader matches the draw's actual bound PS (`return_ps_matches_draw=1`).
- `technique_owner_certified=0` is retained: this is a latest-returned observation plus a PS identity match, not an invented Render scope.

Shared stack entries include `SkyrimVR.exe+0xDBDE0F`, `+0x1348532`, `+0x1349B87`, then `CommunityShaders.dll+0xBC937`, followed by `SkyrimVR.exe+0x1349747` and `+0x1350273`. A further CS entry is `CommunityShaders.dll+0x2BC62D`. These RVAs are capture provenance; their semantic interpretation and exact binary/PDB mapping are a separate source investigation. The empty draw scope must not be relabeled as a successfully intercepted Fog Render call.

Manifest references in both `sample-N.txt` files: callsite header/frames 2229-2304; latest technique fields 2305-2319. Summary attempt/retention counters are 3337-3339. The name and matching PS now support tracing the actual call path that bypassed the earlier named scope, without guessing a different brightness formula.

## Later stages and limits

Named HDR is draw 55, overlay is draw 56 in this capture. HDR's actual issued original raster has scissoring disabled. Draw 43 output → HDR t1 input changes 8,463 / 1,559 RGB pixels in sample 1 eyes 0/1 and 978 / 13,926 in sample 2, with maximum difference .015625. HDR output → Submit changes 44 / 133 and 115 / 1 pixels respectively, at most one RGBA8 UNORM step. Overlay before/after is unchanged and its output matches Submit exactly in every crop. The large asymmetry is already present before HDR.

The gap remains intentionally incomplete: four image events, twelve metadata events; sample 1 records 12 of 160 events (148 omitted, 31,913 metadata bytes), sample 2 records 12 of 163 (151 omitted, 32,012 bytes). Named HDR/overlay and Submit are still captured. No claim of complete intermediate producer coverage or diagnosis of the separate warped-background ring is warranted.

This audit made no production edits and ran no new regression suite. Implementation decisions, verification and deployment receipts are to be appended after the independent call-path investigation.

## v18 implementation: one-use native Fog technique boundary

The installed CommunityShaders DLL's matching PDB identifies its observed stack entries as `VRMenuBridgeHigherCallHook::thunk` and `Deferred::Hooks::Main_RenderWorld::thunk`. The former forwards this branch unchanged. The native caller at `SkyrimVR.exe+0x1350273` is inside the separate nonvirtual `0x13501F0..0x13502A9` path (Address Library 100951), not the Fog Render, Dispatch or FakeDispatch entries previously intercepted. Its ABI is not established by the available local declarations, so v18 does **not** detour that address or disassemble the packed executable to guess it. The installed PDB build sources are not the same checkout as local `cs-pl-vr`; no Community Shaders files were changed.

Instead, the already verified `BSShader::BeginTechnique` hook now has an independent, cheap lifecycle callback. Main arms a semantic lease only in the current control frame's CopySubRegion-return to HDR-entry window, for a successful exact runtime-relocated Fog primary vtable, descriptors 0/0, no skipped PS, and a retained nonnull bound PS. Every Begin invalidates the previous token; stale outer returns cannot re-arm after nested/intervening work. The first outer draw spends the token even when its draw kind, PS, sequence or layout is rejected. Context/frame/menu/trial/Submit/window changes and observed nonempty dispatches invalidate it. Other-thread work uses atomic revocation only; owner thread releases COM references. The common draw path avoids a locked atomic exchange unless a foreign close is actually pending.

The Fog lease requires the exact native-material dispatch callbacks still active and healthy. Paused, failed or replaced dispatch observation cannot authorize a Fog transfer. Fully inactive control frames pause the technique callbacks. Shader names, bounded memory reads and caller stacks remain independent capture-only work on the two selected frames; there are no such operations on ordinary production draws.

Main uses a lease only for the observed unscoped route, retaining the existing named HDR/Fog branches. The existing OC v16 `SAOCompositeFog` classifier still checks the strict render/resource/depth/layout contract and current AFW control gates. The original draw runs exactly once with the saved game raster, then restores AFW raster/scissors. There is no synthetic brightness gain, replacement shader/constant buffer, additional world-eye render, change to hand placement, warp hole filling, DLSS, or Community Shaders.

The Oracle now records the actual `BeginTechniqueLease` issued boundary and actual issued raster in selected unscoped gap events while keeping their Render scope empty. Detail serialization is capped at 4 KiB and one attempt per gap event, with remaining-budget preflight and explicit omission counts. Four gap image events and the existing image budget remain unchanged; this is not a claim of complete intermediate producer coverage.

## Verification

- Production Input Release build succeeded; existing unrelated C4244/C4211/C4189 warnings remain.
- Technique hook: 69 checks. Fog lease: 72 checks, including successful/failed/nested/foreign-thread operations, same-PS foreign revocation, one-use PS identity and frame/window cleanup.
- NativeImageSpace plus lease GPU integration: **524,865 checks, 104 original callbacks each** on hardware+debug and WARP+debug. Both eye parities, stencil/game-scissor variants and changing original constants reproduce the fully native fixture exactly, preserve depth and PS/CB bindings, run once, and restore omitted-eye clipping for subsequent ordinary draws. This validates the contract, not yet the in-game result.
- Native scene-depth/compute observer suite: **21,535 checks each**, 8,664 exact depth pixels, 38 original callbacks, hardware+debug and WARP+debug. Includes active/wrong/replaced/paused/failed dispatch callback certification.
- Final-color Oracle: **961 checks each**, hardware+debug and WARP+debug, including truthful unscoped issued provenance and bounded metadata. Latest fixtures: `C:/Users/JLWel/AppData/Local/Temp/afw-final-color-test-129880-2436792484` and `afw-final-color-test-140336-2436797109`.
- All 22 named Render/Dispatch forwarding tests pass. Python final-color auditor: 34 tests pass. Independent lifecycle/performance/integration review found no deployment blocker. `git diff --check` has no whitespace errors (line-ending notices only).

## Deployment and next test

SkyrimVR was closed. Backed up Input v17, OC v16, both INIs and both v17 logs to `build_clean_vs/afw_backups/20260909-native-hands-v18-fog-lease/`. Replaced only Input in the game and Vortex staging, verifying both hashes:

- Input v18: `2809EC77ADF8A44F054E18726EF306DE2A4BB6082CECB11EE3D51C58440F7D7E`.
- OC v16 unchanged in both locations: `E591009F56D1EA4E33BCD2946E3FE64224460955F9BD9B90405396486256ADE0`.
- Both INIs unchanged: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Arm only `AFWNativeHands.request` and `NativeFinalColor.request`. Load the usual outdoor save; keep hands visible in sunlight near the lower middle and stay still approximately 40 seconds. Then test head movement, hand movement, strafing and thumbstick rotation; stay in gameplay for about three minutes total before quitting so baseline → active → recovery all complete. Exact timings are unnecessary. The capture itself still selects only two original-processing frames, around 28/30 seconds after stable gameplay. Do not arm HandTrail simultaneously.

The new run must verify `AFW NativeImageSpace v18 Fog lease ... issued=true`, two complete bundles, actual unscissored `BeginTechniqueLease` issued provenance and the transfer reaching the previously skipped eye. Then compare hand brightness subjectively and same-eye original before/after pixels; do not treat fixed crops as stereo/temporal alignment. Capture frames/hitches must be excluded from any performance judgment. This candidate adds omitted-eye processing for this one native fullscreen pass, so its real GPU cost still needs measurement; it does not undo world-color skipping. The separate distorted-background hand ring is not addressed by this change. No commit or push; unrelated dirty work preserved.
