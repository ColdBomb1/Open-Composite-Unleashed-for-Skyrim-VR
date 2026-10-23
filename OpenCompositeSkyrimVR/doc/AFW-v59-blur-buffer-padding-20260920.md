# V59: accept the installed volumetric constant-buffer allocation

V58 correctly observed the post-world blur passes but rejected their resources.
Independent rendering savings remain valid at 9.930945 -> 6.906798 ms (30.4517%
gross). See `AFW-v58-live-results-20260920.md` for the failed blur qualification.

The installed RC59 DLL and matching PDB prove a 64-byte GPU allocation for its
16-byte VLData payload. V59 changes the size check from exactly 16 bytes to at
least 16 bytes. Exact native shader identity fixes the payload layout. The
original buffer, padding and binding are preserved; only the shader is replaced
for the scoped dispatch. No shader algorithm or embedded bytecode changes.

Every other domain/group/resource check remains. A second receipt gives the
reason code, actual constant-buffer allocation, native requested groups, output
dimensions and main dimensions. Reasons: 0 none, 1 dispatch, 2 missing output,
3 output view, 4 output domain, 5 native groups, 6 missing input, 7 input view,
8 input domain, 9 missing constants, 10 undersized constants, 11 replacement.
The V3 report requires one matching resource receipt for every sampled filter,
an adequate aligned allocation, matching dimensions and native group layout.

The full-output vertical kernel, native horizontal filter, unchanged matched
V45/scene filters, V58 player-frame lifetime, V55 scene/vegetation reductions,
stereo depth and existing ABBA windows remain. Preparation/generation stay off.

## Verification

- Read-only installed DLL/PDB GUID+age and allocation/binding disassembly audit.
- New 64-byte padded fixture reproduces the old router failure before the fix.
- Release build and 151 Python tests pass after the fix. Full parser integration
  joins synthetic V59 resource receipts to frozen V58 timings and preserves
  rejection of the actual V58 result. Synthetic data is not performance evidence.
- Hardware: 431,358,759 exact pixel comparisons, 1001 checks. WARP: 6,009,383,
  825 checks. Includes 16- and 64-byte allocations with nonzero padding,
  real dispatch-hook/frame lifetime tests and shader restoration. Existing
  engine tests pass 9216 per-eye pixel comparisons on each device.

## Last standalone filter test in this cycle

Load the same outdoor save; hold one position/view for about 90 seconds after
phase switching begins, then exit normally. Watch rendered-eye lighting/fog
beyond the intentionally blank partner eye. No cache rebuild is required.

Freeze logs/settings/hashes before analysis. Run `afw_blur_report.py` and require
validV59 plus the independent primary/matched comparisons, fine attribution,
world census and current-frame filter/resource receipts. Fine timer identity
uses the ORIGINAL shader before substitution; select it by bytecode fingerprint,
not a hard-coded catalog number, because IDs can change between runs.

If the filter qualifies and improves timing, keep it. Otherwise retain native
blur and move on to actual warp generation optimization. This run already
contains the complete native/candidate comparison; do not add another standalone
filter diagnosis or redundant final rendering test absent a new material issue.

Artifacts: `tests/artifacts/v59-blur-buffer-padding/`. Rollback:
`build_clean_vs/afw_backups/20260920-v59-blur-buffer-padding/`.

## Installation verified

Both Input DLL destinations updated; 30 unchanged files and settings verified.
Both originals backed up before writing either possible hardlink.
Input SHA256: `3bc838ef6ed679746eda3daca254a9a50d0f1d1fb726f8b344c9f5d351b13f7d`. Live validation pending.
