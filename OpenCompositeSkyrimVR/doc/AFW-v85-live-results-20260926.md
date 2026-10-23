# V85 completed: remaining post-processing identified

The six existing reports pass. The new post-draw inventory has a native-frame
label defect, recovered offline with independent frame identities and exact
event-count checks. Raw logs and the failed strict report remain preserved.
No repeat headset run is needed to recover this inventory. No new visual
verdict was supplied by the user.

## Performance and stability

The capture contains 512 ordinary samples, no rejected samples and 31 separate
diagnostic frames. All 32 tracked installed files and settings match V85.

| Mean GPU interval | Native | AFW | Reduction |
| --- | ---: | ---: | ---: |
| Rendering | 9.7917 ms | 7.6162 ms | 2.1755 ms |
| Preparation after rendering | 0.0469 ms | 1.1928 ms | -1.1459 ms |
| Total measured work | 9.8386 ms | 8.8090 ms | **1.0296 ms / 10.47%** |

XR pacing is excluded. These elapsed GPU intervals may include queue starvation;
they are not GPU utilization or headset compositor measurements.

The native phases average 10.0564 and 9.6208 ms, a 4.43% difference. The two
AFW phases average 9.3988 and 8.2191 ms, a **13.39% difference**. The original
comparison validity checks pass, but the result is not stable enough to select
an optimization on the average alone. V85 changed diagnostics, not rendering
policy. Do not attribute the difference from V84's 2.9717 ms saving to a policy
regression or use the second AFW phase alone as the result.

Chronological blocks of 32 accepted total-GPU samples show that the AFW
difference is not confined to initial samples after switching:

| Phase | Block 1 | Block 2 | Block 3 | Block 4 |
| --- | ---: | ---: | ---: | ---: |
| Native 0 | 10.4164 | 10.5980 | 9.5946 | 9.6166 |
| AFW 1 | 9.2934 | 9.4015 | 9.4506 | 9.4498 |
| AFW 2 | 8.1596 | 8.2305 | 8.3386 | 8.1476 |
| Native 3 | 9.5022 | 9.5198 | 9.6844 | 9.7767 |

Cause is unestablished. The analysis now reports `afwDriftPercent`,
`stablePhaseMeans` and `stabilityWarnings`, using the existing native 10%
threshold symmetrically. No sample is discarded or reweighted, no timing marker
or settling period changes, and `validComparison` retains its original meaning.
`stablePhaseMeans` is a separate suitability check, not proof of stationarity.
The new `performance-stability.json` flags this run; every pre-existing numeric
field is identical to the original preserved `performance.json`.

## Inventory recovery and shader matching

The raw V85 post ledger contains 56 states, 31 frames, 9,314 events, 7,227 calls
and 15 failures. `QueryEngineEye(true)` requires AFW enabled, so the world hook
never reaches `BindFrame` in the 15 native diagnostic frames. Each unbound
frame contributes one failure. The 16 AFW frames are correctly labelled.

`recover_afw_v85_native_frames.py` requires both complete chronological streams,
all AFW sequence/eye anchors, valid enclosing draw/copy reports, and a raw
failure count equal to the missing native labels. It derives only native
labels, then reruns all strict per-frame compute/transfer and per-state draw
conservation checks. The receipt records every derived mapping and the original
15 failures. Its normalized zero-failure summary is not an observed zero-failure
capture. The strict report remains invalid and unmodified. Future runtime
instrumentation should obtain native diagnostic identity independently; do not
weaken the AFW rendering-policy guard to fix a logger.

The cache matcher also needed correction: Community Shaders graphics objects
use `.vso` and `.pso`, whereas the first matcher scanned only `.cso`. The corrected
read-only scan finds 541 candidate files covering 128 observed fingerprints;
three fingerprints remain unmatched. Matching bytecode is preserved by SHA256.
Hash/length matches identify source candidates, not authority to replace a live
shader without exact bytecode and resource/constant validation. Many VS files
are byte-identical aliases; the leading PS matches distinguish their passes.

The original unsuccessful scan remains in `matched-shaders/`; use
`matched-graphics/` for the corrected results. Neither scan modifies caches.

## What still costs time

The major geometry groups still use one eye instance under AFW. The four
largest paired geometry groups have native IDs 36, 70, 53 and 40 versus AFW
IDs 130, 162, 148 and 134. Same VS/PS/GS and output objects, native two-instance
indexed calls, AFW single indexed calls. Different animation/call counts and
other pipeline state can remain. There is no evidence of another complete
world-color geometry eye left in these groups.

The newly identified leading small draws have actual full 5156x2578 viewports:

| Draw IDs | Matched pass | AFW diagnostic cost |
| --- | --- | ---: |
| 107 | ISHDRTonemapBlendCinematic | 0.2531 ms |
| 95 + 125 | ISApplyVolumetricLighting, temporal resource variants | 0.2461 ms |
| 76 | ISSAOCompositeFog | 0.1259 ms |
| 98 | ISRefraction | 0.1004 ms |
| 96 | ISCompositeVolumetricLighting | 0.0900 ms |
| 108 | ISFullScreenVR | 0.0605 ms |

The six groups total 0.8760 ms. Horizontal/vertical volumetric blur contribute
another 0.1810 ms and volumetric raymarch 0.0758 ms diagnostically. Named
deferred, Burley and screen-shadow dispatches cost 0.2734, 0.3430 and 0.2775 ms.
These costs contain required real-eye and native-player work. They are already
inside parent stages, cannot be added to those stages and are not fully removable.
The observations do not establish another millisecond-scale saving available
from a single safe skip.

## Concrete boundaries for the next rendering change

The captured resource IDs below are process-local copy-ledger identities, not
the separate DrawObject IDs. Post bindings explicitly join those namespaces.
One AFW frame (post frame 23, sequence 2737, real eye 0) shows:

1. Fog and water blend write MAIN 34. Water blend also writes temporal resource 67.
2. Volumetric application reads depth 15, previous lighting 68, volume 21,
   repartition 70, noise 71, motion 35 and previous depth 72, and writes 69.
   Blur work intervenes; composition reads 68 and blends into MAIN 34.
3. Refraction reads MAIN 34 and normal 77, producing 76. Both the HDR luminance
   reduction/adaptation chain and tone mapping read this output. Removing 76
   by fusing refraction only into tone mapping would break exposure inputs.
4. Tone mapping reads bloom 86, refracted color 76 and adapted exposure 84,
   producing RGBA8 resource 87. FullScreenVR reads 87 and writes RGBA8 88.
   Its dynamic-resolution sampler, RGBA8 quantization, radial brightening,
   dither and fade are part of the accepted image and must stay equivalent.

The smallest connected candidate is selective late partner-color processing
across tone mapping and FullScreenVR, after full exposure/bloom inputs exist.
Use the current native-player coverage and preserve every downstream sampling
tap, including dynamic-resolution/bilinear support. This is a candidate contract,
not an implemented optimization or permission to blank the partner output.

Code inspection confirms the UI boundary copies world color and the independent
UI producer texture before the original overlay; it does not infer UI by
subtracting two color images. The compositor caches both submitted colors.
The accepted native-hands shader reads current target color at exact mask-255
pixels; world history and current real-eye donors have separate sources. However,
native-hands and camera-history qualification can fail at Submit, so all fallback
consumers must be covered before declaring other current partner pixels dead.
The small-draw ledger is not a complete consumer/lifetime proof. A GPU-side
region implementation needs correctness and cost tests before installation.

Volumetric lighting is a broader coordinated candidate because it retains
temporal feedback and blur support. A standalone half-width application or blur
skip would leave history/filter inputs incomplete. Earlier mono-depth attempts
also remain rejected because they damaged culling economics. V80/V82/V83 remain
offline and do not become production changes as a result of this inventory.

## Validation and state

127 Python checks pass across comparison, runtime, post/draw/copy/retained/render/
submission reporting and the new recovery/cache matcher cases. Reproduction
checks every preserved candidate's hash/length/SHA256, all original reports,
the derived inventory, and the unchanged timing fields in the stability report.

The run includes the previously seen caught XR exception during shutdown, after
comparison completion. No active-render crash is established by this capture.

Input V85/backend V84 remain installed. No DLL, game shader, cache or setting
was changed, and the consumed comparison request was not rearmed. This turn
changes offline reporting only; no new performance gain is claimed.

Evidence: `tests/artifacts/v85-live-native-afw-20260926-125536/`. Run
`python .../analyze_run.py` to verify the reports and analysis without accessing
the live installation. `analysis.json` contains the complete rankings, shader
candidates, pipeline-state variants, chronological blocks and recovery receipt.
