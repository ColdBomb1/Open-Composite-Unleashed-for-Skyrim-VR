# V57: exact-output vertical volumetric blur

V56 measured 31.8275% gross rendering savings and approximately half the observed
world index work. Its independent GPU attribution passes; its helper/mono census
labels are invalid. See `AFW-v56-live-results-20260920.md` for the bounded issued-
work recovery and retained shader mapping.

## Change

Replace only the audited vertical volumetric-lighting blur, during primary,
coverage, and fine candidate blocks, with a 16x16 tiled five-tap implementation.
Adjacent lanes access adjacent columns instead of the native one-column groups.
The full two-eye output, depth discontinuity test, coefficients, arithmetic
order, min-only edge clamping, and original constant/input/output bindings are
preserved. This optimizes retained filter overhead; it is not further eye work
elimination or a claimed 35% result. Horizontal blur remains native because its
local alternative was not consistently faster.

The native shader must match an embedded reference byte for byte. Qualification
also requires an immediate context, no class instances, original group layout,
full main-sized single-sample scalar float output, matching non-aliasing inputs,
and the original 16-byte b1 layout. An unsupported shader/domain stays native.
The original compute shader is restored after every replacement dispatch.
Resource bindings and native constants are not edited or read back.

Replacement shaders compile during the DLL build and are embedded in the DLL.
There is no runtime shader compilation, timer-based readiness, cache reset, or
loose shader replacement. Shader creation contributes to the existing epoch.

V55 scene/vegetation and compute reductions remain. Native stereo depth and its
occlusion consumers remain. The matched V45/scene window keeps native filters in
both arms. Other windows keep native/scene/scene/native order. AFW preparation
and generation remain off for this gross savings experiment.

WorldWork V2 fixes the V56 census label defect. Scene-owned helper entry does not
imply mono; actual scene lease state or a legacy EyeScope does. Existing raw V56
logs are never relabeled as trustworthy lease receipts.

## Verification

- Release build passes. Build-time compiler output matches the tested bytecode.
- Hardware: 431,347,072 pixel comparisons including native controls; 886 checks.
  WARP: 5,997,696 pixel comparisons; 710 checks. R16/R32 outputs, tiny/odd/full
  dimensions, threshold/flat/discontinuous depth, image/seam edges, and modified
  min-clamp constants agree byte for byte with independently frozen native DXBC.
- Routing tests cover exact/modified bytecode, invalid dispatch/domain, native
  controls, resource bindings and shader restoration.
- Existing hardware/WARP tests: 9216 per-eye pixels, 549 binding checks, 23 census
  checks each; native/retained/mono scene helper labeling regression checks pass.
- 148 Python tests pass. Full report integration uses frozen V56 timings with
  explicitly synthetic V2 census/blur receipts, not V57 performance evidence.

Local timings vary and do not establish an in-game benefit. Fine GPU timers name
the original bound shader before routing: its candidate cost includes the tiled
replacement and routing overhead. The validator joins both filter receipts to
GPU/controller frame identities, checks native/changed group formulas and full
pixel coverage, and verifies that the matched comparison kept original filters.

## Next live test

Load the same outdoor save and keep one position/view for about 90 seconds after
phase changes begin, then exit normally. No cache rebuild is needed. Watch for
lighting/fog changes in the rendered eye beyond the intentional blank partner.
The duration collects balanced samples, not readiness.

Freeze logs/settings/installed hashes, then use `afw_blur_report.py` with the
Input and backend logs. Require primary/matched comparison, fine compute
partition, V2 world census, and blur routing validations. Evaluate total render
time and the original vertical shader's candidate timing together. Do not
promote the kernel merely because its group count is lower; all pixels remain.

Artifacts: `tests/artifacts/v57-volumetric-blur/`. Installation receipt and exact
DLL hash are recorded there. Rollback: `build_clean_vs/afw_backups/20260920-v57-volumetric-blur/`.

## Installation verified

4 destinations updated (Input DLL and INI, game and Vortex owner); 28 unchanged
file hashes plus SettingsUser.json verified. Originals backed up before writing
either hardlinked destination. No cache invalidation.

Input SHA256: `0d5d012c0d4302e12dd7c17524ac19054bfb248aec6c1229fe6c28eae87d118b`.
Live validation remains pending.

## Live result recorded

V57 blur replacement never executed. Independent timing and V2 census pass;
blur validation fails. See `AFW-v57-live-results-20260920.md`. The original
failed report is preserved. V58 corrects the lifetime and receipt boundaries.
