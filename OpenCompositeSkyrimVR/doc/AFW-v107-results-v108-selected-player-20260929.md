# V107 combined consumer results; V108 selected-eye player lighting

V107 completed the continuous world/player/UI consumer at 1536 reconstructed
frames, with 768 selected source frames per eye, 1534 world and player history
frames, 38400 player projection draws and 1536 UI frames. Component median was
1.1028 ms from 769 samples. There was no STOPPED receipt. The menu opened after
completion, so resets=0 does **not** verify menu reset/re-prime. Logs, receipt,
installed hashes and result are preserved in
`tests/artifacts/v107-combined-consumer/run-20260929-1737`.

The source was 3594x2683 and display 2554x2554. The combined component owns
601247652 texture bytes. V107 rendered/submitted native stereo and reconstructed
offscreen. Its timer excludes native rendering, original geometry retention,
UI boundary copies, depth extraction/mask resolve and XR submission. This is
extra diagnostic cost, not measured AFW savings. V93 backend/V88 Input/exact prior
INI were restored and hash-verified at 17:40:10 -04:00 before new work.

V108 removes the original **partner-eye player lighting draw** as a dependency
of the new consumer. Original hand/weapon draws still animate and shade the
selected physical eye. An explicit immutable b7 eye selector is applied to the
audited original Lighting VS and PS; the original API issues one instance with
StartInstanceLocation=0. Only that eye's current/previous animated positions
are retained. Native world rendering and player depth prepasses remain stereo
in this intermediate test. The new reconstructed partner is still offscreen.

`BeginSelectedEye` is an opt-in operation appended to the existing geometry
export without changing its structures or old operations. Both original shader
objects must carry the existing Lighting b7 contract. Collection validates
thread/context/frame/main DSV/packed viewport/raster/signature and arena bounds.
The shared outer callback routes the original draw exactly once for both mutable
D3D entry points and the older inline hook. SO ends immediately after it. The
selected eye CB stays bound through the ownership-mask redraw, which also issues
one instance, and original VS/PS b7 buffers **and ranges** are then restored.
Invalid/missing shader contracts stop this diagnostic and restore native draws.
No vertex/material replay or image readback is added to the live producer.

Local evidence in `tests/artifacts/v108-selected-player/local-validation`:

- Hardware and WARP: 594 collector checks including both physical eyes, exact
  source color/current+previous positions, mask redraw selection, ranged CB
  restoration, rejection and reset behavior; no D3D warnings.
- Original V104 captured Skyrim VS/mesh/bones/cameras: four cases and 100 draws
  per device through the same selected-draw router. Geometry and retained
  positions decrease from 248046 to 124023 vertices per source frame. Source
  coverage/depth and retained animation are byte-identical to that device's
  stereo reference; partner coverage/depth are empty. Hardware VS invocations
  are 123648 vs 61737 per case; WARP 87220 vs 43610. Submitted IA geometry and SO
  accounting halve exactly; hardware indexed VS count is within 1% of half.
- The coverage PS is synthetic; material pixels are not replayed. The capture
  retained only three original material PS blobs per frame, all checked for b7
  support. The other 22 original PS objects must pass live shader tags before
  reduction is permitted. This is why runtime validation is still needed.
- Unchanged world/player/UI consumers reuse the completed V106 GPU checks.
  Backend and Input Release builds pass; precompiled shader cache is reused.

V108 arms `FinishedEyeWorld.request` and `FinishedEyeMonoPlayer.request` with
the reference native configuration. Deployment/parser/hash evidence is in
`tests/artifacts/v108-selected-player`. Restore using
`tests/restore_afw_after_v108.ps1` after archiving logs/installed hashes.

One test: load the usual outdoor save, show/move hands and weapon, and strafe/turn
for about 45 seconds. Open and close a menu early (after roughly 5-10 seconds),
then continue and quit. **Visible native hands/weapon may alternate between
eyes** during this bounded diagnostic because original player lighting is now
single-eye while the reconstructed partner stays offscreen. The world and UI
remain native. There is no benchmark phase cycle or full-frame savings claim.

The test completes at >=1536 reconstructed frames plus >=64 frames after a
scene/menu reset, or a bounded 4096-frame cap if no reset occurs. Check both source
eyes, nonzero selectedPlayerDraws, exact selected-only retained vertex accounting,
player/world history, reset/re-prime and no STOPPED. Completion cancels selection.
No fixed shader warmup delay is introduced.

This enables removal of the stereo-player exception from the broader engine
rendering policy. It does not yet make all rendering single-eye. Source-only
world disocclusion/foliage gaps (136662 pixels over four V104 views), complete
partner world/depth/postprocessing removal and displayed quality remain pending.
Only then compare settled native / accepted V93 / new AFW at equal display size,
including rendering, source overscan, preparation, retention, reconstruction and
submission costs. DLSS remains deferred.
