# V101 R2 live capture and animated geometry reconstruction

The 22:16 run succeeded. Eight original player-geometry bundles (200 draw calls)
join sixteen source-eye frames by exact controlSequence. The world/UI separation
audit passes for both gameplay bursts. No third menu burst was expected.

The accepted V93 backend, V88 Input DLLs (game and Vortex), and exact pre-test INI
were restored and hash-verified at 22:18:39 -04:00. The one-shot marker is consumed
and has not been rearmed. Everything below is offline work, not a new live AFW
implementation, headset quality acceptance, or performance result.

## Evidence

Run root: `tests/artifacts/v101-hand-geometry/run-20260928-2216/`.
Raw capture suffix: `113820-1255109781` under the game's `AFWCaptures` folder.
The geometry prefix is `HandGeometryV101`; the paired source prefix is
`SourceInputsV98`. The run root preserves logs and the deployment receipt;
`raw/` preserves hard links to the captures and their hashes.

Authoritative results:

- `geometry-audit/`, `source-audit/`: complete live data and frame join.
- `geometry-hardware-r2/`, `geometry-warp-r2/`: original vertex-only shape replay.
- `geometry-report-hardware-r3/`: native-reference depth/coverage comparison.
- `world-inputs/`, `world-hardware/`, `world-report/`: prior source-only image warp
  on this same run. This baseline is not accepted V93 runtime rendering.
- `separated-world-inputs/`, `separated-world-hardware/`: world reconstruction
  with current player pixels excluded, ready for a separate geometry layer.
- `color-inputs-final/`, `composite-inputs-final/`: explicitly separated allowed
  GPU inputs and camera parameters. Native partner images are CPU references.
- `composite-hardware-final/`, `composite-warp-final/`: final geometry color and
  GPU world/player composition. Both consume the same reconstructed world data.
- `color-report-final/`, `composite-report-final/`, `verification-final/`:
  independent CPU scoring, composition checks, and rejected-input tests.
- `offline-final/`: frozen implementation, executable, and evidence manifest.

Initial `geometry-hardware/` and `geometry-warp/` incorrectly selected the right
physical eye through a base-instance offset and are rejected intermediates.
Initial `color-hardware/` failed D3D shader signature linkage validation and is
also rejected. The `r2` color version predates depth slope/viewport handling.
The `r3` color version predates the restored two-percent color guard. Final
results retain that guard; it did not reduce displayed player coverage here.

## Implemented proof

`OCUAFWHandGeometryReplay` loads original VS bytecode, layouts, vertex/index
buffers, and exact vertex constant buffers. It validates the captured shader's
physical-eye override and renders one instance into an isolated eye target.
No original pixel material shaders, textures, native target depth, or native
target player masks are GPU inputs. Required vertex resources and stage output
semantics are checked; unsupported inputs fail instead of silently approximating.

The three captured shader variants expose current and previous animated world
positions as POSITION1/2. Their bone pivots and per-eye view-projection matrices
match the source metadata. The preparer checks these for every draw. Current
positions project into the finished real source eye; previous positions project
into the previous real frame of the target eye. Rigid weapon transforms and
skinned hand/body transforms use the same interface.

A small replacement pixel shader reconstructs color. It first accepts current
real-eye samples with matching player ownership and depth; otherwise it tries
the previous real eye at the exact previous animated position. Bilinear taps
are individually depth/mask validated. Depth is evaluated on the triangle at
each source pixel, with the captured viewport depth range, so steep fingers and
blade surfaces do not lose valid taps simply because their depth varies across
a pixel. Derivatives are evaluated before divergent visibility tests. Both
sources retain a two-percent edge exclusion. Unknown pixels remain explicit.

World reconstruction can now exclude the current source player mask. The GPU
then combines reconstructed world depth with geometry-generated player depth.
Foreground world occludes the player where observed; missing player color does
not become background seen through the hand. An independent CPU equation checks
every output pixel without providing native target data to the GPU.

This is geometry assistance within reconstruction, not a second native hand
material/post-processing chain. It still executes vertex processing and texture
sampling for the generated eye; that cost must be measured in a runtime adapter.

## Results and limits

Original vertex-only depth replay matches 5,784,297 of 5,785,401 captured player
pixels within absolute depth 1e-5. Four lack shape, and 1,100 differ in depth.
Isolated and packed stereo are not bit-identical: there are twelve coverage
differences and 1,378 depth differences above that threshold on common coverage.
Raw maximum depth differences include silhouette/overlapping-surface changes;
do not describe the entire replay as exact native rasterization.

The color comparison uses the last frame in each burst, both target eyes:

| Capture/eye | Player pixels | Image-warp unknown | Geometry unknown | Geometry known RGB MAE (0-255) |
| --- | ---: | ---: | ---: | ---: |
| Still / 0 | 224,918 | 9,763 | 67 | 2.220 |
| Still / 1 | 332,371 | 9,854 | 218 | 1.760 |
| Moving / 0 | 269,799 | 4,263 | 64 | 1.236 |
| Moving / 1 | 649,136 | 6,212 | 512 | 1.327 |

Across 1,476,224 player pixels, unresolved color falls from 30,092 to 861
(97.1% reduction; 0.058% remains unknown). This is a coverage result, not a speed
increase. Current real color supplies 1,426,643 pixels; animated history supplies
48,720. A current-only control of the earlier sampler leaves 54,698 unknown,
confirming that exact shape alone cannot recover self-occluded color.

Full GPU composition leaves 860 unknown player pixels plus one wrong-depth
player pixel. It improves player wrong-or-missing depth from 99,874 to 861.
Outside the player mask, wrong-or-missing depth falls from 566,878 to 564,060;
unknown count rises slightly, from 169,290 to 169,386. The inspected hand/grip
gaps are much smaller. Foliage and other disocclusion gaps remain clearly visible
when unknowns are displayed magenta. This is not a complete quality pass.

Validation:

- Hardware and WARP geometry/color/composite runs pass with no D3D debug warnings.
- Hardware/WARP world regressions pass 1,287,493 synthetic checks, including new
  current-player exclusion and existing moving-history/sky checks.
- Current/native-target poison files are ignored; all sixteen output planes
  match the unpoisoned run byte-for-byte.
- Mismatched geometry/source sequence and missing required VS are rejected.
- Hardware/WARP common color MAE is below 0.03/255 per case; coverage differs at
  71-174 pixels per expanded eye. Neither cross-device nor native equality is
  claimed.

The contact sheets in `color-report-final/` use a native background for CPU-only
hand scoring and are not complete reconstructed images. `composite-report-final/`
shows the actual whole-scene reconstruction, including unresolved world pixels.

## Remaining work

No additional headset capture is needed for the immediate offline work. Resolve
the remaining world/foliage gaps and establish bounded temporal behavior from
the existing source bursts. Preserve the separate V99 Journal producer proof.
Current data covers only observed player lighting with these hands and weapon;
it does not establish alpha-tested/translucent materials or all equipment.

Implement a live geometry producer with resource lifetime/state preservation,
without synchronous readback or the offline tool's per-draw allocation and shader
creation. Verify that a genuinely single-eye draw list still supplies the needed
player geometry; this native stereo reference capture alone does not prove it.
Then integrate source-only world/player/UI reconstruction and remove the old
partner native depth/material dependencies under explicit readiness checks.

Keep the expanded canvas in the performance budget. The captured 3830x2758
source has 1.61939 times the pixels of a displayed 2554x2554 eye. Merely replacing
two ordinary eye images with that source removes about 19.0% of pixel area before
reconstruction cost; that is arithmetic, not a frame-time ceiling or speed claim.
Exact animated history may permit a smaller source canvas, but that needs a
coverage/culling proof rather than raising the near-depth bound blindly.

Only after runtime quality is established compare settled native, accepted AFW,
and new AFW at the same displayed resolution, including source rendering,
geometry assistance, reconstruction, state/copies, UI and OpenXR submission.
DLSS remains deferred.
