# V102 live retained-geometry results

The 02:21 run completed both four-frame bursts. All eight frames passed the live
geometry audit, with 200 original player LIGHTING draws matched to 16 source-eye
images by exact control sequence. Each frame retained 248,046 vertices from the
native pair, with matching asynchronous GPU counts, no overflow, and finite
current/previous positions. The user reported no new visual problems during this
native reference run. This does not establish live warp quality or performance.

The accepted V93 backend, V88 Input in game and Vortex, and exact prior INI were
restored and hash-verified at 2026-09-29 02:23:28 -04:00. Both request markers were
consumed. No new build is deployed and no additional headset test is needed for
the immediate reconstruction work.

Evidence: `tests/artifacts/v102-world-reconstruction/run-20260929-0221/`.
Raw folders end in `107208-1269768609`; 3,278 files (3,707,738,375 bytes) are
hard-linked under `raw/`, with a SHA256 manifest. Logs were copied before restoring.
The authoritative baseline receipt is the parent `restoration-latest.json`.

## Offline consumer now needs only retained geometry and camera/raster state

`AFWHandGeometryReplay.cpp` supports a lean `captured-stream` path. It reads the
retained buffer, per-draw ranges, raster/viewport state and audited b12 camera
metadata. It does not read or create original vertex shaders, layouts, meshes,
indices, bones, other vertex resources, pixel materials or native target images.
The independent full capture audit still verifies the original recorded inputs.

Hardware and software reconstruction both pass with no D3D warnings. The
provenance test removes all original vertex resources, poisons forbidden target
texture filenames, and reconstructs all sixteen output planes byte-identically
to the full-directory reference. A mismatched frame or missing retained stream
is rejected. Hardware/software known-color MAE remains below 0.029/255 per case;
coverage differs at 72-204 pixels per expanded eye. Cross-device equality is not
claimed. See `verification/verification.json` and `retained-only-final/`.

## Batch contiguous single-eye geometry

The reconstruction adapter now reuses identical projection constants and merges
contiguous vertex ranges only when buffer, transforms, raster state and viewport
match. It preserves draw order and state boundaries. Native stereo streams are
interleaved by eye and cannot use this merging without repacking; they continue
to use one projection draw per original range.

To test the intended single-eye layout offline, the saved original source draw
executes once for the selected physical eye into a resident stream buffer. The
partner then uses the replacement projection shader and finished-color sampler.
The unbatched control uses exactly the same source geometry and textures.

In this capture, the 25 original ranges form two compatible groups per view.
Across four reconstructed views, projection draw calls fall from 100 to 8.
All sixteen color/depth/composite output planes are byte-identical to the
unbatched hardware control. Software replay also passes, with at most 207
coverage differences and under 0.029/255 common-color MAE versus hardware.
The lean captured-stream path remains byte-identical after this change.

This is a reduction in reconstruction draw submissions, not a measured GPU-time
or whole-frame percentage improvement. The offline `stream` mode still executes
original shaders to simulate the real source draw. Live single-eye draw-list
coverage and end-to-end timings remain unverified. Evidence:

- `stream-hardware-batchcheck/`: merged single-eye simulation.
- `stream-unbatched-hardware-batchcheck/`: otherwise identical control.
- `stream-warp-batchcheck/`: software validation.
- `batch-verification.json`: exact output comparisons and draw counts.

## Color and world coverage

The last frame of each burst supplies four scored views. These include a larger,
closer moving sleeve than V101; cross-run unknown counts are not comparable.

| Case | Native player pixels | Retained geometry unknown | Original deformation replay unknown |
| --- | ---: | ---: | ---: |
| Still, eye 0 | 231,805 | 258 | 260 |
| Still, eye 1 | 352,469 | 148 | 134 |
| Moving, eye 0 | 987,959 | 11,766 | 11,738 |
| Moving, eye 1 | 520,131 | 263 | 195 |
| Total | 2,092,364 | 12,435 | 12,327 |

Retained geometry has 0.5943% unresolved player color versus 0.5891% for original
target-eye deformation replay. Known-color MAE is 0.841-1.972/255. Current color
supplies 2,020,830 pixels; animated history supplies 59,099. Most unresolved player
color is a ribbon on the moving sleeve, present in both methods. Small precision
differences from applying eye-origin shifts after skinning remain; no exact
native-depth claim is made.

The actual world/player composite uses reconstructed layers only. Its color and
depth agree pixel-for-pixel with an independent composition equation. Across the
four views it leaves 12,335 unknown player pixels and 373,216 unknown world pixels
outside the native player mask. Wrong-depth pixels outside the player mask total
348,855 under the report's depth-relative tolerance. World foliage/disocclusion
and sleeve color gaps are not resolved by this producer change. Contact sheets
in `composite-report/` show actual reconstruction with unknowns magenta;
`color-report/` uses a native background for CPU-only player scoring.

World replay passes 1,287,493 synthetic regression checks plus the four captured
cases. It retains strict history validation and the two-percent source/history
color guard. No rejected visibility relaxation was installed or reinstated.

## Reproduction and next work

Run the capture and source auditors first, with `--bursts 2` for the source audit.
`prepare_afw_hand_geometry_color.py` consumes the joined geometry audit.
`prepare_afw_source_canvas_replay.py` uses `--units-per-metre 70 --source-inputs
--separate-player-geometry`; run `OCUAFWFinishedEyeReplay` with `gather-validated`.
Then join reconstructed world and player inputs with
`prepare_afw_hand_geometry_composite.py`.

```text
OCUAFWHandGeometryReplay <geometry> <new-output> hardware <composite-inputs> <player-geometry-color.hlsl> captured-stream
verify_afw_hand_geometry_replay.py <exe> <geometry> <inputs> <shader> <hardware> <warp> <output> --captured-stream
report_afw_hand_geometry_color.py <inputs> <replay> <original-replay> <output> --geometry-baseline
```

Use `stream` and `stream-unbatched` for the single-eye batch comparison, not as
evidence that live Skyrim rendered only one eye. This run proves the live retained
producer; it does not require another capture of the same producer.

The remaining work is source-only world/player/UI integration, disocclusion and
color coverage, live single-eye ownership, bounded history/readiness transitions,
and source-canvas cost reduction. Keep accepted runtime quality and DLSS preference
intact. Final performance comparisons must include settled native, accepted V93,
and new AFW at equal displayed resolution, counting the expanded source, geometry,
warp, UI, transfers and submission. No new frame-time saving is established here.
