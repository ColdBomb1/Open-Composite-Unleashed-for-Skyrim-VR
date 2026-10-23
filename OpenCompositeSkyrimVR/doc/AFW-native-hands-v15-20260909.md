# AFW native hands v15: trace the pre-HDR brightness gap

## Confirmed v14 result

User reports no more hand-colored ghosts during headset or hand motion. Locomotion, thumbstick rotation, head motion, and hand motion look correct. Remaining symptoms are alternating hand brightness and a distorted hand-shaped background region. Preserve v14's working motion and original HDR transfer; do not treat these remaining symptoms as evidence the motion correction failed.

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/NativeMaterial-140888-2386671484`. Both samples completed: sequence 2822 / real eye 1 and sequence 2973 / real eye 0, 73 planes and 27,834,312 bytes each. Original hand coverage is 111,395 / 9,983 pixels in sample 1 eyes 0/1 and 130,726 / 6,191 in sample 2. Quit interrupted the candidate later, after both saves; this is not a failed capture. No full candidate/recovery performance comparison is available.

Observed original HDR issue now uses the saved game raster with scissoring disabled. All 262,144 pixels update in each eye crop after HDR. The subsequent neutral black/alpha-one `ISCopyDynamicFetchDisabled` overlay changes nothing and matches Submit. This supports the user's report that stale hand-colored motion trails are fixed.

## Measured upstream asymmetry

In both parities, post-deferred, `ISCopySubRegionCS/Dispatch` t0 and its destination-after are byte-exact. Between that copy's output and the subsequent HDR t1 input:

| Sample / eye | Role | Changed RGB pixels | Changed hand-coverage pixels | Median RGB ratios |
| --- | --- | ---: | ---: | --- |
| 1 / 0 | Omitted world eye | 2,437 | 2,388 / 111,395 | 1, 1, 1 |
| 1 / 1 | Real world eye | 262,144 | 9,983 / 9,983 | .8300, .8295, .8254 |
| 2 / 0 | Real world eye | 262,144 | 130,726 / 130,726 | .8300, .8295, .8254 |
| 2 / 1 | Omitted world eye | 147 | 119 / 6,191 | 1, 1, 1 |

These are **same-eye, same-crop, same-frame** interval comparisons, not correspondence inferred between eyes. Copy output and HDR input are different resources. Every captured real-eye hand pixel receives the approximately 17% dimming, whereas the omitted-eye image changes only slightly (maximum absolute RGB change .015625). Actual HDR b2 constants are identical across the two samples. This identifies an inconsistent upstream processing interval, not its exact producer or the entirety of the perceptual flicker.

The native `ISCopyScaleBias` and `ISCopyGrayScale` methods are narrow candidates for observation, not established causes. Installed CS sources do not provide their native pixel implementation. Do not apply a guessed .83 gain or change the HDR formula.

Updated `tests/afw_final_color_audit.py` reports this copy-to-HDR interval automatically, checks matching resource grids/formats/crops, preserves resource identities and phase vs shader-scope distinctions, and never synthesizes warp pixels. Audit and original-pixel stage PNGs are in `build_clean_vs/afw_eval/final-color-140888/`. They are not the generated AFW image or a full native-world goal.

## Capture-only follow-up

- Add the two verified native Render/Dispatch scopes, bringing the scope wrapper total from 16 to 20. Forward each original exactly once; no new rendering exception.
- Keep the existing bounded early-unscoped trace. Open a separate one-shot observation window after `ISCopySubRegionCS` returns, and close it at the next named HDR entry.
- Reserve up to 16 unscoped events / 32 KiB of metadata and at most four eligible full-grid image events in this interval. Unknown shaders keep an empty scope and an explicit `post_copy_pre_hdr` phase. Quota misses are recorded as omissions, not invented provenance.
- Capture cropped original inputs and destination before/after, with bound constants and geometry for eligible draws. Preflight extra image metadata/payload before staging; retain the overall 128 MiB / 512-plane / 256 KiB manifest ceilings and headroom for named passes and Submit.
- Two opposite-parity samples only, asynchronous bounded readback, no full second-eye world render and no per-frame readback outside those samples.

OC v14, AFW warp calculations, hand masks, HDR correction, DLSS settings, game INI and Community Shaders stay unchanged. Only Input capture instrumentation is updated.

## Background distortion is a separate follow-up

See `AFW-native-hand-ring-audit-20260909.md`. Current shader source and older stage captures implicate unvalidated spatial background filling around old hand silhouettes. Latest sampled logs show history-first composition active; the current final-color capture does not contain the generated warp stages, so it cannot attribute this remaining ring definitively.

Do not arm `NativeHandTrail.request` together with `NativeFinalColor.request`: their early sample schedules overlap. Complete this brightness-gap run first, then use a separate HandTrail-only run to compare after-history, after-stereo and after-native-hands output. Do not modify the proven motion or apply more mask dilation on the strength of a stale capture.

## Next user run

With only `AFWNativeHands.request` and `NativeFinalColor.request` armed: load the usual save, keep hands visible near the lower middle of the view and stand still for about 40 seconds. Then gently move the hands/head, and remain in gameplay for about one minute total before quitting. Exact timing and feeling a hitch are unnecessary. This is a diagnostic run; brightness and ring artifacts are expected to remain until their producers are verified. A full 2.5-minute candidate/recovery run is optional, not needed to collect these two samples.

## Verification / deployment

Production Input Release build passed (existing unrelated C4244/C4211/C4189 warnings remain). Final-color GPU regression passes 790 checks on both hardware+debug and WARP+debug; non-final material regression passes 279,003 checks on both. All 20 native Render/Dispatch hook lifecycle paths pass. Python final-color auditor passes 34 tests and successfully reads the new GPU gap fixtures. The existing NativeImageSpace regression also passes 131,289 checks / 24 original callbacks in its default WARP mode. Independent source review found no blocking capture budget or state-mutation issue.

With SkyrimVR closed, deployed Input to both game and Vortex staging and verified each against the built binary:

- Input v15 SHA256: `9A38887598B27F3061B7A9711F5E8C0E864AD955076E65009F3BEDADFD9879B1`.
- OC v14 unchanged: `91A320F88E53D89A5FDF4563BC3079E3A8C9F75543CE35DB77CC3CF03D5357B4`.
- Both INIs unchanged: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Previous Input v14 / OC v14, both INIs and prior-run logs backed up in `build_clean_vs/afw_backups/20260909-native-hands-v15-pre-hdr-trace/`. Armed only `AFWNativeHands.request` and `NativeFinalColor.request`. No `NativeHandTrail.request` or other capture marker is armed. No new warp/motion/rendering correction was deployed; brightness and background ring remain unresolved pending the next capture. No commit or push this turn; unrelated dirty work preserved.
