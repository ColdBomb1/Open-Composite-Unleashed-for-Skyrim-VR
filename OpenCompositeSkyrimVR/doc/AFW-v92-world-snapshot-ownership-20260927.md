# V92: shared world snapshots and fused current-eye UI

V92 removes redundant color transfers at the verified final world/UI boundary.
It preserves V90's queued warp, rendering reductions, native hands, NPC handling,
sky and history-edge policy. Residual locomotion seams remain deferred.
V92 backend is installed with V88 Input; 31 other tracked installed files and
CS settings are unchanged. The September 28 live comparison is complete, with
no new visual problems reported. V92 is retained; no test is armed. See
[live results](AFW-v92-live-results-20260928.md) for full costs and limitations.
Backend SHA256:
`b36ce65d009c27b2b3549b7e0af93548556740c354b6a69f36236db2d579b8a7`.

## Ownership change

Previously the UI boundary copied packed world color before the original UI
draw. Each Submit then copied one half into a private history texture. The
current authoritative eye later copied history color to output before UI.

The boundary now captures two independent per-eye snapshots directly. A bounded
three-entry pool covers published history, previous history and the incoming
generation. Both cache eyes must adopt the same snapshot/sequence/context; an
explicit shared lifetime lease prevents overwriting retained history. A COM
reference alone would not provide that guarantee. A failed partial pair drops
its unpublished leases; invalidation, resize and shutdown also release leases.
Copied input remains supported for legacy/unqualified paths. Its private color
allocation is released on adoption and recreated only if needed again.

The exact identity path still copies depth and clears output motion. Its color
copy can be folded into the existing same-eye UI shader, which reads immutable
world history and writes independently owned output. Submission is rejected
until that output has been filled successfully. Nonidentity/upscale/debug and
capture paths retain the ordinary copy/warp as appropriate. UI history remains
free of UI pixels. Original game targets and final UI draw are unchanged.

At 2578x2578 per eye this removes 79,753,008 bytes of color copy payload per frame
(one packed world copy plus one current-eye copy). This is not a claim that the
same amount of GPU time disappears. Existing UI retention, native partner color,
depth, motion, reconstruction, output ownership and fallback checks remain.

## Offline evidence

`tests/artifacts/v92-world-snapshot-ownership/` contains raw logs, source snapshots,
builds and installation receipt. `AFWWorldSnapshotTests.cpp` uses both real V88
packed color captures and synthetic per-eye UI/transmittance. It checks all
26,584,336 world pixels across those captures, including both complete eyes,
against the original copy route. UI-composed output is exact on each device.

Hardware and WARP debug checks cover source overwrites, retained generations,
partial-submit pool exhaustion/recovery, resize, mode switches, poisoned output,
scratch composition, alias rejection and independent history. The existing UI
boundary/state/blend tests also pass on both devices. Current-eye tests cover
eight live V64/V66 captures plus a synthetic case (53,178,089 pixels), including
the deferred-color depth/motion behavior. All 11 release warp shaders remain
byte-identical to compiled source. Comparison/report regression tests pass.

Full-resolution GPU ABBA replay including snapshot capture, UI retention,
output color initialization and composition measured:

| Run / capture | Copied route ms | Shared + fused route ms | Difference ms |
| --- | ---: | ---: | ---: |
| initial / eye 0 | 0.456384 | 0.389120 | 0.067264 |
| initial / eye 1 | 0.578624 | 0.415424 | 0.163200 |
| final / eye 0 | 0.605294 | 0.483648 | 0.121646 |
| final / eye 1 | 0.551540 | 0.477544 | 0.073996 |

These are standalone fixture measurements, not native/AFW application timings.
Copy-only and repeat measurements show noticeable desktop/timing variation;
the final eye-0 copy-only sample was 0.025912 ms slower, while its combined path
was faster. Do not add these measurements to V90's live saving or promise exact gains.
The fixture's partner output initialization stands in for reconstruction; live
comparison is required to include the actual renderer and preparation chain.

## Combined live comparison protocol (completed September 28)

Marker: `V92 native-copied-shared-shared-copied-native` followed by a newline.
The six phases request V90 queued repair in BOTH AFW variants. Native endpoints
remain full native rendering; the native configuration bypasses UI capture.
Only snapshot adoption and fused current-eye UI switch in the AFW comparison.
Existing 64-frame measurement settling and per-eye quotas remain in use; no
fixed readiness delay was added.

The completed run used the usual outdoor save, a generally steady view for
about 90 seconds, and checks of movement, hands, NPCs and menus. No repeat is
requested. One run measures native vs both AFW variants and incremental copied
vs shared cost.

Analyze with `tests/afw_world_comparison_report.py`, not the V90 repair report's
default mode. Require NCSSCN schedule completion, zero dropped samples,
`RepairQueue active=1` in phases 1-4, WorldCache shared=0/1/1/0 and WorldUI
fused=0/1/1/0. Include render-time snapshot copies plus submission-time work.
The live result also contains guarded repair fallback receipts; see the live
results document for the explicit policy-comparison qualification.
Report phase drift and total-frame limits; do not credit changes in unrelated
world rendering to this ownership optimization.
