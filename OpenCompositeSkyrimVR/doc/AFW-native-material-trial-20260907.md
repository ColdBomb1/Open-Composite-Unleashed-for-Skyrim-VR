# Native player materials through the original pipeline: bounded v1 trial

The completed v1-v3 runs and follow-up v4 stage capture are documented in
[native material results](AFW-native-material-results-20260907.md).
v1 captured both bundles but issued no new player-material draws; do not treat
the original deployment below as a successful in-game shading result.
v3 now proves original player-material callbacks execute; v4 keeps that draw
policy and adds bounded post-SSS/post-deferred checkpoints. The v1 details below
are historical; use the results document for current gates and deployment.

## Purpose and limits

This implements the next step after the material-oracle/Burley experiments:
retain original player material draws in the omitted eye while keeping world
color rendering skipped, then capture the game's original downstream output.
It is NOT a finished native layer, new displayed warp, native goal frame,
complete player-visibility certificate, HUD fix or DLSS integration.

The original player's shader, alpha discard, transforms, instances, depth test,
predication, material inputs and downstream shading run unchanged. No other-eye
color is painted onto the hands, no forward color splat, replacement material
shader or whole-world G-buffer reconstruction is introduced. No Community
Shaders code or installed shader is modified. This bounded first candidate
supports the observed eight-MRT deferred renderer; unsupported forward/no-CS,
alpha or different material layouts fail closed rather than becoming mandatory
CS dependencies in ordinary AFW.

The existing native-layer consumer stays OFF. Alpha/HUD separation, player-free
world repair, exact coverage, history endpoints and coherent temporal inputs
still need their own implementation. Existing ghost hands/outer seams can remain
visible during this producer test. Upstream material/depth changes can also
affect existing downstream consumers; do not promise identical displayed pixels.

## Important correction made before deployment

The previous raw-player capture's original blend states show RGB-only writes
for MRT3 albedo and MRT5 reflectance. Their alpha is inherited, not rewritten by
the player draw. A blanket zero-clear would invent alpha and potentially change
the skin diffusion inputs. That initial implementation was discarded before
deployment.

Instead, a bounded observer records the game's actual completed full
ClearRenderTargetView calls. All eight current resource identities must have a
matching current control sequence/context and an unpredicated single-subresource
clear. Original clear colors, including alpha, are retained and recorded.
ClearRenderTargetView initializes the entire view despite AFW's raster scissor;
there is NO additional clearing pass. Missing/unobserved/partial/unsupported
clears are unavailable, not assumed zero or borrowed from last frame. Strong
resource references prevent recycled addresses being treated as old evidence.

## Runtime gates

- One `AFWNativeMaterial.request` per process; any other AFW request conflicts.
- Existing AFW + render skip + native-depth capability must be enabled; DLSS,
  DLAA, FSR and ASW capture are disabled for eligibility.
- Live main-depth identity, control sequence and immediate context must agree.
- Original main-depth clear to far=1 and at least one retained scene Utility
  depth draw in THIS frame are prerequisites. This is necessary, not proof the
  prepass covers every world surface.
- Live player first-/third-person ancestry from BodyProbe, not cached IB counts
  or recycled render-target IDs, identifies the selected geometry.
- First candidate only admits original IndexedInstanced draws with two
  instances and start-instance zero, matching the six proven opaque draws.
- Exactly the observed eight MRT formats/full double-wide grid, writable
  material channels, no blending/A2C, original non-null PS, depth EQUAL/read-only
  or LESS/LEQUAL/writable, no stencil, SO or OM UAV side effects.
- OC independently checks its current AFW raster scope and bounded lease.
  Existing legacy FP-stencil injection is rejected rather than silently changed.
- Only original raster/scissor state is temporarily restored around the
  original draw callback; original count/offset/instances execute exactly once.
  The ordinary AFW state is restored immediately. Shared world skip bits do not
  change. Rejected draws follow ordinary AFW behavior exactly once.
- Same-frame material target changes are rejected by the OC epoch lock.
- No native-layer Ready/ReadyEmpty status is published by this experiment.

## Schedule and cost

Seconds are automatic eligible-gameplay time, not a precise user stopwatch:

| Time | Work |
| --- | --- |
| 0–10 s | Warmup / discover original clear and draw entry variants |
| 10–18 s | Ordinary AFW baseline |
| 18–26 s | Stereo scene depth + original player material draws |
| 26–34 s | Ordinary AFW recovery baseline |
| 34–50 s | Candidate active; capture at approximately 36 and 44 s |
| After 50 s | Ordinary AFW; finish pending asynchronous file writes |

GPU timing uses the already-completed backend frame queries. It includes the
additional depth, player work and their original downstream effects, plus
classifier overhead, not just private hand replay time. Baseline includes the
same installed observation hooks. Capture readback happens after timing phases.
`benchmark_player_draws` must be positive before interpreting the B interval as
a player-path measurement. DepthTrial's older `gpu_cost_comparison_available`
field alone is insufficient: it only checks depth execution/sample counts.

One capture bundle in flight, two total, existing 192 MiB payload ceiling and
one-plane/frame nonblocking readback/background writing. No waits/Flush in the
live path. OC also limits material leases to 3,600 control frames / 60 seconds
from the first grant, without granting any full-world-color frame overrides.
An interruption after warmup or an observer/capture failure aborts the trial.

## Captured output and interpretation

`SkyrimVR/AFWCaptures/NativeMaterial-<pid>-<tick>/` contains `performance.txt`
and two material bundles in the existing oracle format. Each contains both
eye material crops, full native main depth, actual SSS-input depth, all bound
CS constant buffers, and pre-AFW-cache submitted color/depth/original motion.
Submit VP matrix values are now serialized when valid, rather than just a flag.

Only the real source eye is labeled native (`native_eye_bits=1<<source_eye`).
The omitted eye is a native-player/omitted-world CANDIDATE, not the native goal.
Metadata explicitly says `NOT_native_goal`, `candidate_player_materials=1`,
`full_world_color_frames_limit=0` and `production_input=0`. The existing native
stereo oracle audit correctly rejects these bundles; do not relabel them to
make that audit run. A candidate-aware audit/preview must preserve this role.

Before evaluating hands, inspect per-eye candidate player/depth draw counts
and `candidate_clear_values_verified`; zeros do not certify empty hands. Actual
game clear values are saved per MRT. Capture has no exact native omitted-eye
goal for the same instant and no measured final-shading equality yet.

## Verification before the user test

`OCUAFWNativeMaterialTests`: hardware and WARP, D3D debug, 36,469 checks each.
Exact eight-MRT bytes under original RGB-only blend masks, preserved initialized
alpha, original PS cutout holes, both AFW parities, native prepass depth unchanged,
raster/scissor/predicate restoration, exactly-once original draw and actual
hooked clear callbacks. Negative gates include nonplayer, wrong sequence,
missing depth/clears, incomplete MRTs/channel writes, null PS, stale/predicated
clears, same-frame domain/eye change and independent OC lease caps. No D3D
warning/error. These are synthetic routing fixtures, not proof of live shading.

MaterialOracle candidate mode: 278,947 checks on hardware and WARP debug;
byte-exact saved inputs, bounded asynchronous lifecycle, candidate-vs-goal
metadata and 36/44 second selection. NativeSceneDepth: 18,581 checks, 8,664 exact
depth pixels, 38 original callbacks, both debug devices. Existing native oracle
mode also tested. OC isolated build and SKSE Release build succeed; only existing
unrelated Input warnings remain.

## Test instructions

Load the same outdoor save. Keep one hand clearly visible near the center/lower
center, comfortably forward (not filling the whole view), with the same scene
behind it. Hold head/body/hand roughly still for about 40 seconds. Then slowly
move that hand around for about 10 seconds without locomotion/joystick turning.
Wait another 15 seconds and quit. Exact timing is not required. Capture is
automatic; no deliberate hitch is required or expected. Quit early if the
experimental rendering is uncomfortable. This tests production/shading/cost,
not whether the displayed ghost-hand repair is complete.

Deploy only the new isolated OC `build_capture_review/bin/Release/vrclient_x64.dll`
plus Input `build/vs/Release/OpenCompositeInput.dll`, matching game and Vortex
copies. Do NOT deploy unrelated `build_clean_vs` warp/depth/DLSS changes.
INI remains the already-verified AFW-on / temporal-upscalers-off configuration.
No git commit or push is included in this checkpoint.

## Deployed / armed checkpoint

Deployed September 7, 2026 after the final hardware/WARP native-material tests
and hardware native/candidate material-oracle tests passed. Game and Vortex DLL
copies were verified byte-identical to their build outputs:

- OC isolated build SHA256: `60956BFEF18826A7D4F821E5B0D97F9A4518998A5F8948DBDCC4BCB318044275`
- Input SHA256: `A6001179A43B3C5765512DDD77D7FAA60BBA9829FC678281DCE68872F29186C6`
- Unchanged INI SHA256: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`

Pre-deployment DLLs, INI and Input log are saved under
`build_clean_vs/afw_backups/20260907-native-material-v1/` (backup directory only;
the OC binary deployed was NOT built in build_clean_vs). The expected root OC
log did not exist; no OC log was backed up. The initial backup command stopped
on that missing log before any deployed DLL was changed; deployment resumed
only after checking all baseline and backup hashes.

`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWNativeMaterial.request` is armed.
Next action is the user run above, then inspect the new NativeMaterial capture
folder, actual candidate execution/clear values, downstream shading and cost.
Do not treat this checkpoint as a demonstrated in-game visual repair.
