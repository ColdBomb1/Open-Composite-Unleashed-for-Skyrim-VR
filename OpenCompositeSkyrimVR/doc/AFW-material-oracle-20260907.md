# Bounded native material reference, 2026-09-07

## Why / design correction

v3 found the missing SSS and deferred composite boundary, but captured binding
identities rather than the material values needed for offline reconstruction.
Installed shader inspection shows view-space encoded normals and already-lit
irradiance in MRT0. Copying other-eye materials wholesale is not correct:
normals require basis conversion, view-dependent shading can differ, and
motion requires converting both temporal endpoints, not just a spatial offset.
Use matching camera matrices, per-eye origin adjustment, jitter and pixel grid.

Do not assume whole-world MRT reconstruction is necessary for every native hand
configuration. Installed Burley SSS rejects zero-mask neighbors; a smaller native
player path may be adequate and cheaper with some effects disabled. That needs
comparison against original native shading, not another guessed depth threshold.
It is not a general guarantee for GI, other SSS variants or transparent rendering.
The native-player producer remains unfinished. No new displayed warp is claimed.

## Capture implementation

Input `src/AFWMaterialOracle.h`, optional ABI
`OpenOVR/Compositor/AFWMaterialOracleContract.h`.

One-shot `AFWMaterialOracle.request`: two isolated fully native stereo frames,
approximately 20 and 30 seconds into uninterrupted eligible gameplay. Ordinary
AFW skipping resumes the very next frame while asynchronous readback continues.
OC independently enforces two overrides per process; failed samples consume a
token. There is no permanent world-color rendering exception. The capture is
AFW-only (no OC temporal upscaler or ASW capture), with native-depth hook capability
enabled. Simultaneous AFW request files reject. No request means no collection.

Each native frame records:

- Current main-depth eight-MRT domain, discovered from actual draws. Validate
  SSS label, t0–t4 mapping, subresources, grids and no predicate. Missing/changed
  domains reject instead of picking a later unrelated color stage.
- Full original main D24 depth before SSS (required full depth-stencil copy).
- Unscaled 1024x1024 central/lower crops in both eyes from all eight MRTs and
  the actual SSS-derived depth. Center x=.5,y=.65; record precise crop rectangles.
- All bound CS constants and D3D11.1 first/count constant ranges, including b12
  current/previous FrameBuffer views, origins and dynamic-resolution parameters.
- Corresponding original submitted color, current extracted depth and original
  motion crops, before AFW caching. Require both native eyes, matching sequence,
  depth identity and dimensions. Preserve V-flip, color space and jitter metadata.

The data is never offered to synthesis. Native current-stage/reference does not
certify perfect prior temporal history, final native player ownership/alpha,
or motion endpoints. A pre-SSS material is not final color. Material/color outside
the ROI remains unavailable, although full depth can help reject correspondences.
This diagnostic recognizes the installed deferred SSS stage; it does not make
Community Shaders mandatory for production AFW. No CS code/settings changed.
The no-CS/forward path needs separate stage validation. FinishAccumulating stays
disabled. No unrelated main-tree warp/DLSS changes are deployed.

## Cost and failure bounds

One bundle in flight (GPU readback OR CPU writer), max 48 planes and 192 MiB
payload. Conservative staging+CPU bound 384 MiB plus driver overhead; staging
is released per plane as it is read. At 5156x2578 main depth and RGBA8 final
color, payload is about 139 MiB plus small constants. No full-MRT movie/ring.
Event query DONOTFLUSH, Map DONOTWAIT, at most one CPU plane copy per game frame.
No render-thread Flush, GPU wait, shader dispatch or plane disk write. Brief
allocation/readback hitches remain possible; capture cost is not steady AFW cost.
Queries/copies preserve bindings and predication. Save completion marker only
after every plane has been written. Error writes a reason without certifying a
partial sample. Observation pauses when both samples finish or fail.

## Verification / audit

Standalone `OCUAFWMaterialOracleTests` checks byte-exact MRT/depth/stencil and
native submit tuples, stereo crops, V-flip metadata, constants, unchanged CS
bindings/predicate, two-frame ceiling, warmup/menu reset, stale/incomplete
rejection and asynchronous return to AFW. WARP/hardware with D3D11 debug layer.
Native-depth/observer regression tests remain separate.

The initial test faulted on a D3D11.1 constant-range getter with a null buffer
output. Providing/releasing the returned buffer fixed it; no failing build was
deployed. Test waits/Flush are standalone harness only.

`tests/afw_material_oracle_audit.py` checks required files, budgets, byte counts,
constant ranges and camera inverse residuals and generates original native
reference cards. It does not generate a warp or declare the camera convention
correct just because constants exist. The fixtures are not Skyrim captures.

## Next live test

Same outdoor save, AFW on / DLSS off. Keep a hand near the lower-middle of the
view, with scenery behind it. Stay roughly still for about 25 seconds; then
gently strafe and move that hand for about 15 seconds; wait 10 seconds and quit.
Exact timing/feeling a hitch is not necessary. Stop if uncomfortable. This build
records new reference data; ghost hands and the outer-edge seam are unchanged.

Deploy Input plus isolated `build_capture_review` OC, never `build_clean_vs` OC.
Keep INI byte-identical. Back up v3 DLLs/INI/logs; sync game and Vortex and verify
hashes. No commit or push is part of this capture step.

## Deployed and armed

Release Input and isolated OC builds pass. Final material suite passes 278,944
checks on WARP and hardware with the D3D11 debug layer, no warnings/errors.
Native-depth/observer regression suite passes 18,581 checks, 8,664 exact depth
pixels and 38 original draw callbacks on both with debug. Six Python format/
constant-range tests pass. Complete fixture bundle audit succeeds; its arbitrary
constant bytes intentionally do not form valid camera inverses (residual 1).
`git diff --check` passes, with existing line-ending warnings only.

Deployed with Skyrim exited; game and Vortex hashes verified:

- OC: `919A61DD6F6B6F6819AE56E3B028FDAF61D5A1CAEB07BFBF80BEE1D7EF7BA962`
- Input: `09C2798B1F867EFD7CFFD8D3DAA2517DA4064163A0A99C246A38D2BF08790005`
- INI unchanged: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`

Backup: `build_clean_vs/afw_backups/20260907-material-oracle-v1/` contains prior
OC/Input/INI and v3 Input/CS logs. All prior captures retained. The game root is
armed with only `AFWMaterialOracle.request`. Await the next user run; do not
infer in-game success from standalone fixtures. No new capture has run yet.

## Live result and offline follow-up (run completed)

The subsequently completed run is `MaterialOracle-148228-2276042406`.
Both complete 30-plane native stereo bundles saved: sequence 2248 at
17:29:02.499 and sequence 2997 at 17:29:12.511. Each payload is 145,447,440
bytes. Both native-eye parities were requested. All required plane lengths,
completion flags, budgets and finite material values pass audit. The camera
VP/inverse residuals are below 1.8e-7 and the captured grid is full resolution.
The one-shot request was consumed; no new request is armed.

See [material correspondence and conditional skin-context results](AFW-material-oracle-results-20260907.md).
This follow-up changes standalone analysis/tests only. No displayed AFW warp,
DLSS code, Community Shaders files, game/Vortex DLLs or INI was deployed/changed.
