# v30: preserve stereo at the UI producer

## V29 live result: failed visual acceptance

The user reports Journal and other UI absent from the warped eye, producing
flashing. Both supplied screenshots and the complete run logs are preserved in
`tests/artifacts/v29-live-ui-missing/`. These screenshots are not registered native
reference images for a numeric quality comparison.

V29 did keep world suppression active during Journal. Its receipts report
`journal=1 composed=1 skip=1`, with hundreds of world-draw reduction receipts in
most logged frames. Sixty GPU timing samples average 0.0864 ms for retaining
world/UI and 0.1503 ms for composition, approximately 0.2367 ms combined. This is
incremental GPU timing, not total frame time or a controlled net-performance
comparison. Visual acceptance failed regardless of these receipts.

The composition function returning success does not prove its input contains
both UI eyes. V28 captured that input with native stereo (`render_skip=0`). V29
captured no pixels under active suppression. I treated the native-stereo boundary
evidence as sufficient for producer completeness too early.

## Code defect and targeted correction

OC's raster suppression classified any binding of main scene depth as world.
Input independently reduced two-instance draws using that same depth-only test.
A projected UI color target can share scene depth, so either path can remove an
eye **before** the final UI copy. Compositing that incomplete source afterwards
cannot recover its missing UI. This is a demonstrated code-level coverage gap
and the working explanation for the live symptom; the exact live producer match
still needs the new receipt/capture.

The correction recognizes only the exact UI color texture retained from the
preceding qualified final-copy frame. It requires consecutive sequence, context,
depth identity, completed qualification, a single RGBA8 mip-zero RTV, and no
additional color targets. World color, mixed MRTs, stale frames and changed
resources do not qualify. The referenced texture remains retained, preventing
pointer reuse from impersonating it.

For that output only, OC restores the original game scissor/raster state and
Input preserves both original stereo instances. Every target binding clears the
old classification; the query is tied to the current sequence and context. The
RT/UAV KEEP sentinel re-reads the retained color/depth binding after the original
call, rather than interpreting it as an unbind. Ordinary world suppression,
Journal qualification, hands reconstruction and final UI composition remain.
No menu-wide AFW suspension or recovery timer change is introduced.

This exception cannot manufacture a missing source if the live UI reaches the
final texture through a different intermediate producer. `AFW UI producer v30`
receipts and the bounded source/output capture explicitly test that uncertainty.
Do not widen the exception to unrelated same-sized textures based on dimensions.

## Validation and next capture

Release OC/Input builds passed. UI GPU tests pass 49,492 checks per backend
(hardware and WARP, D3D debug). A new real GPU scenario renders world and UI
through the same DSV: selected-eye world remains present, other-eye world stays
suppressed, and both UI eyes survive. It covers both raster and instance gates,
rejects stale/depth-changed/mixed targets, and retains previous blend/history tests.

The menu observer now appends two post-composition AFW eye crops to the same
selected sequence's original UI source/before/after/Submit bundle. These are
explicitly marked reconstructed outputs, never native references. A fresh GPU
event covers appended copies; the test caught and removed recycling an unread
event query. The existing two-frame/128-MiB limit, asynchronous readback, startup
owner/trampoline safeguards and passive render policy are retained.

Observer tests pass 49,214 checks per backend; native-runtime integration passes
1,447 per backend; all 22 scope lifecycle tests and 15 source-wiring checks pass.
The auditor reads both new output planes and checks opaque UI against the possible
blend bounds independently of world reconstruction. Its fixture has zero failing
opaque UI pixels in either eye. Production source mirroring and exported symbols
were verified. Logs are in `tests/artifacts/v30-ui-producer/`.

The next run arms `MenuBoundaryCapture.request` only. Load the same save, wait
about 30 seconds, hold Journal open for roughly 15–20 seconds while moving the
head, close it, check HUD/hands briefly, then quit. No exact timing is required.
It captures two frames after Journal settles. Heavy-capture frames are diagnostic,
not a performance benchmark. Compare source UI and warped output for both eyes,
and check the producer exception plus continuing world-skip receipts. Other menu
presentations and the overall menu goal remain unvalidated.

## Live validation: Journal/UI accepted

The user reports: "that worked. menu and UI elements looked correct".
The completed run's logs, audited PNGs, metadata and JSON evidence are preserved
in `tests/artifacts/v30-live-ui-correct/`. Raw capture bundles remain at
`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/MenuBoundary-87864-2572025500/`.
The capture request was consumed; it has not been rearmed.

Samples 3564 and 3635 have source eyes 1 and 0 respectively, `render_skip=1`,
and both post-composition AFW eye crops. In each, final draw 51's original output
matches the original Submit bytes and resource in both eyes. The original blend
residual stays below 0.001954, consistent with RGBA8 rounding for `U + W * U.a`.

World suppression is supported by pixels as well as the skip flag: the skipped
eye's pre-UI center crop has only 13 and 9 distinct RGB values respectively,
against 27,952 and 23,227 in the selected world eye. The skipped original Submit
crops show UI over a nearly flat background; reconstructed crops restore the
world behind that UI. Sample 1's skipped-eye output visibly retains the Journal
border and text. Sample 2's skipped-eye center crop covers translucent panel
interior, so it is weaker evidence of detailed UI content. These are bounded
512-square crops, not whole-frame native reference comparisons.

Both samples have zero pixels outside the possible same-eye UI blend bounds in
either reconstructed crop. Eye 0 includes 645 and 1,174 opaque UI pixels with no
violations. Eye 1 has no opaque pixels in these crops, so its opaque-only check
is vacuous; translucent blend bounds alone cannot certify UI quality. The user's
visual acceptance supplies the live quality result beyond those limited checks.

The runtime logs confirm the exact UI output shares main depth and receives the
stereo producer exception while `worldSkip=1`. Journal receipts retain
`composed=1 skip=1`. Sampled per-frame instance-reduction counts are zero on the
logged phase, while cumulative counts rise; those counters alone do not measure
world savings. The opposite-phase pixel captures above provide direct evidence
that the skipped world image was not restored by rendering both world eyes.

Sixty GPU samples measure 0.0797 ms mean layer-copy cost and 0.1692 ms mean
composition cost, approximately 0.2489 ms combined. Those samples finish before
the two heavy capture readbacks. This measures incremental GPU stages, not net
FPS improvement or total overhead. Other menu types, broader motion/transition
coverage and a controlled performance comparison remain unvalidated. No code,
binary or rendering settings changed after this successful run.

## Installed state

V30 was backed up, installed and hash-verified in game and Vortex with Skyrim
closed. Game INI and Community Shaders settings retain their v29 hashes.

- OC: `FF4E4FF892DF0F429C704C6FF0E5C841FF13C899F608537CF12CF6160C77E4A7`.
- Input: `7B61DFD4DA956629420CD5824E499D220047EC6F76F901468787D9E91CE0DE05`.
- Backup: `build_clean_vs/afw_backups/20260911-033717-stereo-ui-producer-v30/`.
- Manifest: `tests/artifacts/v30-ui-producer/deployed.json`.
- The one-shot `MenuBoundaryCapture.request` was consumed by the successful run.
  It did not take AFW rendering ownership; both selected frames retained
  `render_skip=1`.
