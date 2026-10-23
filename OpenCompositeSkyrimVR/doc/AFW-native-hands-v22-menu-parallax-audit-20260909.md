# v22: native menu output and passive parallax stage capture

Follow-up implementation to `AFW-parallax-and-ui-audit-20260909.md`.
No parallax/material/depth/motion-vector/warp shader changes. Keep the
user-validated v21 persistent native-hand rendering and v20 clear-depth history
fix. This is a diagnostic step, not a claim that the parallax issue is fixed.

## Menu correctness change

`AFWMenuGate.h` tracks menu state before the render-skip decision and again before
final eye-output selection. `OCBridge_IsAFWMenuOpen` reads the existing bridge;
an unavailable bridge fails closed to native output. The gate applies only to
AFW and does not change ASW pause/injection behavior.

- While an ordinary menu is open, do not substitute an AFW image for either
  current native eye. Skipping was already prohibited in the menu render policy.
- After closing, require two complete fresh native cache publications before
  allowing reconstruction. Stale/repeated/missing cache publications, late menu
  openings, interrupted sessions, and incomplete frames cannot satisfy recovery.
- Existing general recovery then validates two reconstructions with skipping off;
  normal world-render skipping resumes afterward. This small transition-only cost
  adds no full world-eye render to steady-state gameplay.
- A menu opening after the current frame's skip decision can still inherit a
  partially skipped world for that one transition frame. It must not certify
  native recovery. Subsequent open-menu frames render and submit native stereo.

This addresses ordinary menus. It does **not** establish separate ownership or
projection for small in-game HUD elements over parallax backgrounds.

## Passive recorder

New marker: `NativeParallaxAudit.request`, armed only before launch. It deliberately
does not match Input's render-policy diagnostic discovery. Input remains in
persistent mode rather than entering a timed native-hand trial. Original
`NativeHandTrail.request` behavior is unchanged. Both markers together cause an
explicit conflict receipt and consume neither.

Uses the existing recorder and native/history-first eligibility, with no new
runtime shader, texture plane, or request for a full native world-eye render:

- `AFWCaptures/ParallaxAudit-<pid>-<ticks>` output.
- Four samples at 10/12/35/37 seconds from the first eligible native frame, eyes
  0/1/0/1. Deadline 65 seconds, no sample bursts after delayed readback.
- Unscaled maximum 1280 by 1280 crop centered horizontally and at 65% image height.
  Keep hands/arms and affected background in this lower-middle region. Hiding all
  player geometry can remove eligibility; no sample is promised in that case.
- Existing history/target/opposite-eye color, depth, masks; target motion;
  after-history, after-stereo, after-native-hands; output depth and motion;
  camera matrices, frame facts, exact shader strings and constants.
- One bundle/writer at a time, 128 MiB payload / 256 MiB staging+CPU limit.
  Typical full crop payload is approximately 117 MiB. Four bundles are a bounded
  diagnostic disk/readback cost, not a representative FPS benchmark. No Flush or
  blocking GPU Map; at most one nonblocking plane Map per Poll.
- `passive_persistent=1` identifies the requested observer profile; actual native
  history-first execution must still be verified from frame facts/constants and
  Input logs. There is no timed fallback to baseline in persistent mode.

Target RGB outside the native-hand mask is retained/skipped world data, **not a
native world goal**. Do not score it as ground truth. Off-crop donors remain
unknown. This first capture attributes the bad pixels to an actual pipeline
stage; further correspondence/native-reference capture may still be necessary.

## Offline audit

`tests/afw_world_stage_audit.py` reads recorded coverage alpha and validated native
tuples to classify history, opposite-eye fill, current native hands, and final
spatial-fill-or-unresolved. It checks protection/copy invariants, format
quantization, constants, same-grid metadata, and native tuple validity.

It does not infer ownership from RGB similarity, invent a native goal, claim an
exact spatial donor, or infer detailed history-rejection reasons from alpha.
Ownership PNGs are measured maps, not generated warp images.

Example after the run (replace capture directory with the actual receipt):

```powershell
python OpenCompositeSkyrimVR/tests/afw_world_stage_audit.py <capture-directory> --output <report.json> --maps <map-directory>
```

Four v19 pre-sky-fix samples passed the offline audit as regression fixtures;
they are not evidence of v22 live parallax quality.

## Verification

- Menu gate lifecycle/output tests: 229 checks.
- Legacy + passive capture hardware/debug and WARP/debug: 1,890 checks each,
  no debug warnings/errors.
- Actual Input marker-discovery/core integration hardware/debug and WARP/debug:
  887 checks each, no debug warnings/errors. Passive marker preserved and no
  diagnostic ownership/timer/performance callbacks; legacy marker still owns
  diagnostics. Test-only Input edit; no Input production DLL change.
- Current curated native-hand shader tests: 67,434 pixel checks on each of
  hardware/debug and WARP/debug.
- Persistent runtime source-wiring Python: 12 tests. New offline audit: 30 tests.
- Curated `build_capture_review` Release OCOVR built successfully. Existing
  unrelated macro redefinition/type-conversion warnings remain.

## Deployment and rollback

Verified game and Vortex `openvr_api.dll` SHA256:
`3BFA1B03760ACB3F656D4AF49042CB6CBD8BEB47BD40F22AA0DA7C91475F4B8B`.

Input remains v21 SHA256:
`79B912CB6EBA25C1CB6E8CDCD92828BBE0E96629CDE68EB9540B5322943C3766`.

Both INIs unchanged SHA256:
`2940DA0B691DD00471B5901F89003B1CBDE2E8E64FD27D42B3D190C76D035CF3`.
AFW render skipping/native scene depth/native hands enabled; DLSS/DLAA/FSR/ASW off.
No Community Shaders settings or material shaders changed.

Backup directory:
`OpenCompositeSkyrimVR/build_clean_vs/afw_backups/20260909-native-hands-v22-menu-parallax-audit`.
Contains verified game/Vortex v21 DLLs and INIs plus pre-test v21 logs. Prior OC
SHA256 is `CF74975E4E23C7785AC57E1B107CF29F435F27F8E4AB91494E88605158343EF7`.

Only `C:/SteamLibrary2/steamapps/common/SkyrimVR/NativeParallaxAudit.request` is armed.
Do not add `AFWNativeHands.request`, `NativeHandTrail.request`, or another timed
diagnostic request for this run. No commit or push in this step.

## Next live test

1. Load the known parallax scene. Keep hands/arms visible against the affected
   textured surface, lower-middle of the view, with background visible around them.
2. Hold head, hands and character still for about 90 seconds. No exact phase
   timings are needed. Avoid menus during the capture; leave parallax enabled.
3. After that, open/close the problematic inventory/menu and check whether its
   duplicated/offset image remains. Persistent hands requalify after closing
   (10-second warmup plus 8-second priming); this is not timed trial expiry.
4. Quit and report completion plus menu observations.

Await live results before changing parallax math, history rejection, masks,
resource formats, or UI composition.
