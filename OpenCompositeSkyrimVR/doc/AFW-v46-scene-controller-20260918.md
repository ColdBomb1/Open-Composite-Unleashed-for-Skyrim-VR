# V46 — engine scene control experiment

User direction: make the engine render one selected eye at a higher level,
alternate that eye, and measure the remaining cost. Do not continue adding
individual shader-family suppression tests. V45 measured 30.2670% gross render
savings, but did not establish a ceiling. Its blank partner presentation also
prevented a reliable visual assessment of all scene features.

## Verified boundary correction

The proposed post-resolve dispatcher alone does **not** enclose the opaque
world. The loaded executable and its constructor/vtable establish two phases:

- Main world accumulator pointer: RVA `34859e0`; constructed by `1308080`,
  installing vtable `18fd880` into the object.
- `12ff050` sets camera data and calls slot `2A` (`13092f0`). Its normal render
  mode routes to `13093a0`, containing the CS-wrapped opaque batch.
- Main world subsequently re-enables stereo, then `12ff0e0` dispatches slot
  `2B` (`1309360`), which routes later groups through `13099c0`.
- The native state update at `dc2e70` selects **input layouts**, including
  instance-data stepping, using the stereo flag. Dirty bit `400` must be set
  on each transition. A reduced object instance count alone is insufficient.
- Correct object-instanced helper entry is `dbdf60`; `dbdf90` is internal.
  That helper and other audited helpers test stereo after the state update.

Reproducible offline evidence: `tests/afw_scene_boundary_audit.py` and
`tests/artifacts/v46-scene-eye/{audit.json,boundaries.txt}`. This uses the saved
loaded code, not protected on-disk executable instructions. Runtime installation
also checks the two native entries and both vtable targets before enabling.

## Implemented experiment

`AFWSceneEye.h` holds a native mono lease across consecutive compatible state
updates inside either world accumulator phase. `AFWEngineEye.h` hooks the
shared state update, preserves the installed CS chain, and checks the actual
bound VS/PS pair and main depth target after that chain finishes. It then sets
native mono and refreshes native state/layout when needed. Engine draw helpers
choose the mono operation themselves. The old two helper wrappers remain as
profiling boundaries; they do not suppress draws while scene mode is selected.

The existing shader contract selects the physical eye and keeps packed render
target placement. Both camera slots and temporal camera data remain intact.
No shader source or shader cache is changed for V46.

An incompatible shader pair, geometry shader, external shader/target binding,
compute dispatch, nested accumulator, or scope exit releases the lease. Native
stereo and saved b7 bindings are restored without overwriting newer external
bindings. The compute guard covers both direct and indirect dispatch and is
independent of diagnostic observers. Context/thread, sequence/eye, entrypoint,
and shader-pair checks bound ownership. Failed checks revoke the experiment.

**This is not yet a complete one-eye frame.** Only shader pairs carrying the
existing selected-eye contract can enter mono. Grass, Utility and other
unsupported routes retain native rendering. Shared preparation, non-scene
work, and remaining compute/postprocessing are not eliminated by this switch.
V45's deferred, Burley and shadow policies remain constant. Their coverage and
the scene controller's actual reach must be demonstrated in the live logs.

## One-session comparison

`sceneScope=1`, `profile=1`, `attribution=0`, `batch=0`:

1. Native / scene / scene / native, 256 qualifying frames per block.
2. V45 / scene / scene / V45, another four 256-frame blocks.
3. Release to native rendering after completion.

Both comparisons exclude AFW preparation/generation. Existing alternating
blank-partner presentation remains. Compilation/control interruptions restart
incomplete comparisons, not a fixed startup timer. The second comparison
isolates the controller's incremental effect under the same view and settings.

Logs include both accumulator entries, rejected scopes, qualified/retained
state updates, transitions, and first observed indexed/instanced draw receipts
per update. These are not counts of all objects or pixels. Existing GPU render,
submit, pipeline work and world CPU measurements remain available.

Analyze with `tests/afw_scene_eye_report.py INPUT_LOG BACKEND_LOG --output REPORT`.
It requires both eyes, both scene phases, native mono receipts, constant compute
policies, stable attempts/shaders, and unique published GPU serials. Coarse-clock
collisions are allowed only when matching sample multiplicities agree. No
theoretical maximum or production AFW net gain is inferred.

## Offline validation and deployment

- Release build passes; existing Main.cpp warnings remain.
- 82 Python tests pass, including eight new measurement-validation cases.
- Hardware and WARP pass all four shader-family fixtures: 6,144 physical-eye
  pixel comparisons each, persistent scopes, retained stereo, compute
  interruptions, restoration and three distinct object instances with native
  stereo/mono input-data stepping. Eight runs total.
- Menu/compute observer tests pass 49,222 checks on each driver, including the
  new direct/indirect restoration guard surviving observer suspension.

Deployment script verifies all 20 V45 installed file hashes and that the game
is stopped. It backs up all four destinations before writing the game and
Vortex Input DLL/INI pairs. Sixteen control files, including all shaders,
CommunityShaders.dll, OpenVR and opencomposite.ini, must remain unchanged.
Backup: `build_clean_vs/afw_backups/20260918-v46-scene-eye`.
Exact outcome/hashes are recorded in `tests/artifacts/v46-scene-eye/deployment.json`.

**Live measurement completed September 18.** Both scene phases/eyes were
exercised, but the matched comparison found no incremental improvement over
V45 (7.298116 -> 7.340223 ms). PS invocations rose 29.5563%, with essentially
unchanged VS work and no live object-instanced mono receipts. Investigate the
coverage/state regression before promoting the controller. Visual correctness
is unconfirmed. See [V46 live results](AFW-v46-live-results-20260918.md).
