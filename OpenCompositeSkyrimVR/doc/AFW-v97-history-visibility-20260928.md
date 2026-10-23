# V97: current-real visibility for source-only history

This is an offline reconstruction change toward the single finished-eye
pipeline. It does not enable engine mono rendering or change the installed V93
runtime. The current native partner remains a CPU scoring reference only.
No new headset recording was requested and no performance gain is claimed.

## Change

The old static-motion test says whether a historical surface was moving when
that image was rendered. It cannot establish that the surface still occupies
that location now. A historical foreground sample can consequently survive
after the current real eye sees farther background at its projected position.

`CurrentAllowsHistory` projects the chosen historical target surface into the
current REAL source using the current source-to-target view transform, both
FOVs, depth parameters, independent source dimensions and source flips. It
accepts a sample if at least half of its bilinear depth footprint has valid,
equal-or-nearer current real depth. The raw-depth tolerance is two float32
epsilons plus one percent of the distance from clear depth. Nearer geometry can
hide a useful background surface; that history is retained. Invalid or
off-canvas samples do not establish support and are not renormalized. Clear
depth sky uses a direction, excluding translation.

The check occurs once AFTER the existing gather chooses a surface, only where
history is needed. It adds no render pass and consumes no current partner
texture. Existing motion/semantic-mask rejection, source color guards, sky
identity and current-source ownership remain in force. The optional replay
mode is `gather-validated`; `gather` remains the exact previous control.

An earlier version checked before scatter and again during gather. Removing
foreground seeds exposed other background candidates and introduced 6,625 new
wrong-depth pixels in the six-view comparison. That implementation was rejected.
The final implementation preserves surface selection and leaves a rejected
sample explicitly unknown. Intermediate `hardware`, `warp`, `hardware-report`
and `comparison.json` are development evidence, not final results.

## Results on the saved expanded sources

Inputs are the six V96 R3 source/history pairs from
`tests/artifacts/v96-source-canvas/run-20260928-1049-complete/history-diagnostic-inputs/`.
The separate CPU-reference images are never passed to the GPU executable.

Across 39,137,496 output pixels:

| Metric | Previous history | Validated history |
| --- | ---: | ---: |
| Wrong depth | 646,857 | 577,777 |
| Unknown | 480,405 | 621,479 |
| Newly introduced wrong-depth pixels | - | 0 |

Wrong-depth count decreases 10.68%. Unknown coverage rises from about 1.23% to
1.59%. Of 141,074 rejected samples, 69,080 had wrong depth and 71,994 matched the
reference depth tolerance. Thus this is a conservative rejection improvement,
not a complete disocclusion solution or evidence that every rejected sample
was stale. Depth agreement also does not prove correct color or ownership.
No new coverage is invented by the final check.

Per-view unknown fractions are now 0.723%, 0.744%, 1.973%, 1.922%, 1.887%,
2.279%. Fully confident current-eye output is byte-identical to the previous
output. The entire current-source projection and generated source camera-motion
textures also remain byte-identical.

## Verification

- Release `OCUAFWFinishedEyeReplay` build passes.
- Hardware and WARP final replay each pass 1,286,472 checks, including the
  existing reconstruction/canvas tests and new analytic visibility tests.
- New cases cover stale foreground, retained occluded background, matching
  depth, invalid/off-canvas evidence, sky translation, both source-axis flips,
  independent source/history grids, mixed depth boundaries, semantic player
  rejection, motion rejection, and enabled/disabled state isolation.
- Both final device runs pass with no D3D debug warnings/errors.
- Hardware versus WARP known/unknown classification differs at 180 pixels
  out of 39,137,496. Color/depth bit identity across drivers is not claimed.
- Disabled-mode control reproduces all five saved outputs in each of the six
  V96 final hardware cases byte-for-byte, including depth and camera motion.
- `compare_afw_history_visibility.py` asserts current ownership, camera
  identity, no new coverage and no newly wrong depth, and records rejected
  matching-depth samples rather than hiding that cost.
- Inspected the native/reconstruction/error image for burst 1, eye 0. Foliage
  boundary holes remain visible; this is not ready for runtime promotion.

Authoritative outputs live under `tests/artifacts/v97-history-visibility/`:
`final-hardware`, `final-warp`, `final-report`, `final-comparison.json`, final
logs, `disabled-control`, `control-verification.json` and `sources/`. Earlier
intermediates are retained separately. The raw V96 capture is unchanged.

## Remaining dependencies

V96 has no semantic hand mask and its finished color includes UI. Neutral
mask bindings in this replay do not establish static-world ownership. The
near-two-metre scoring region must not be called a hand mask. Historical hands
and moving objects need dependable ownership and current motion treatment.

Rechecked the existing UI boundary: final `ISCopyDynamicFetchDisabled` combines
an already assembled projected stereo UI layer with the finished world using
`UI.rgb + world.rgb * UI.a` (alpha is transmittance). Its fullscreen vertices
and constants do not supply the geometry of the underlying menu layers. Raw
PROJECTEDMENU/HUDMENU/WORLDUI textures exist upstream, but their single-view
geometry/depth is not in V96. Treating the assembled layer as one flat plane,
or projecting UI using the world behind it, does not resolve menu parallax.

Next work must resolve these source ownership/UI dependencies and integrate
one physical eye with one storage canvas across engine geometry, lighting,
post, copies and temporal consumers. The 1.62x expanded-source pixel cost must
be included in eventual matched native/current/new timings. Neither the
coverage improvement here nor old standalone warp timings prove an end-to-end
performance gain. Another identical V96 outdoor capture is unnecessary.

Installed backend, INI and Input hashes still match the prior restoration
receipt exactly. That is V93 backend, V88 Input, and the pre-test INI including
its prior DLSS=true setting. No installation or game configuration changed.
