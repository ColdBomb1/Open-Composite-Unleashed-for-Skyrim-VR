# AFW v19: reliable candidate startup before shared warp investigation

## Reason for this change

Latest v18 run `NativeMaterial-118376-2440706609` installed the technique probe
in the loading/menu period, then aborted before native rendering began with
`fog_technique_hook_unavailable`. No completed capture or native hand composite
receipts exist. Do not count the user's absence of flashing as confirmation of
v18, or attribute the newest sky/background ring screenshots to history-first.

Both BasicTechniqueProbe::Attach and even inactive TechniqueLease::SetFrame
claim their initial caller thread. The old Attach false result conflated sticky
failure, different context, and different caller thread. Context was retained
for process lifetime and no replacement was observed. Startup-thread migration
is plausible, not proven; the new code records the actual failure if repeated.

## Scoped implementation

NativeMaterialTrial::TechniqueHooksReady permits only live visible/final-color
trials in uninterrupted actual gameplay, after the ten-second warmup, in
Baseline/StereoDepth/Diagnostics. Main gates BOTH initial hook attachment and
lease SetFrame; SetFrame now follows successful attachment. Other phases
pause/reset without claiming ownership. Baseline binds the caller but keeps the
Fog window inactive. Ownership never migrates, and foreign work still revokes
permission. Later runtime thread migration still fails closed.

TechniqueProbe exposes a read-only per-caller attachment result with exact
rejection name, caller/owner, requested/retained context, installed/failed/error
state and callback publication flags. Rejection is recorded before Pause. Main
logs the first successful gameplay attachment and any failure together with
phase, sequence and Fog-lease owner. No GPU-state getter, image readback or
additional per-draw diagnostic was introduced. The Fog one-use matching,
strict OC pass classifier, original draw forwarding and shader math are unchanged.

## Shared issue under investigation

The baseline world stereo pass overwrites reliable same-eye color across the
stereo overlap. Excluded other-eye hand coverage can leave a differently sourced
background island. Final color also contains UI and view-dependent material
shading absent from main geometry depth, and some later stereo color writes do
not update output depth/MV. These are concrete design risks, not proof of one
root cause for every photographed artifact. Do not add mask dilation, a brightness
gain, a guessed global stereo offset or unconditional baseline history protection
without validating its source correspondences.

The design direction is validated same-eye history first, stereo only where
needed, coherent color/depth/motion ownership, and exact per-eye render-space
geometry. UI and parallax require explicit surface information. This does not
require restoring full second-eye world shading. Detailed evidence and missing
camera fields are in `AFW-shared-reprojection-contract-audit-20260909.md`.

## Next runtime evidence

After tests, deploy only Input; retain the isolated OC v16 binary and AFW-only
INI. Arm `AFWNativeHands.request` plus `NativeHandTrail.request`, not FinalColor
or another image probe. This existing recorder snapshots history/stereo/final
native-hand stages without requesting a full native world frame. It cannot
capture baseline, and target RGB outside retained hands is not a native goal.

Load the outdoor scene. Hold hands in the lower-middle against the sky, leaving
space on both sides, and stay still about 40 seconds. Then slowly move hands for
about 30 seconds. Test head movement, strafing, and turning afterward; remain
in gameplay roughly three minutes before quitting. Human timing need not be
exact: actual stage metadata and completed receipts determine sample validity.

Acceptance requires successful gameplay-bound Attach, issued Fog-lease draws,
native historyFirst=1 receipts, and completed HandTrail bundles. Inspect failures
before interpreting any visual result. The capture can hitch and is not a valid
steady-state GPU benchmark. It adds no new GPU capture workload over the
existing HandTrail request; only one recorder is armed.

## Verification and deployment receipts

- Production Input Release build passed (existing unrelated C4244/C4211/C4189 warnings).
- TechniqueProbe: 94 checks; Fog lease: 77. Includes exact foreign-thread rejection,
  same-owner resume, context mismatch and sticky failure diagnostics.
- NativeMaterial: 143,524 checks / four original callbacks on both WARP+debug and
  hardware+debug, including all 128 startup readiness combinations.
- NativeImageSpace: 524,865 checks / 104 original callbacks on each driver+debug.
- NativeSceneDepth/Compute: 21,535 checks / 8,664 exact depth pixels / 38 original
  callbacks on each driver+debug. Rendering contracts and fail-closed behavior pass.
- Independent startup/lifecycle review found no blocking ordering regression.
  Runtime Setup-thread stability still requires verification. `git diff --check`
  reported no whitespace errors (pre-existing line-ending notices).

SkyrimVR was closed before deployment. Backups of Input v18 from both paths,
game OC v16, both INIs, and the failed v18 logs are in
`build_clean_vs/afw_backups/20260909-native-hands-v19-gameplay-ownership/`.
Every backup was hash-compared before updating Input.

- Input v19, both game/Vortex: `BA73E92A75F023F8965422A90FDDA1AD17F9E67C084C1D046132F74A6D47E0CE`.
- OC v16 unchanged, both: `E591009F56D1EA4E33BCD2946E3FE64224460955F9BD9B90405396486256ADE0`.
- INIs unchanged, both: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`.

Vortex's game/staging Input files are NTFS hard links (`fsutil hardlink list`
verified both names). Copying the first path updated both, so the deployment
script's second-path old-version guard stopped; subsequent independent checks
verified both already equal the new build. No retry/extra overwrite was needed.

Armed only `AFWNativeHands.request` and `NativeHandTrail.request` for the next fresh
process. No shader/DLSS/CS changes, commits, or pushes. All unrelated dirty work
is preserved. Actual in-game success is still pending this run.

## Completed runtime follow-up

The subsequent run attached successfully on the gameplay owner thread, issued
the Fog lease, activated native history-first composition, and completed all four
HandTrail samples. Journal Menu entry later aborted the remaining timing trial;
the capture is valid but is not a completed steady-state performance comparison.
The user reported no hand-brightness flashing, with the hand-shaped background
distortion still present. See `AFW-native-hands-v20-sky-history-20260909.md` for
the captured rejection diagnosis, exact GPU replay, and narrow follow-up fix.
