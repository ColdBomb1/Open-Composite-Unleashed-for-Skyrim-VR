# AFW native hands v12: final-color provenance capture

## Question and evidence

Follow-up to `AFW-native-hands-v11-20260908.md`. The completed HandTrail-90228 capture shows current hand coverage/depth paired with historical submitted RGB: all four historical-hand masks match historical color exactly; one entire target crop is identical to history while its mask/depth changes. Native copy correctness does not certify input freshness. The missing link is between retained original player shading and the original submitted color.

This build is a diagnostic, not a claimed visual fix. Main-depth-based AFW scissoring or stereo-instance reduction clipping a final image-space copy is the leading hypothesis, not yet a demonstrated live-game cause. We do not enable the second world-color render or replay a final pass to test it.

## New capture

- Opt-in files: `AFWNativeHands.request` plus `NativeFinalColor.request` in the SkyrimVR game directory. Both are consumed into the trial folder.
- Reuses the visible native-hands candidate and its existing finite lifecycle: 10 s warmup, 8 s baseline, 120 s candidate, 8 s recovery. Capture selection starts after 10 s of eligible candidate time (roughly 28 s after gameplay); the second sample waits at least another 2 s and selects the opposite real-eye parity. One bundle in flight. No exact user timing required.
- Both samples preserve AFW world skipping. The control reply remains `NativeHandsVisible`, never a full-world reference override.
- Original post-SSS and post-deferred color, original hand-write coverage, scoped final-copy source/destination before and destination after, and both original Submit color/depth are captured in corresponding 512-square lower-center crops. Crops are not resized. Mono image identity is resolved by Submit rather than inferred from AFW parity.
- Four original engine Render boundaries are observed: ISFullScreenVR, ISCopyDynamicFetchDisabled, ISCopy, ISBasicCopy. Existing wrappers are preserved and each original is called exactly once. No Community Shaders files are modified.
- Draw records include original arguments, actual reduced DII arguments, effective raster/scissors/viewports, game-requested raster/scissors when the existing OC query can certify them, shaders, t0/RT/DS identities, depth/stencil/blend state, and predication. No shader debug name is needed to identify final draws. Known SSS/deferred dispatch labels remain prerequisites for this targeted capture.
- Other post-deferred raster/compute events are metadata-only, capped at the first 48 and 64 KiB, with explicit omission counts to reserve space for the final copies. Direct resource Copy/Clear events are not hooked; source discontinuity without an observed draw must not be attributed to a particular pass.
- Hard limits: 128 MiB image payload and 256 KiB metadata per sample, 256 draw/compute events, 2048 retained identities. Failure receipts explicitly mark an incomplete bundle. No blocking GPU wait, Flush, or pipeline-state changes in this new capture mode.

OC forwards raw submitted color/depth for both eyes while the visible native-hands lease is current; Input performs no capture on unselected frames. Reconstruction/cache/warp shader behavior is unchanged.

## Validation

- Final-color GPU regression: 160 checks on hardware + D3D debug and WARP + D3D debug. Reproduces fresh deferred hand pixels versus stale clipped final output; verifies source/before/after/Submit association, opposite eye parities, original versus issued instance counts, nested observers, pre-deferred/nested engine scopes, and bounded rejection. Both samples survive 300 preceding unscoped GPU draws without losing the final-copy evidence.
- Existing oracle coverage regression: 369,122 checks.
- Native-material integration: 143,396 checks on hardware and WARP with D3D debug. Confirms final selection is allowed in the visible candidate even though the older diagnostic-phase predicate is false, baseline blocks selection, duplicate control is harmless, and neither parity requests a full world-color render.
- Native engine-hook lifecycle tests compiled against actual CommonLib VR headers and passed: unchanged arguments, exactly-once forwarding, nested scopes, callback recursion, pause, exception fail-open, and no overwriting later wrappers.
- Existing native-hand runtime shaders: 66,938 pixel checks passed on hardware and WARP with D3D debug. Historical hand-trail audit: 15 Python tests passed.
- Live behavior is still unverified. Capture frames perturb timings, so the enclosing performance report must not be treated as an isolated retention-cost measurement.

## Next run

Load the usual save and keep the hands visible near the lower center. Wait about 20 seconds, then slowly turn the headset and move the hands for approximately 30 seconds, including brief pauses. Remain in gameplay until at least one minute after loading, then quit. No need to feel a hitch or hit an exact instant. The two cropped captures are intended to find the first loss of fresh skipped-eye color, not to evaluate a new warp-quality fix.

## Deployment

Previous game/Vortex binaries and unchanged INIs verified before deployment. Backups: `build_clean_vs/afw_backups/20260908-native-hands-v12-final-color/`. OC is built only from `build_capture_review_source/OpenCompositeSkyrimVR` into `build_capture_review`; do not deploy the broad development OC build.

Deployed to both game and Vortex and hash-verified while SkyrimVR was closed:

- OC: `8D5FA4AECF6C553467A17898434503272528655198768711B0DC876BBF54E668`
- Input: `FFAD15E236B918D015B95F570846686D13B6F153A759A28C361A3F917ABF4CD3`
- Both unchanged INIs: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`

AFW/render skipping/native scene depth remain enabled; DLSS, DLAA, FSR, ASW and legacy large capture remain disabled. Only `AFWNativeHands.request` and `NativeFinalColor.request` are armed in the game root. No Community Shaders change and no commit in this turn.
