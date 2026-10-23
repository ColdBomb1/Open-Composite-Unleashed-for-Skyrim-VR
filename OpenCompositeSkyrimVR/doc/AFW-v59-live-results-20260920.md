# V59 live results, September 20, 2026

V59 passes the primary and matched comparisons, fine compute attribution, V2
world census, and V3 blur resources/frame lifetime checks. All 32 installed
hashes/settings match and 134 deployment evidence files verify. User reports
no obvious new lighting/fog problems in the rendered eye.

| GPU interval | Native | Optimized | Saved |
|---|---:|---:|---:|
| Render | 10.227644 ms | 6.907735 ms | 32.4602% |
| Render + submit | 10.280043 ms | 6.951093 ms | 32.3826% |
| Vertical blur | 0.184491 ms | 0.086485 ms | 0.098005 ms |
| Horizontal blur (unchanged) | 0.099243 ms | 0.097835 ms | not a treatment |

Preparation and generation were OFF. These are gross reductions, not net AFW
savings. Do not attribute the improvement over V58 to the filter alone.
Fine attribution and census used 48 separate frames each. Pass timings use the
original shader fingerprints (vertical 17888290037557654665, horizontal
5802724819210256739), not a stable catalog ID. The original vertical shader's
candidate interval includes replacement/routing.

The padded b1 allocation is 64 bytes. Both exact native shaders qualify once
per frame, after world rendering, inside the native player view. Main/output
dimensions are 5156x2578. Vertical dispatch changes from 5156x12 to 323x162;
both eyes' pixels are still written. Horizontal and matched-comparison filters
remain native. Frame identity, scope closure and state restoration pass.

Keep the vertical filter. Close the standalone render-filter cycle here, as
promised. Next integrate these policies with actual AFW control and profile
preparation/generation while preserving native UI, hands and NPC corrections.

Frozen capture: `tests/artifacts/v59-live-blur-20260920-172427/`.
Original V57/V58 failed blur reports remain unchanged.
