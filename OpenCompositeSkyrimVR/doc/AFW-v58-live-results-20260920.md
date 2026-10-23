# V58 live results: frame lifetime passes, buffer qualification fails

Capture: `tests/artifacts/v58-live-blur-20260920-162926/`. All 32 installed file
hashes and settings match; 125 deployment evidence files verified. Original
logs, parser snapshot and failed report are preserved.

Primary rendering: **9.930945 -> 6.906798 ms**, saving 3.024146 ms / **30.4517%**.
Including submission: 9.978445 -> 6.958261 ms (30.2671%). Matched V45/scene
rendering: 7.212998 -> 6.940632 ms (0.272366 ms / 3.7760%). Both independent
comparisons pass with AFW preparation and generation off. Fine attribution and
the V2 world census also pass, with 48 balanced frames each.

The V58 lifetime correction works: tagged horizontal/vertical blur dispatches
are observed once each, after world rendering, inside the player-view lifetime.
Frame binding, sequence/eye/policy identity, scope closure and shader restoration
pass. There are no before-world or outside-player observations in the matched
timing receipts. Each router call is rejected; replacements remain zero.

Vertical original kernel (fingerprint 17888290037557654665): 0.184107 -> 0.203733
ms, 24 entries per arm. Horizontal (5802724819210256739): 0.094336 -> 0.098731 ms,
24 per arm. These are native kernels in both arms, not replacement timings.
The approximately 30% gross saving is independently valid; V58 blur benefit is
unmeasured, and the combined V58 report correctly fails.

## Installed-build cause and bounded correction

The installed RC59 DLL's matching PDB identifies VolumetricLighting::SetupResources
at RVA 400730 and SetDimensionsCB at 3ff270. Disassembly shows a dynamic constant
buffer with ByteWidth=64 and binding at b1. PDB and exact shader reflection show
a 16-byte payload. V58 requires ByteWidth==16, so it rejects this padded buffer.
The previous local test used exact-size allocations and missed that distinction.

The read-only audit in `tests/artifacts/v59-blur-buffer-padding/` verifies the
DLL/PDB GUID and age and records both hashes and disassembly. A 64-byte padded
fixture reproduces V58's rejection before the fix. The trace did not identify
individual resource gates, so further live incompatibilities are not excluded.

V59 accepts allocations large enough for the exact shader's payload while
preserving the original buffer and all other resource guards. It adds specific
rejection reasons and observed buffer/dispatch dimensions. The next run includes
the complete native/candidate comparison. Keep the filter only if it qualifies
and improves timing; otherwise retain native blur and move to warp generation.
Do not expand into more standalone blur qualification runs for this cycle.
