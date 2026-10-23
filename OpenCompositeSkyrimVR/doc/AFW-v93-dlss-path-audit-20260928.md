# V93 accepted without DLSS; DLSS still selects the legacy AFW path

The user reports that V93 fixed the peripheral seam without DLSS. Enabling
DLSS brought the seam back and produced unexpectedly weak performance.
This is an integration gap, not a different installed binary: the current
backend and Input hashes match the V93/V88 deployment receipt exactly.

Evidence is frozen in `tests/artifacts/v93-dlss-path-audit-20260928/`.
No settings, installed binaries or request markers were changed for this audit.
The user's current settings still enable DLSS plus AFW.

## Confirmed path selection

`dx11compositor.cpp:837` (`AFWNativeRuntimeConfiguration`) explicitly excludes
DLSS, DLAA and FSR. Consequently the persistent native hands and current
world/UI boundary path are ineligible with DLSS. `ASWProvider.cpp:3387` also
rejects the native hand tuple when a warp upscaler callback exists; the same
restriction at line 4072 prevents the native-world branch from activating.
The V93 2% source color guards/feather are configured inside that branch.
The specialized history shader and queued repair depend on it as well.

The completed run confirms the result:

- NativeRuntime: enabled=1, eligible=0, active=0.
- DLSS warp upscale callback registered.
- WorldCache V92: shared=0 (copied cache; no shared pre-UI snapshots).
- RepairQueue V90: active=0 (older dense repair).
- No V93 ViewQuality, specialized native-world or native-hand-composition log.
- The legacy raster/scissor suppression does activate, so AFW is not wholly
  disabled and the log does not prove both views are always fully rendered.
- The rendered eye's existing DLSS output is reused in the established
  two-evaluation path; the reconstructed partner is upscaled separately.
  Do not claim four DLSS evaluations per stable active frame merely because
  the run initially creates four feature histories during startup.

DLSS renders 2114x2114 per eye and outputs 3644x3644 (preset=1, model K, effective
scale 0.580). A performance comparison must hold display resolution and settings
constant, include a paired native/DLSS-only control, and separate rendering,
reconstruction and upscaling costs. These logs do not supply that comparison.

## Additional rendering failure

At 05:44:59.193 Input reports `compute_policy_lost`, `computeFailed=true` and
`disabling experiment; native rendering retained`. The compute observer lost
its dispatch policy. The underlying reason has not yet been established;
do not assert that the DLSS SDK caused it. The older raster/scissor control
continues afterward. The intended early engine optimization cannot be assumed
to have contributed its accepted savings in this run.

The strict runtime reporter rejects certification: render-policy failure,
missing eye-policy receipts, and mismatched legacy runtime profile labels.
There are 192 timestamp-valid frames, but no certified saving or clean native
comparison. Preserve `runtime-profile.json` as invalid; do not loosen the
reporter to produce a success result.

## Required integration work

Route DLSS through the current AFW render-resolution world reconstruction and
explicit per-eye hands/UI boundaries. Validate color/depth/motion grid and
jitter provenance, temporal history continuity, and UI composition relative
to upscaling. Restore early engine savings only with verified observer/shader
contracts; also preserve the recent shared snapshots and queued repair.
Removing the DLSS exclusion alone would bypass deliberately unqualified
resolution/history contracts and is not a completed integration.

Future tests should combine native, DLSS-only, AFW-only and DLSS+AFW at the same
output resolution in a bounded comparison, after offline validation, to minimize
user runs. V93 without DLSS is the accepted quality baseline and rollback.
