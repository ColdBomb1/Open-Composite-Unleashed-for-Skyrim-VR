# AFW native-hand background-ring audit — 2026-09-09

## Later evidence changes the active-path attribution

The latest v18 run `NativeMaterial-118376-2440706609` aborted before activation
with `fog_technique_hook_unavailable`. Therefore the newest stationary sky
screenshots are **baseline AFW**, not the history-first route audited below.
Baseline's later stereo world pass can overwrite valid same-eye history across
the overlap; the native history protection at shader line 1000 is disabled.
The hand-excluded other-eye footprint can leave an island of same-eye history
against a different stereo-replaced surround, and the overlap edge can form a
vertical seam. Neither observation establishes whether pixels inside or outside
the photographed ring are the incorrect ones. UI/parallax color and geometric
depth also have different surface semantics. See
`AFW-shared-reprojection-contract-audit-20260909.md` for the broader audit.

The following native-path and old-capture observations remain useful, but must
not be used to assign this failed run's artifacts to native spatial fill. The
existing HandTrail recorder requires active native history-first and cannot
capture baseline by merely dropping its marker. Restore and verify activation
before asking whether the footprint persists in that path.

## Scope and conclusion

Read-only audit after the user confirmed that v14 fixed hand-colored trails for all tested movement. Preserve that working native-hand/color-producer path. The remaining complaint is a hand-shaped region of distorted **background**, not another colored hand. No shader, motion-compensation, binary, deployment, or capture-marker changes were made for this audit.

There is a concrete spatial approximation capable of making such a region: after validated same-eye history and current-other-eye coverage fail, the final compositor samples the first nearby hand-free history color it finds, without depth/correspondence validation. Old capture data confirms substantial hand-adjacent use of that fallback. It does **not** yet prove the remaining post-v14 ring originates there. Obtain new stage provenance before changing the working warp.

## Audited source, not the broader development branch

Line references below are to the isolated source used for the deployed build, as read on this date:

`OpenCompositeSkyrimVR/build_capture_review_source/OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp` (abbreviated `isolated ASWProvider.cpp`). The broad development copy differs and must not be substituted when interpreting this run.

| Stage | Source reference | Actual behavior |
| --- | --- | --- |
| Validated history | `isolated ASWProvider.cpp:132` | Current retained depth and current-to-previous render-camera matrix pull previous **same-eye** color. Excludes historical hand-mask taps, validates depth, and requires at least half the bilinear weight. |
| History-first dispatch | `isolated ASWProvider.cpp:241` | Writes accepted history with internal alpha=1, otherwise a gap with alpha=0, then returns before the legacy body/yaw/locomotion branches. |
| History-first eligibility | `isolated ASWProvider.cpp:3535` | Requires compatible native slots, no warp-upscaler callback, same-eye history, adjacent generations, unflipped grids, valid camera metadata, and matching previous/current VP endpoints. |
| Stereo world ownership | `isolated ASWProvider.cpp:1000` | With history-first enabled, already accepted history pixels are protected from the stereo depth winner. Other-eye world coverage fills gaps; it is not an unconditional whole-image overwrite. |
| Exact current hands | `isolated ASWProvider.cpp:641` | Runs after stereo. At mask=255, copies finite current target RGB/depth/MV at the **same pixel**. No reprojection, splat, interpolation, mask dilation, or other-eye hand reconstruction in this copy. |
| Last-resort world fill | `isolated ASWProvider.cpp:650` | Preserves accepted world pixels. For remaining gaps, tries eight directions at radii 1,2,4,8,16,32,64,128 around the history correspondence. First successful hand-free sample wins. |
| Hand-free sample | `isolated ASWProvider.cpp:107` | Bilinear history sampling excludes masked source taps and renormalizes. It does not validate the chosen background's depth or correspondence. The final fallback also copies depth from that displaced location. |

Thus a colored-hand copy can now be correct while a surrounding hole still contains repeated/displaced background texture. The mask guarantees geometric hand coverage, not exact background recovery. The visibility resolve in the isolated `OpenOVR/Compositor/AFWNativeHands.h:52` combines coverage=255 with material/final depth agreement; it does not certify final postprocess color support outside that geometry.

Two secondary candidates remain unproven: the stereo path's fitted OpenXR translation conversion (`isolated ASWProvider.cpp:3196`, fixed 27.0 depth units/metre), and a legacy source-depth rejection (`isolated ASWProvider.cpp:814`, raw depth <0.87). The latter remains even though CPU native setup sets `stereoNearThreshold=0` at line 3540. Neither justifies changing the proven hand-motion path; the old numerical evidence below does not implicate that cutoff as the principal ring cause.

## Old v11 capture: real fallback usage, not a v14 verdict

Capture: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/HandTrail-90228-2355782328`.
All four crops are 1280x1280 at origin (649,1035). Loaded with `tests/afw_hand_trail_audit.py:load`. Classify non-current-hand pixels by internal alpha: accepted after-history; newly accepted after-stereo; otherwise assigned by final fallback. These are captured stage ownership counts, not a subjective quality score.

| Sample | Outside current hand | Validated history | Stereo-filled | Final spatial fallback |
| --- | ---: | ---: | ---: | ---: |
| 0 / eye0 | 1,483,457 | 1,397,772 | 67,372 | 18,313 |
| 1 / eye1 | 1,342,089 | 1,318,916 | 17,582 | 5,591 |
| 2 / eye0 | 1,040,907 | 888,770 | 76,852 | 75,285 |
| 3 / eye1 | 1,015,615 | 876,741 | 109,004 | 29,870 |

For sample 2, 75,235 of 75,285 fallback pixels lie within the current hand-mask bounding rectangle expanded by 64 pixels, excluding the current hand. Of 65,837 pixels in `historyMask & ~targetMask`, 50,735 reach final fallback, 13,985 stereo, and 1,117 validated history. This intersection is in the captured destination coordinate grid, **not** a reprojection of the old mask; it locates an old/new hand footprint difference but does not independently establish surface correspondence.

Only 5 of sample 2's 75,285 fallback pixels have current target depth <0.87; median target depth is 0.976914. The old broad ring is therefore not explained simply by the target background crossing that near-depth cutoff. Source-side eligibility still requires separate inspection in a new capture.

Important limitation: this old capture also exposed the stale final-color producer subsequently corrected by v14. Its stage-copy contracts passed while freshness was suspicious. Do not treat its current-hand RGB as fresh native truth or present these counts as a measurement of the v14 result.

## Latest v14 receipts and missing evidence

Latest checked logs are `C:/Users/JLWel/Documents/My Games/Skyrim VR/SKSE/OCUnleashedSKSE.log` and `OpenCompositeInput.log` from Sep 9, approximately 00:12–00:14 local time.

- Native composite receipts begin at 00:12:56.201, generation 1350/count 1, and continue through count 4200 at 00:13:55.381. All **18 sampled receipts** report `historyFirst=1`; both eyes appear in the first four. There are no `historyFirst=0` receipts. Logging is first-four plus every 300 (`isolated ASWProvider.cpp:3777`), so this is not certification of every intervening frame.
- `NativeMaterial-140888-2386671484` enters retained `stereo_depth` at 00:12:56.180. Final-color samples save 1/2 at 00:13:07.197 and 2/2 at 00:13:09.211. The trial ends on quit at 00:13:56.171.
- This run captured original final-color producer stages, **not** after-history/after-stereo/after-native-hands compositor planes. No new HandTrail capture was recorded. It cannot identify which warp stage first introduced the remaining background ring.
- Capture overhead is not an isolated gameplay-performance result. Do not infer AFW steady-state cost from these diagnostic runs.

At truly identical views, masks, and depth, valid previous same-eye background should survive. A persistent stationary ring therefore particularly needs first-source attribution: already present in history RGB, rejected history, stereo fill, or spatial fill. Current source inspection alone cannot choose among those for v14.

## Next test: separate HandTrail-only run after the brightness-gap test

Do not stack heavyweight probes. Preserve the working v14 hand motion and any separately verified brightness correction. For a **subsequent fresh process**, arm only `AFWNativeHands.request` plus `NativeHandTrail.request`; do not co-arm `NativeFinalColor.request` or another full capture. This audit does not arm them.

Scheduling is explicit in isolated `DrvOpenXR/AFWHandTrailCapture.h:42`: the marker is checked once per process, even before native eligibility. Its epoch starts at the first eligible native frame; samples are due at +10,+12,+35,+37 seconds, eyes 0,1,0,1 (`:226`), with a 65-second deadline. Dropping its marker after FinalColor completes cannot arm an already-running process because `attempted_` is latched. FinalColor also schedules at +10/+12 (`OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWMaterialOracle.h:626`), so unchanged simultaneous arming collides. Safe same-run sequencing would need an explicit completion/idle handshake, not a guessed delay.

Practical user sequence: load the scene, position hands in the lower-middle view over textured ground, then hold head and hands still for roughly 40 seconds; afterward move only the hands slowly for roughly 30 seconds. Continue briefly before quitting to allow readback/writing. Exact human timing is not a requirement: classify each captured sample by its actual masks, matrices, and motion. Eligibility/writer delays can shift selection, so verify sample receipts afterward rather than assuming a timed action was captured.

The existing bundle already has the 15 image planes needed for first-source attribution: historical color/depth/mask; target color/depth/mask/MV; current-other color/depth/mask; after-history, after-stereo, after-native-hands; output depth/MV, plus shader/constants/camera metadata (`isolated ASWProvider.cpp:3696`, `:3729`, `:3760`, `:3782`). It does not request a full native world render, and target color outside the current hand mask is **not** a native goal for skipped world shading. Keep that distinction in offline comparisons.

The recorder limits one pending readback or writer, maps at most one plane per poll without blocking/Flush, and caps payload at 128 MiB/staging+CPU at 256 MiB. Initial staging allocation and copy traffic can still hitch. Its 1280-square crop also limits available reprojected source footprints: evaluate interior correspondences first and mark out-of-crop evidence unknown.

Success criterion: identify the first source of distorted background while preserving exact current hands, retained world skipping, and the observed history-first path. Only then choose a bounded visibility/fill improvement and measure its steady-state GPU cost separately.
