# V102: retain animated geometry during the original player draw

The new producer retains hand/weapon animation results during Skyrim's original
draw. A small reconstruction vertex shader can then project those positions into
the partner eye, with the V101 finished-color sampler providing color. This avoids
rerunning original bone deformation and freezing original mesh/constant resources
for partner replay. It still costs stream-output bandwidth, projection,
rasterization and color reconstruction; no runtime speed improvement is claimed.

The current checkpoint prepares a two-burst native reference capture to validate
the producer inside Skyrim. It does not enable the unfinished source-only runtime.
The accepted V93 backend, V88 Input in game/Vortex, and exact previous INI are
backed up and hash-checked by `tests/deploy_afw_v102.ps1`. Installed status and
hashes are authoritative in `tests/artifacts/v102-world-reconstruction/deployment.json`;
absence of that receipt means deployment has not completed. Restore after capture
with `tests/restore_afw_after_v102.ps1` while Skyrim is stopped.

Deployment completed 2026-09-29 01:00:58 -04:00. Both request markers are armed.
Game and Vortex Input SHA256:
`df134a8db11990a7288dd1416ac5b4df6f1da6c9b719cb027ac9737bbbb17efd`.
The backend remains the exact V101 R2 reference-capture binary. The parser smoke
passed. No live V102 run has occurred yet; no restoration is due until it finishes.

## Findings from existing captures

Before changing the producer, the existing V101 bursts were used to investigate
world holes. A gather audit identifies current/history rejection causes. Relaxing
history visibility support from >= 0.5 to > 0 reduced world unknowns from 169,386
to 60,351, but increased wrong-depth pixels from 394,674 to 447,615. It recovered
57,294 correct pixels and 51,745 wrong pixels. That change was rejected, saved in
`footprint-*`, and is not in the deployed build.

The offline gather now commits a candidate depth only when it also accepts color;
a rejected first candidate previously could poison the nearest-depth comparison.
Source-input replay uses exact renderer eye origins/views when provided, including
the temporal origin shift. Strict history validation remains in place. The exact
transform run left 161,737 unknown and 399,717 wrong-depth world pixels. These
changes are calibration, not a demonstrated whole-scene quality improvement.
Visible foliage/disocclusion gaps remain. None of this offline gather code is
installed in the V102 reference-capture backend.

## Producer and reconstruction contract

`OpenCompositeInput/src/AFWGeometryStream.h` under the SKSE project:

- Reuses one 16 MiB GPU stream-output/vertex buffer, reset at frame boundaries.
- Saves current and previous animated POSITION1/2 as 32 bytes per output vertex.
- Uses the original VS output signature to create a passthrough stream-output GS
  with rasterized stream 0. Original VS, PS, materials, targets and constants stay
  bound. The GS is removed immediately after the original draw, before observer
  replays. This follows Microsoft's documented [stream-output creation contract](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11device-creategeometryshaderwithstreamoutput).
- Caches by exact output signature (maximum 64), with shader-object private lookup.
  This avoids a cache exhausted by recreated shader objects with identical output.
- Rejects unexpected geometry/tessellation stages, predication, existing stream
  output, dynamic linkage, non-triangle-list draws, missing position semantics,
  context/device changes, and capacity overflow.
- The producer itself has no Map/readback, extra game draw, per-frame buffer
  allocation, or per-draw constant-buffer copy. First-use shader creation and the
  D3D state inspection still have costs.

The diagnostic recorder is deliberately heavier than the producer: it also saves
the original V101 inputs and copies the retained arena once per selected frame for
offline verification. An asynchronous SO_STATISTICS query certifies the expected
vertex count and absence of overflow. Missing original draws fail the capture.
Cancellation detaches stream output and ends the query.

Both `HandGeometryCapture.request` and `GeometryStreamCapture.request` opt into
V102. The old marker alone keeps V101 behavior. Only eight frames are selected,
in two four-frame bursts at about 8 and 22 seconds of eligible outdoor rendering.
Both markers are consumed. Geometry goes into `AFWCaptures/HandGeometryV102-*`;
the unchanged backend writes the paired `SourceInputsV98-*` source images.
Matching uses exact control sequences, not guessed timestamps.

Offline `captured-stream` replay reads retained vertices. It never executes the
original deformation VS for the partner. A small replacement VS applies the
audited current/previous eye-origin shifts and target view-projection matrix;
the existing color PS uses current-real and animated historical finished color,
depth and masks, including the two-percent border guard. Native current partner
textures, original pixel materials and postprocessing are not reconstruction GPU
inputs. The tool still loads original metadata for independent audit/reference.

## Verification and quantitative limits

Evidence root: `tests/artifacts/v102-world-reconstruction/`.

- `stream-{hardware,warp}-final.txt`: 426 checks each. Original color byte-identical
  in synthetic tests, including clip/cull distance output; exact retained vertex,
  instance and previous/current values; cached original draw pointer; resource
  mutation/lifetime; arena reuse; invalid-state rejection. This is not yet proof
  that the original Skyrim image stays identical with its live shaders.
- `capture-{hardware,warp}-validated-r2.txt`: 242 checks each, including the normal
  V101 path, retained original draw, GPU count certificate, missing-draw rejection,
  and cancellation/state restoration.
- `export-validated-r2.txt`: all eight saved V101 frames simulated through the
  producer, 248,046 vertices/frame (7,937,472 bytes for the native pair; about
  3.97 MB for one eye in this scene). `simulated-live-stream-r2` is explicitly
  marked `offline_export_not_live=1`; it is not an actual V102 Skyrim capture.
  The earlier `simulated-live-stream` failed the old object-keyed cache budget
  and is preserved as failed evidence.
- `replay-{hardware,warp}-validated.txt`: reconstructed 100 draws over both eyes
  of two saved frames, with no D3D debug warnings. The subsequently rebuilt tool
  adds explicit stream-mode fields to `result.json`; numerical code is unchanged.
- `captured-stream-color-report`: 984 unresolved out of 1,476,224 native player
  pixels (0.0667%), compared with 861 using original target-eye deformation replay
  and 30,092 in the earlier image-only replay. Current color supplies 1,426,575
  pixels; animated history supplies 48,665. Known RGB MAE is 1.237-2.223/255.
- Origin shifting after retained deformation differs slightly from applying the
  origin before original skinning. Against original target-VS replay, common
  depth median error was about 1.25e-6 to 3.58e-6 and 99th percentile 4.17e-5 to
  7.90e-5, with larger silhouette exceptions. This is not exact native depth.
- Unchanged V101 R2 backend/config hashes and existing source capture (89,592)
  and world/UI observer (82,087 per renderer) regressions are deployment gates.
  The staged backend also passes a fresh production configuration parser smoke.

The live auditor accepts version 102 only with complete paired source frames,
finite animated coordinates, contiguous recorded draw ranges, GPU-certified
counts and no overflow. It rejects the simulated export as a live result.

## Headset run

Launch normally, load the same outdoor save with hands/weapon visible. Stay in
place for roughly 15 seconds; then move hands/weapon and strafe normally for
another 20-25 seconds. Quit after about 40 seconds. No Journal or NPC-following
step is required. Native imagery and no AFW phase switch are expected. Note any
new missing hands/weapon, flicker or crash. Capture overhead is not representative
of final AFW performance.

After the run: archive logs/captures, restore the baseline, audit both captures,
prepare the same source/color input join as V101, then run:

```text
OCUAFWHandGeometryReplay.exe <HandGeometryV102-dir> <new-output> hardware <color-inputs> tests/fixtures/finished-eye/player-geometry-color.hlsl captured-stream
```

Do not ask for another headset run if the retained inputs allow the next work
offline. A failed capture is a producer issue, not a reason to loosen the audit.

## Remaining architectural work

This test still records a native stereo draw list. It does not prove a single-eye
list covers all needed geometry, all equipment or alpha/translucent materials.
Foliage/disocclusion reconstruction remains unresolved; the whole runtime is not
ready for a visual or timing acceptance claim. Integrate retained geometry with
source-only world/history/UI reconstruction and readiness/reload handling before
removing current native partner dependencies.

The current expanded source has 1.61939 ordinary eyes' worth of pixels. Reducing
that canvas with validated visibility/culling coverage remains a major potential
savings lever. Final comparisons must use equal displayed resolution and settled
native vs accepted V93 vs new AFW, counting expanded source rendering, retained
geometry, warp, UI, copies/state and submission. DLSS remains deferred.
