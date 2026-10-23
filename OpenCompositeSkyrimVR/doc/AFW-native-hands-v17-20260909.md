# AFW native hands v17: v16 did not reach the dimming producer

## User result and capture validity

The user reports hands/arms still flash during the active candidate, most noticeably in sunlight. Baseline and recovery are fine. Preserve the previously working hand/head/locomotion correction; this result does not invalidate it.

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-147492-2402011625`.

Both samples complete with 180 planes / 55,181,080 bytes each; no failure file was present. Sample 1 is sequence 2764, real eye 1; sample 2 is sequence 2951, real eye 0. These are original processing snapshots, not generated warp outputs or full native-world goals.

Audit and original stage PNGs:
`OpenCompositeSkyrimVR/tests/artifacts/v16-independent-final-audit/audit.json`.

## Direct result: the original defect is unchanged

The only nonempty recorded draw/dispatch scopes are `ISCopySubRegionCS/Dispatch` (42), `ISHDRTonemapBlendCinematic` (57), and `ISCopyDynamicFetchDisabled` (58). **No Fog scope encloses the culprit draw.** `final-draw43` still has an empty scope and observation phase `post_copy_pre_hdr`.

In both samples, draw 43 remains the original fullscreen `DrawIndexed(6,0,0)`, with effective scissors covering only the real eye. The queried original game raster has scissoring disabled. No corrected issued draw is recorded for draw 43 (`issued_observations=0`). PS/VS labels remain absent.

| Sample | Real eye | Real-eye RGB pixels changed by draw 43 | Skipped-eye RGB pixels changed | Exact measured factor model matches |
| --- | ---: | ---: | ---: | ---: |
| 1 | 1 | 262,144 | 0 | 262,144 / 262,144 |
| 2 | 0 | 262,144 | 0 | 262,144 / 262,144 |

Re-running the numerical check from `AFW-native-hands-v16-20260909.md` against this new capture again gives factor **0.8333333134651184**, 262,144 exact pixel matches and zero residual in each real-eye crop. The model multiplies captured source RGB by PS b2 float index 7 and truncates to R11G11B10 mantissas (6/6/5 bits). Skipped-eye output remains source-exact. The same fog-layout constants are present as in v15.

Thus the v16 targeting did not remove the already-measured uniform dimming asymmetry. This does not establish whether the native method differs, the draw bypasses that wrapper, or another scope/dispatch mechanism is involved. The previous fog-family source match remains evidence about the operation, **not proof of the actual runtime owner**. Do not infer a second lighting defect merely because v16 did not visibly improve the result, and do not add an inverse brightness gain.

Manifest references in both `sample-N.txt` files: scope/kind/phase 2184-2187, shader identities 2188-2191, effective/original raster 2211-2217, original return/issued count 2299-2301. Bundle completion and quota accounting are at 3343-3355.

## Hand-write coverage and same-eye color evolution

Eye 0's fixed crop contains zero captured original hand-write coverage in both samples; do not interpret its scene brightness as hand brightness. Eye 1 contains 133,106 covered pixels in sample 1 and 125,992 in sample 2. The coverage is original pixel-shader finite-write coverage, not certified final visibility or a semantic hand segmentation.

| Sample / eye / role | Covered pixels changed by draw 43 | Mean covered RGB before | Mean covered RGB after |
| --- | ---: | --- | --- |
| 1 / 1 / real | 133,106 / 133,106 | .60670, .47273, .40674 | .50337, .39212, .33632 |
| 2 / 1 / skipped | 0 / 125,992 | .56840, .44702, .38444 | .56840, .44702, .38444 |

Each row compares the same eye, frame, crop and mask before/after the original draw. These are **not aligned comparisons between the two captures**, whose hand pose/lighting may differ.

Before draw 43, post-deferred → Copy 42 t0 → Copy 42 output → draw 43 t0/destination-before are byte-exact in all four eye crops. SSS → deferred changes hand-write means by approximately +.007 per RGB channel in both eye-1 samples; it does not show the uniform 17% step isolated at draw 43.

After draw 43, changes before HDR input are small: sample 1 eyes 0/1 change 0 / 11,318 RGB pixels; sample 2 change 15,307 / 4,863, maximum difference .015625. HDR 57's actual issued draw uses original raster with scissoring disabled (`final-draw57-issued1_raster`, line 3160). HDR output → Submit changes only 0 / 3 pixels in sample 1 and 1 / 125 in sample 2, at most one RGBA8 UNORM step. Overlay 58 is unchanged and its output matches Submit byte-exact. The existing HDR transfer correction is therefore still observed; it does not correct its inconsistent input.

## Limits and reproducibility

Gap metadata remains bounded: sample 1 records 14 of 144 events, omitting 130; sample 2 records 14 of 146, omitting 132. Both have four gap image events and ten further explicit image omissions. Unknown intermediate producers are not fully traced. The fixed original-color crops also do not diagnose the separate hand-shaped distorted background in the generated warp.

The existing auditor completed successfully for both bundles:

```powershell
python OpenCompositeSkyrimVR/tests/afw_final_color_audit.py C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-147492-2402011625 OpenCompositeSkyrimVR/tests/artifacts/v16-independent-final-audit
```

The exact quantization script in the v16 notes was re-run with this directory, producing:

```text
1 0.8333333134651184 262144 0.0
2 0.8333333134651184 262144 0.0
```

No production source changes or new regression suite were run for this audit. Next-step implementation, tests and deployment receipts are to be appended separately after runtime ownership is investigated; this document does not claim a replacement fix was made.

## v17 capture-only implementation

The Fog subclass, base image-space shader and several other effects share the same Render/Dispatch/FakeDispatch implementations in the installed engine. A common function address alone does not identify the native effect. Offline `.text` disassembly is not trustworthy here because the installed executable is packed; the readable vtables and local CommonLib definitions are not enough to establish the runtime call chain. Do not broaden the Fog exemption to all users of a shared implementation.

Input v17 adds two strictly observational records to the existing two selected final-color frames:

- `TechniqueProbe` intercepts the verified `BSShader::BeginTechnique` address and ABI (`RelocationID(101341,108328)`, VR RVA `0x1365a70`), forwarding the existing original chain exactly once. It records the latest returned object's copied vtable identity, type, bounded image-space names, descriptors, result/skip flags and the actual bound PS immediately after return. Object/name reads use bounded self-process safe reads; the PS is retained through the callback and by the oracle. Only the owning immediate-context thread is observed, only while a selected final-color sample requests it; original/replayed helper work is excluded. Unsupported install is logged, not converted into a guessed rendering fix.
- The first eligible unscoped, unpredicated six-index image-domain draw after CopySubRegion and before HDR receives a caller record, capped at 24 module-basename/RVA frames. No symbols, external-process reads, network, file queries or GPU readbacks are added by that helper. Stack/module/name failures and truncation are explicit. The attempt lease is consumed **before** the walk, even if metadata budget pressure then omits its result. Repeated draws cannot repeat the expensive capture. Each selected frame resets the lease and latest technique.

These are provenance clues, **not certified draw ownership**. The manifest explicitly records `technique_owner_certified=0`, latest-returned semantics, observation index, and whether the returned PS actually matches the observed draw PS. A later CS shader replacement can make that comparison false. A stack through shared code does not by itself prove a particular subclass or virtual/direct dispatch path.

New text passes through the existing 32 KiB gap preflight / 256 KiB overall manifest limits before image staging. Technique names are bounded and control/backslash bytes escaped, so they cannot inject manifest records. No additional image planes, production shader/raster modifications, brightness constants, mask changes, cross-eye copies, warp changes, DLSS changes or Community Shaders edits. OC remains v16, including its currently unexercised Fog branch; the new observation does not enable it. Flashing and the separate background ring are still expected in this diagnostic run.

## v17 verification

- Production Input Release build succeeded (existing unrelated C4244/C4211/C4189 warnings only).
- Technique probe: **49 checks**, including actual local MinHook original forwarding, true/false returns, PS retention, invalid/string/page-boundary reads, paused/foreign-thread states, and observer/predicate failures.
- Caller probe: **2,906 checks**, including actual module/RVA recovery, exactly 24 retained frames on a deep stack, truthful truncation/unknown flags and bounded/sanitized basename handling.
- Final-color GPU integration: **941 checks each** on hardware+debug and WARP+debug. Includes repeated/nested eligible draws, per-selected-frame reset, latest PS match, absent technique, bounded names and control bytes, first-attempt omission under gap-budget pressure, no repeated walk after omission, and preserved original pixels/GPU state. Fixtures are under `C:/Users/JLWel/AppData/Local/Temp/afw-final-color-test-129304-2405496234` and `afw-final-color-test-123132-2405547375`.
- Python final-color auditor: **34 tests pass**. Independent integration and hook/ABI reviews found no deployment blocker. `git diff --check` is clean apart from line-ending notices.

These tests establish observation contracts, not identification of the real Skyrim draw; that still requires the new run.

## v17 deployment and short next capture

Verified SkyrimVR was closed. Backed up both prior DLLs, both INIs and the v16 run logs to `build_clean_vs/afw_backups/20260909-native-hands-v17-provenance/`; backup hashes match the prior deployment. Replaced **only Input** in the game and Vortex staging and verified both against the built source:

- Input v17: `B92AD3CB423136CC56488869D2C50D8A91C289880835B11BA43EF800F7250BD1`.
- OC v16 unchanged in both locations: `E591009F56D1EA4E33BCD2946E3FE64224460955F9BD9B90405396486256ADE0`.
- Both INIs unchanged: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Arm only game-root `AFWNativeHands.request` and `NativeFinalColor.request`, no HandTrail/other simultaneous request. Load the usual outdoor save, keep hands visible in the lower middle (preferably sunlight) and remain still for about **40 seconds**, then stay in gameplay until about **one minute** total and quit. Exact user timing or feeling a hitch is unnecessary. Existing warmup/baseline/candidate timing is unchanged; selected records are normally around 28/30 seconds after stable gameplay. This run does **not** need to reach the roughly 146-second recovery completion; treat its performance report as incomplete, not as an A-B-A result or a new performance benchmark. Completed capture bundles are independently valid even if the visible trial later exits early.

Next analysis: verify TechniqueProbe install and two complete samples, inspect the caller/name/descriptor/PS-match record on the actual dimming draw, then choose a narrowly verified original-pass boundary. Do not infer success from the deployed probe or repeat the unconfirmed Fog scope as established fact. No commit or push; unrelated dirty work preserved.
