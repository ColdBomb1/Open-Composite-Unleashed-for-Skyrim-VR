# v29: current per-eye Journal over AFW world history

**Live result: failed.** The user observed missing per-eye UI/flashing although
world skipping and composition receipts remained active. V30 addresses the shared
scene-depth UI producer classification and captures source plus actual AFW output.
Read `AFW-v30-ui-producer-20260911.md` for current installed state and evidence.

## Completed v28 run: boundary evidence

The reported run completed both passive samples without the v27 startup failure.
Source: `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/MenuBoundary-123528-2544107421`.
Samples 1/2 are sequences 2716/2787, with opposite selected world eyes. Both
contain original native stereo submissions (`render_skip=0`); they establish the
sampled composition boundary, not AFW performance or reconstructed image quality.

In all four sample/eye combinations:

- `final-dispatch49`: ISCopySubRegionCS/Dispatch.
- `final-draw50`: ISHDRTonemapBlendCinematic.
- `final-draw51`: ISCopyDynamicFetchDisabled, original DrawIndexed(6).
- Draw 51 destination-before center crops show the world without Journal.
- Its full 5156x2578 RGBA8 t0 source contains the positioned left/right Journal
  text, borders and dimming. It is the assembled stereo overlay, not one of the
  raw PROJECTEDMENU/HUDMENU/WORLDUI targets.
- Draw 51 destination-after equals original Submit bytes in each captured crop;
  retained destination identity also matches Submit.
- The observed RGB equation is `after = UI.rgb + world.rgb * UI.a`, clamped to
  UNORM. Maximum residual is 0.001953095, approximately half an 8-bit step.
  Alpha is destination transmittance: (0,0,0,1) is neutral; alpha zero is opaque.

The original pass uses same-grid RGBA8_UNORM views, full viewport, no depth
target/scissor/predicate, point-clamp sampler, and ONE/SRC_ALPHA ADD blending for
RGB and alpha. Index/vertex buffers are 12/80 bytes, R16 indices, stride 20.
Captured metadata, previews, audits and logs are frozen in
`tests/artifacts/v28-menu-boundary/`. The auditor deliberately does not certify
unseen pixels or other menus. This evidence qualifies the sampled Journal layer;
it does not prove every HUD, MCM, mod overlay or non-world menu follows this path.

## Implementation

Input brackets the existing original final UI draw, executing it exactly once.
OC retains its pre-overlay destination and current stereo t0 in GPU textures.
The producer requires the observed resource/view/raster/blend/geometry contract,
pins shader identities, and rejects duplicate boundaries, sequence gaps, changed
resources/depth, mismatched submissions, eye order, bounds and vertical flips.
Two complete consecutive same-frame eye pairs qualify the producer.

Render control switches AFW history to the pre-overlay source only at a frame
boundary, invalidating previous color caches and rebuilding native history first.
It never mixes pre-overlay and post-overlay generations. Native hands remain in
that pre-overlay source, with the existing native ownership/depth/history path.

After PrepareAlternateFrame reconstructs world/hands, a GPU compute pass applies
the current UI using each output eye's corresponding half of the original stereo
source. UI is not reprojected through world depth or taken from temporal history.
A separate scratch UAV avoids typed UAV loads; outputs are copied back before
SubmitWarpedOutput. CS shader/class instances, resources, UAV, predication and
D3D11.1 constant-buffer ranges are restored. Original game Submit is untouched.

The Journal-only menu classification and a sequence-specific OC permission replace
the native render gates for this qualified path. This keeps second-eye world-color
suppression, native hands and scoped HDR/fog processing eligible during Journal.
Loading/main menus and unqualified menus keep their existing handling. There is
no recovery-timer change. This is a Journal implementation milestone, not completed
support for all ordinary world-backed menus.

The v28 startup safeguards remain: production/diagnostic scope attachment waits
for all six original draw trampolines and the settled native render owner/context.
The independent original-copy scopes now persist without a capture marker.

## Cost and acceptance

No CPU pixel readback, diagnostic native reference frames, or heavy capture is
armed for v29. Two full stereo copies retain world/UI; at the measured grid the
copied payload is 106,337,344 bytes per frame, plus composition and output copies.
This is meaningful additional bandwidth/VRAM cost, not yet a measured saving.
At most 60 GPU timestamp intervals each measure menu copy and composition cost;
results are polled without flushing or waiting. Disjoint intervals cannot cause
unlimited new samples. Shader/resource creation is outside these GPU intervals.

Logs identify history mode, rejected contract, qualified Journal composition,
actual skip control, per-frame reduction receipts, copy bytes and mean copy/GPU
composition milliseconds. A visually correct Journal with skip=0 does not pass.
GPU timings and these receipts must be evaluated together after the live run;
paused-menu FPS alone is insufficient. A rejected current boundary prevents stale
UI composition and invalidates the cache. A contract failure after the engine has
already skipped world work can still expose an incomplete fallback frame; it is
not counted as correct output or hidden behind a claimed native fallback.

## Automated validation

Release OC/Input builds passed; OC uses the curated tree. Mirroring preserves
the five preexisting broad-only FP-mask serial lines. Export names verified in
both exact DLLs. Existing unrelated compiler warnings remain.

- UI GPU tests: 33,091 checks each on hardware and WARP with the D3D debug layer.
  Original ONE/SRC_ALPHA raster output matches composed per-eye output within
  one UNORM step. Sixty-four original Journal pixel tuples from both captures
  independently check the equation. Tests cover neutral/opaque/translucent UI,
  resource overwrite after retention, uncontaminated world history, stale/gapped
  sequences, duplicate boundary, wrong eye/order/identity/flip/grid/blend, and
  graphics/compute state preservation including constant-buffer ranges.
- Menu observer: 49,207 checks each on hardware/WARP, including cold-load and
  foreign-thread rejection; all 22 final-color scope forwarding tests passed.
- Native runtime integration: 1,447 checks per GPU backend; lifecycle 143,
  contract 100,079, menu gate 236; all 14 source-wiring tests passed.

Build/test logs: `tests/artifacts/v29-ui-layer/`. These do not establish live
Journal quality, hand stability or net performance with world skipping active.

## Next live validation

V29 is installed and hash-verified in both game and Vortex, with Skyrim closed:

- OC: `6D329ACD34F189F3204821F7617B6679201F8C35FA774B39DE1268CC4CAAE3B1`.
- Input: `3D77566576F02C0397FF986FC12B779E7BAA1403F0C02A61BEFDB0D20658FB20`.
- Backup: `build_clean_vs/afw_backups/20260910-201448-current-ui-v29/` contains
  previous and candidate DLLs, logs, settings, and before/deployed manifests.
- Game INI and Community Shaders SettingsUser hashes are unchanged from v28.
  Terrain Blending/upscaler settings were not changed. No capture marker is armed.

Load the same save and allow normal AFW startup (about 30 seconds). Open Journal
for about 20 seconds, move the head and change/highlight a Journal entry, and
check left/right text alignment, dimming and stability. Close Journal, move hands
and turn briefly to check that the validated hand appearance and world return
remain intact, then quit. Exact timing is unnecessary. No request marker is needed.

Read logs before another launch. Require current-eye Journal quality **and**
continued world-skip receipts; inspect copy/composite GPU cost. If this passes,
extend qualification with evidence for the remaining ordinary menu presentations.
Do not treat their existing native fallback as completion of the user's goal.
