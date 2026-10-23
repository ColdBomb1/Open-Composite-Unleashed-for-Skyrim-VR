# V101 capture failure and R2 correction

The 22:02 run (PID 110952, suffix 1254298093) failed before recording any
geometry or source-image pairs. It produced no quality or performance result.
`HandGeometryV101-110952-1254298093/failure.txt` reports
`hand_geometry_creation_metadata_missing`. Logs and both small failed capture
directories are preserved under `tests/artifacts/v101-hand-geometry/run-20260928-2202`.
Skyrim was closed and the accepted V93/V88 DLLs plus exact original INI were
restored and hash-verified at 22:05 before preparing the next build.

## Diagnosis and limits of the evidence

The original recorder applied the same mandatory creation-bytecode requirement
to VS, PS and input layout. PS was only optional classification evidence for this
geometry experiment, which intentionally does not capture pixel material inputs.
The live log shows the PS metadata pool at 134,217,620 bytes of its 128 MiB budget.
The installed cache contains 2,234 PS files totaling 163,658,284 bytes, versus
1,390 VS files totaling 8,002,012 bytes. VS has a separate 64 MiB reserve.

PS quota exhaustion is the leading explanation, not a proven identity of the
specific missing object: the original failure message omitted the draw/stage
name and discarded its partial metadata. We reproduced PS quota exhaustion
offline and verified that the old mandatory-PS check would reject it. R2 removes
that unnecessary dependency and records exact missing-object names and partial
failure state if a required input is still unavailable.

## R2 changes

- Full original VS bytecode, layout, used buffers and deformation resources
  remain mandatory. Missing VS is tested as a hard failure with a named record.
- Full PS bytecode is explicitly optional. Its presence/omission is serialized
  and audited. This does not authorize pixel-material replay or prove alpha
  coverage. Captures without PS code cannot be treated as complete pixel state.
- A compact 32-byte shader fingerprint (size, DXBC digest and FNV-64) is attached
  before the full-bytecode quota check, under its own 2 MiB reserve. It enables
  later offline cache matching; it is not a replacement for required VS code.
- Failure state records partial draw metadata and separate VS/PS/layout usage.
  The source recorder persists its first failure and logs geometry failure once.
- A hand-geometry request needs only two four-frame source bursts, at 8 and 22
  seconds. The general source recorder defaults to its original three bursts.
  The Journal step is removed for this run; the V99 Journal proof is retained.
- No runtime AFW reconstruction, material replay or render-policy change is
  implemented by this correction.

## Verification

Release backend and Input builds pass (existing compiler warnings). Final
evidence is under `tests/artifacts/v101-hand-geometry/r2/`:

- Hand recorder: 189 checks on hardware and WARP, no D3D warnings. Includes a
  deliberately exhausted PS quota, explicit omission, retained shader identity,
  preserved exact vertex inputs, and a missing mandatory VS rejection.
- Source recorder: 89,592 checks across hardware/WARP and both two/three-burst
  schedules, validating pixel/depth/frame identity, completion, failure receipts
  and state preservation. Invalid burst counts are rejected.
- World/UI boundary regression: 82,087 checks on each renderer.
- Independent geometry auditors pass both synthetic eight-frame datasets, with
  four PS omissions per dataset and exact paired-source metadata. They remain
  synthetic capture tests, not native player replay or quality certificates.

## Deployment and next run

Deploy with `tests/deploy_afw_v101.ps1 -Revision r2`. The script preserves the
initial deployment and failed-run evidence, requires the new checks, verifies
the baseline, smoke-tests the production INI parser, verifies installed hashes,
and arms the one-shot marker last. R2 receipt/backups: the `r2/` directory above.
After the run, restore with `tests/restore_afw_after_v101.ps1 -Revision r2`.

Load the outdoor save. Keep both hands and weapon visible, mostly still for
15 seconds, then slowly move/rotate them for 20 seconds and exit Skyrim. No
Journal step, blank partner eye or benchmark phases. This is native reference
capture at the existing V98 capture settings, not an AFW timing comparison.

Afterward verify both geometry `complete.txt` and source bursts, then join them
by exact controlSequence before any reconstruction experiments. Continue the
finished-real-eye -> reconstruction -> submission goal, without partner native
depth/material/post inputs. The V100 image-history feasibility branch remains
unpromoted because of visible finger/grip gaps.
