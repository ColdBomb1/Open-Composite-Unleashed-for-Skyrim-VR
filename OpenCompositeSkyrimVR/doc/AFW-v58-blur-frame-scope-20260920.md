# V58: keep blur routing valid after world rendering

V57 never executed the replacement filter. Its independent primary comparison
still passes at 9.955879 -> 6.956614 ms (30.1256% gross savings). See
`AFW-v57-live-results-20260920.md`; original failed report is preserved.

## Change and boundaries

Use the previously audited native player-view entry at RVA 5b9330 as a lifetime
boundary for exact blur replacement. Verify its full installation byte pattern
and preserve all arguments and its existing function chain. No coarse profiler
or native timer ownership is enabled by this wrapper.

Player entry clears all old policy before early passes; the world hook binds
context, sequence, eye, candidate and filter-enabled state after backend policy
selection. Each tagged dispatch checks current game/query validity, backend
identity and bound context. The lifetime persists after world return, and is
revoked at player return, recursive entry, or a duplicate world bind. Compute
shader state is restored immediately after dispatch. Deferred/Burley and shadow
eye reductions keep their world-only scope.

Receipts freeze phase/attempt/policy in the world hook, accumulate boundary and
routing counts, then log at player return outside the dispatch timing scope.
They distinguish world, after-world, before-world, identity rejection and
outside-player observations. The validator requires one qualified dispatch per
axis, correct full output coverage, replacement only where enabled, restored
shader, valid frame binding and a closed lifetime. Missing observations fail.

Only the exact vertical five-tap blur is replaced. Both eyes' full output and
original bindings remain; horizontal stays native. Matched V45/scene windows
retain both original filters. V55 scene/vegetation, stereo depth, existing ABBA
windows and V57 world census remain. AFW preparation/generation stay off.

## Verification

Release build and 150 Python tests pass. Actual D3D dispatch-hook tests exercise
post-world and in-world routing, native and matched controls, wrong sequence,
eye and candidate, invalid query, player return, pre-world dispatch, new player
entry with the previous backend sequence, missing targets and duplicate world
binding. Profiler callbacks see the original shader before policy and after
restoration, exactly once; output agrees byte for byte with native DXBC.

Hardware: 431,358,759 pixel comparisons, 1001 checks. WARP: 6,009,383 pixel
comparisons, 825 checks. Existing scene/state/census tests pass on both devices:
9216 eye-pixel comparisons, 549 binding checks and 23 census checks per device.
Full report integration uses frozen V57 timing with explicitly synthetic V58
receipts, and also verifies that the actual V57 failed routing remains invalid.
Synthetic data and local GPU timings are not in-game V58 performance evidence.

## Next live test

Load the same outdoor save, hold one position/view for about 90 seconds after
phase changes begin, then exit normally. Watch rendered-eye lighting/fog beyond
the intentional blank partner. No shader cache rebuild is needed.

Freeze logs/settings/hashes using `tests/capture_afw_run.py`, then run
`tests/afw_blur_report.py` and require validV58: primary/matched timing, fine
attribution, V2 world census and both blur receipts. Fine timers identify the
original bound shader before routing, so vertical candidate timing includes the
replacement. Evaluate that timing and total rendering together.

Artifacts: `tests/artifacts/v58-blur-frame-scope/`. Rollback:
`build_clean_vs/afw_backups/20260920-v58-blur-frame-scope/`.

Budget one corrected filter run and one final best-configuration comparison,
with an extra only for failed validation, before moving to warp generation
optimization. Do not expand into another long series of minor render probes.

## Installation verified

Both Input DLL destinations updated; 30 unchanged files and settings verified.
Both originals backed up before writing either possible hardlink.
Input SHA256: `af35274da40b6013365a5b437fe537f325fc72f04cfb7a55d7ae1b59efbf2991`. Live validation pending.

## Live result recorded

V58 frame lifetime passes, but filter resources are rejected and replacement
never executes. Independent timing/census pass. Installed DLL audit proves a
64-byte allocation rejected by the 16-byte equality check. See
`AFW-v58-live-results-20260920.md`; V59 corrects this check.
