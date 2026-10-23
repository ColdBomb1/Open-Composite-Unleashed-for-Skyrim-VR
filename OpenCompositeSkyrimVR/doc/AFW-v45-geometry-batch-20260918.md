# V45: batched geometry reductions and one-session comparison

V45 is deployed; live performance and visual validation are pending. The latest
measured result remains V44: 10.062163 to 7.250496 ms, 27.9430% gross rendering
savings. V45 does not claim a new saving or a theoretical maximum.

The user requested fewer separate manual runs and a larger batch of changes.
This build adds independently switchable selected-eye indexed rendering for
Effect, Water and Sky to the existing Lighting/deferred/Burley/shadow policies.
The engine's original indexed helper selects its mono draw, avoiding expansion
into a second eye. This is not a fullscreen scissor optimization. Ordinary
object instancing and indirect draws retain their original paths.

## Qualification and preservation

- Both actual bound VS/PS objects must expose the matching family-specific b7
  contract. Metadata uses the existing single private-data lookup per shader.
- The existing render-world, owner thread, main depth target, native stereo,
  supported context and no-GS gates still apply. Nonmatching or untagged pairs
  remain native, including unsupported Water permutations.
- Selected-eye projection, packed placement, and pixel eye selection follow the
  existing common VR contract. Effect/Sky retain an explicit matching eye-varying
  check even for permutations whose lighting does not consume eye data.
- Engine stereo, both b7 bindings and cached GPU stereo state restore after the
  original helper. Camera state and menu/UI paths are unchanged.
- Only the installed shader sources were overlaid. The different, dirty
  `cs-pl-vr` checkout was not built or deployed. The existing Lighting shader
  bytecode is identical for the six tested static/skinned/landscape stages.
- Grass is excluded: its installed shader already owns b7. Volumetric lighting
  remains unchanged: ApplyVolumetricLighting consumes motion-reprojected previous
  frame data, and the blur/history resource relationship is not yet proven.
  Its 12-pixel tile halos also require a separate producer/consumer proof.

## Automated session

`geometryFamilies=7` enables effects=1, water=2 and sky=4. `batch=1` with profile
mode adds the following sequence between the existing primary benchmark and
separate diagnostic trace:

| Block | Extra families over V44 policy |
|---|---|
| 0 | none |
| 1 | effects |
| 2 | water |
| 3 | sky |
| 4 | all three |
| 5 | all three |
| 6 | sky |
| 7 | water |
| 8 | effects |
| 9 | none |

Each block measures 256 eligible frames. The controls use the same patched
shaders with the corresponding family routing inactive; “V44” names the
rendering policy, not a byte-for-byte swap of the old DLL/shaders. The ten blocks
use mirrored, equally weighted means to reduce linear drift. Initial/final
100 ms of each block are excluded. Nonlinear scene changes can still bias results.

The full session has 1024 native/combined primary frames, 2560 batch frames,
and 1024 separate diagnostic frames. These are measurement lengths, not fixed
readiness delays. Shader/entrypoint changes or loading/menu interruptions restart
unfinished windows; completed primary results are retained separately. Pending
pipeline queries are discarded on a batch restart. The timer remains leased
through the batch; compute policy is released only after all requested windows.
Native stereo resumes at completion. Expected duration is about 60–90 seconds
at the previous frame rate after compilation/readiness settles.

Every arm keeps the V44 compute/shadow reductions enabled. Logs include family
mask, attempt, sequence, eye, eligible draws, issued mono draws and confirmed mono
draws. The report requires per-eye receipts and unchanged foundational policies.
Families with zero coverage are explicitly untested. A dry courtyard cannot
validate Water visually or establish its savings.

Run `tests/afw_batch_report.py INPUT_LOG BACKEND_LOG --output batch-report.json`
for primary and individual/combined results, and `tests/afw_attribution_report.py`
for the separate detailed tracing. Do not interpret this as net AFW gain:
preparation/generation are still off and blank partner-eye blocks are intentional.

## Offline validation

- Release Input DLL and test builds succeeded.
- 68 original/patched shader compilations across Effect, Water, Sky and existing
  Lighting variants; all expected contracts identified.
- Three family contracts on hardware and WARP with the D3D debug layer:
  1024 per-eye pixel comparisons each, packed stereo placement, matching varying,
  b7/stereo restoration, subsequent stereo output and asynchronous query tests.
  These use controlled geometry fixtures, not full in-game visual validation.
- Mirrored schedule, shader-change restart and completion tests passed.
- 71 Python reporting/qualification tests passed, including missing/duplicate
  receipts, wrong masks, stale attempts, unconfirmed draws, underlying policy
  changes, nonfinite timestamps, and incomplete runs.

Evidence is in `tests/artifacts/v45-geometry-batch/`. Deployment verified all 13
previous installed hashes, backed up all 12 destinations before any write
(including game/Vortex hardlinks), and verified 12 deployed plus 8 unchanged
files. Game was stopped. Only Effect/Water/Sky caches were archived: 1525/696/27
files. Other family caches remain available; changed families compile/cache once
on the next launch. No CommunityShaders or OpenVR DLL change.

Input SHA256: `85BBB6505C99287862AE5F5109CA7A6F64EBCB4ECC8F07204218B0C39F2FDED5`.
INI SHA256: `ADBF18C0C432CB6EFEA7CC127AC95029936C18E8A4EDA8657A3459EFF6409CEC`.
Backups: `build_clean_vs/afw_backups/20260918-v45-geometry-batch/`.

Next live test: after changed shaders compile, load the usual benchmark save and
hold a stable view for roughly 90 seconds. All arms switch automatically. Watch
for changes in sky, effects, water if present, and shadows; V44 shadow appearance
was not watched closely and remains visually unconfirmed. Freeze Input/OC/CS
logs and installed hashes before another launch. No new performance claim until
the primary, batch, family coverage and detailed reports have been checked.
