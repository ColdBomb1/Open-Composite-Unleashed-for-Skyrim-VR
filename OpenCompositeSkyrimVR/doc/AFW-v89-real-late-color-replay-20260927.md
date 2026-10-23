# V88 results and V89 offline late-color replay

Installed runtime remains V88 Input / V84 backend. No shader or runtime
optimization was deployed by V89, and no capture/comparison request is armed.

## Completed V88 run

The user confirms hands look as expected. Peripheral seams are greatly
diminished but remain noticeable during movement; defer that residual issue to
a separate quality pass. Do not describe all seams as fixed.

Native runtime activated at sequence 621, with diagnosticOwns=false and complete
readiness evidence. Both eyes then logged native-hand composition and V68
game-projection/history-edge support with a 26-pixel color border. There was no
later runtime deactivation before shutdown. The earlier startup ownership
regression is resolved. All 32 installed file hashes match V88 deployment.

`LateColor-114132-1097662328` completed both full-resolution pairs:

| Authoritative eye | Sequence | Partner hand coverage | Captured payload |
| --- | ---: | ---: | ---: |
| 0 | 621 | 6.5708% | 282,485,292 bytes |
| 1 | 686 | 4.8421% | 282,485,292 bytes |

Both outputs are 5156x2578 with unit FullScreenVR mapping and the engine's
(dimension-1)/dimension upper clamps. Exact shader identities and plane sizes
passed the capture analyzer. Logs, source capture copies, installed hashes and
analysis are frozen in `tests/artifacts/v88-live-late-color-20260927/`.
This capture run has no native baseline and does not measure whole-game savings.

## Actual-frame replay

`tests/AFWLateColorReplay.cpp` reconstructs the original draws from their captured
inputs, shader bytes, constants, sampler/filter state, viewport, separate
stencils, blend/raster state and quad geometry. The exact VS uses packed half2
UVs at byte 16 of a 20-byte vertex, not the synthetic fixture's float2 layout.
Replay of both original passes is bit-identical to both captured outputs on
the RTX 4090, with zero mismatched pixels.

The V86 selective prototype preserves all 14,050,679 required final pixels
across the two captures, including native hands and the authoritative world
eye. Poisoned omitted pixels verify the test is not vacuous. Disabled shaders
produce the complete original image; depth/stencil remains unchanged. Replaying
the original draws over sparse output exactly restores it **when original inputs
are retained**. This is not proof those inputs survive until live Submit.

Hardware and WARP debug runs each pass 134,439,229 checks. WARP's original
arithmetic differs from the hardware capture by at most one 8-bit channel unit
per isolated pass, or two through the full two-pass chain. Candidate-vs-original
comparison on each device remains exact. Initial WARP logs that required
cross-adapter bit identity are retained as failed exploratory checks; the
isolated-pass bounds and exact per-device comparisons are explicit in final
repair-hardware.log / repair-warp.log. No D3D warnings/errors were reported.

## Measured costs and decision

Offline GPU ABBA timings include both original passes as the baseline. These
are isolated pass costs, not native-vs-AFW application timings. Each mode has
24 samples per eye (eight repetitions per timestamp interval), all retained.
Desktop interference causes outliers; do not claim small differences between
independent runs as a proven gain.

| Variant | Eye | Original pair ms | Candidate pair ms | Saved ms |
| --- | ---: | ---: | ---: | ---: |
| V86 selective pair | 0 | 0.319338 | 0.223766 | 0.095572 |
| V86 selective pair | 1 | 0.336128 | 0.244480 | 0.091648 |
| Same pair plus protected large inputs | 0 | 0.318324 | 0.569268 | -0.250944 |
| Same pair plus protected large inputs | 1 | 0.327936 | 0.619220 | -0.291284 |

The protected-input experiment copies all three tone inputs and both original
depth/stencil resources before they can be reused. It is a cost floor for that
particular copying design: live constant/geometry preservation, UI/output repair
and hook costs are still excluded. It is not a universal lower bound on every
possible fallback design. The extra full-resolution traffic outweighs the
approximately 0.1 ms shader saving. Do not deploy this copying approach.

An additional offline FullScreenVR variant keeps only exact final world/hand
pixels while the preceding tone pass retains its sampling halo. It passes the
existing synthetic filtering checks and real hardware replay. Its selective
pair cost (~0.228/0.231 ms) shows no convincing improvement over the original
prototype (~0.224/0.228 ms in ordinary samples). It remains an unselected offline
candidate in `tests/fixtures/late-color/fullscreen-selective.hlsl`.

Sources, compiled replay, shader fixture, all exploratory/final logs and raw
timing summaries are frozen in `tests/artifacts/v89-real-late-color-replay/`.

## Next work / limits

No new headset test is required for this analysis. These captures allow further
offline experiments. Keep V88 quality and all existing render reductions.

Do not enable sparse late color merely because retained pixels match: late
PrepareAlternateFrame/UI/output failures and late menu selection can still use
native projection swapchains. The sparse partner contains over six million
changed pixels in each real capture. A live design needs either verified input
lifetime and correctly ordered lazy repair through UI/submission, or a complete
output contract that never exposes sparse native color. Holding a COM reference
does not preserve resource contents. The costly copy-based design above is
rejected; this remaining small opportunity should not consume repeated headset
runs or displace larger rendering-reduction opportunities.

Resume settled whole-game native-vs-AFW comparisons only after a worthwhile
runtime candidate is ready. Do not add these standalone savings to earlier
whole-frame results or treat the capture run's HUD as a performance comparison.
