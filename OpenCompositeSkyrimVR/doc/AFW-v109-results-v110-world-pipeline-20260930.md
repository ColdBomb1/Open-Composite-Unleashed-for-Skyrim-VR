# V109 results and V110 selected world pipeline

V109 completed 4029 frames on September 30 at 10:18:06 -04:00. Source eyes
were 2015/2014, world/player history 4027, and player/UI frames 4029. It retained
473097927 selected animated vertices from 87595 original player Lighting draws.
The matching player prepass issued 28205 selected original draws / 224759325
per-instance indices or vertices. One menu reset and 64 frames after reset were
recorded, with no STOPPED receipt. The user reported that white flashing was
gone; hands alternated visible/invisible as expected in the displayed native
diagnostic. This supports the depth/Lighting mismatch explanation for V108.
The exact former white-output pass is still inferred rather than image-captured.

The latest logged component median was 1.1100 ms at frame 3840 / 1920 samples.
Completion has 2014 samples and no final median. These are extra offscreen
consumer costs, not a total frame-time or AFW savings comparison.

Four matching deployed hashes, runtime logs and the result are archived in
`tests/artifacts/v109-selected-player-depth/run-20260930-1018`. The accepted V93
backend, V88 Input in game and Vortex, and exact prior INI were restored and
verified at 10:23:55 -04:00 before work continued.

V110 connects native engine selection to the same armed upcoming frame as the
player producer. This control is independent of the old AFW render-skip flag;
it does not enable the old warp path. The marker enables three changes together:

- Audited world color accumulators/helpers, including Grass/DistantTree, use
  the existing native mono state and input-layout controller.
- Audited original world Utility/DistantTree prepass draws use that same eye.
  Qualification uses exact registered main-depth identity, writable D24,
  LESS_EQUAL without stencil, the full rectangular packed viewport, and any
  original MRTs on that grid. The old square-grid depth predicate is unchanged.
- Original tagged deferred-composite dispatches reduce their group domain to
  the selected eye. The old runtime still retains partner player lighting;
  this new source-only policy no longer has that dependency.

Player Utility/Lighting keep their separate original-instance/SO producer and
are excluded from the engine's mono input-layout lease. Current projected UI
keeps its two original eye draws and remains a separate consumer layer.
Unsupported shader pairs, shared shadows, other Utility/lighting and original
postprocessing remain native. This is audited stage reduction, not proof that
the entire pipeline is single eye. The reconstructed partner stays offscreen;
native XR may display an incomplete/flickering partner during this test.

The native player-view boundary now joins exactly one depth invocation and one
world invocation to the armed sequence/eye. It qualifies RT binding hooks after
the backend's gameplay installation, including before the prepass. A completed
receipt requires state restoration and no failure. The backend also requires
nonzero confirmed world/depth work and reduced deferred groups in each counted
frame, and both physical eyes before completion. Missing work stops the test
explicitly. Startup without a completed player frame is bounded to 600 observed
attempts; no fixed readiness timer is introduced. Menu/STOPPED/completion cancel
the producer, withdrawing world selection together with player selection.

The existing geometry ABI is unchanged. A separate 80-byte pipeline receipt
export reports actual work and frame restoration. Standalone engine tests now
compile the production scope helpers directly from `AFWEngineEyeScope.h`; those
helpers were moved verbatim, without behavior changes, out of native hook setup.

Local evidence is in `tests/artifacts/v110-finished-pipeline/local-validation`:

- Hardware/WARP: real installed opaque, alpha, skinned Utility and object
  instanced DistantTree shaders on a 64x48 packed grid; exact selected depth
  and original float MRT output; empty partner; engine eye/CB/layout lease
  restoration, registered-target rejection, frame identity/reset/reprime.
- Selected player prepass tests still pass, including original single issuance,
  ranged CB restoration and armed-frame queries before/after world publication.
- Engine scope tests: 9216 per-eye comparisons per device, six original compiled
  Lighting shader contracts, mono/native restoration and subsequent stereo.
  Scope color pixels in this test are synthetic, not full Skyrim materials.
- Deferred GPU tests: 2820105 checks / 2819880 exact output components per
  device, eleven shader variants, both eyes, padding, rectangular large grids,
  actual public dispatch routing and state restoration.
- Binding tests: 554 checks / 61 callbacks per device, including late backend
  hook chains and rejection of a genuinely lost hook.
- Input/backend Release builds pass. Consumer shader bytecode is reused.
  Installed shader sources/cache and EngineEye INI are unchanged. V109 original
  player deformation/collector proofs and V106 world/player/UI consumer proofs
  are reused because their algorithms and shader programs are unchanged.

Deploy with `tests/deploy_afw_v110.ps1`; restore with
`tests/restore_afw_after_v110.ps1` after archiving logs/hashes. Use the usual
outdoor save, move/show hands and weapon, strafe and turn for about 45 seconds.
Open/close a menu early, around 5-10 seconds, then continue and quit. Native
partner flicker/incompleteness is expected; report a crash, white hands, or
problems after the test ends. Require pipeline and combined consumer COMPLETE,
both eyes, nonzero stage reductions, restoration, and menu reset/reprime.

Still pending: reducing the original post chain to one eye, other retained
engine stages, source-only world disocclusion/foliage gaps (136662 pixels across
four V104 views), displayed warp quality and XR integration. Then compare settled
native / accepted V93 / new AFW at equal display dimensions including rendering,
retention, boundary copies, depth/mask work, warp generation and submission.
DLSS remains deferred. No total GPU savings claim is made by V110.

Deployment verified at 2026-09-30T11:00:09.064512-04:00; installed at 2026-09-30T10:53:47.2279488-04:00.
Four deployed files and four request markers match the receipt. All
150 installed shader sources and the EngineEye INI remain unchanged.
Backend SHA-256: `42ad9c8eacd24eb1dfd9178884f9bf7a188d59e67524b57b397acec8d29a9463`.
Input SHA-256 (game and Vortex): `bb715a77a43015c75fc6a9766e433cbe526fd5ca5f85a98d9cec5a75d60efa6f`.
Test INI SHA-256: `b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8`.
Metadata label corrected to `V110-finished-pipeline` after deployment; no
installed binary, configuration, marker, or shader changed for that correction.
Runtime verification is pending the next headset run.
