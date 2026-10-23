# V84 completed: current AFW saves 2.97 ms in this run

All six reports pass: native/AFW comparison, submission diagnostics, render
stages, retained work, copy ledger and draw costs. The capture has 512 ordinary
timing samples with no rejects and 31 separate diagnostic frames. All 32
tracked installed files and CS settings match the V84 deployment receipt.
The user reported completion without a new visual verdict.

| Settled mean GPU interval | Native | AFW | Reduction |
| --- | ---: | ---: | ---: |
| Rendering | 11.0175 ms | 6.9603 ms | 4.0572 ms |
| Preparation after rendering | 0.0567 ms | 1.1422 ms | -1.0855 ms |
| Total measured work | 11.0742 ms | 8.1025 ms | **2.9717 ms / 26.83%** |

XR pacing is excluded; this does not measure headset-compositor time. GPU
elapsed intervals can include scheduling/queue gaps. CPU intervals overlap
GPU intervals and must not be added to or subtracted from them.

The native phases average 11.1175 and 11.0309 ms (0.78% drift); the AFW phases
average 8.1635 and 8.0415 ms. This is a stable same-run comparison by the
existing checks. V84 changed instrumentation, not rendering policy: these
numbers measure current AFW in this scene/run. They do not establish a new
speedup caused by V84 or explain the difference from the earlier V81 run.

## What the new draw inventory establishes

The ledger contains 194 objects, 168 draw identities and 135,829 observed calls,
with zero failures. Per-identity and total counts agree with the GPU details.
The existing copy/compute ledger also passes: 76 resources, 32 copies, 170
bindings, 476 copy calls and 903 compute calls.

The three most expensive main-target geometry groups share the same shader
objects and color/depth resources between modes. Their native two-instance
indexed calls become single indexed draws in AFW:

| Native / AFW draw IDs | Native diagnostic cost | AFW diagnostic cost |
| --- | ---: | ---: |
| 32 / 121 | 2.6469 ms | 1.3259 ms |
| 64 / 151 | 1.4326 ms | 0.6395 ms |
| 35 / 124 | 0.5615 ms | 0.2997 ms |
| Combined | 4.6410 ms | 2.2651 ms |

This confirms substantive geometry reduction. Similar draw-call totals are
expected when a two-instance submission becomes a one-instance submission.
The keys do not prove identical complete pipeline state or unchanged geometry
between diagnostic samples. These are instrumented costs, not independent
ordinary timing measurements or additional savings to add to the table above.

## Remaining candidates and limits

Six-element draws into 5156 by 2578 color targets account for 0.8690 ms in AFW
diagnostic frames. The leading candidates are IDs 100, 70, 88/115, 91 and 89.
Resource dimensions and primitive counts alone do not prove full-screen
viewport coverage. The leading groups have `unnamed` graphics shaders;
the underwater-mask upscaling VS/PS pair is named. V84 did not capture graphics
bytecode fingerprints. Attributing the unnamed groups to source files from
cost, order or dimensions would be a guess.

Named lighting costs are deferred composite 0.2934 ms, Burley 0.1086 ms and
screen-space shadow raymarch 0.2829 ms, about 0.6850 ms combined. They retain
required real-eye and native-player work. Inclusive world/final stages already
contain draw children, so those totals must not be added together.

The next larger direction remains coordinated partner-eye color processing:
establish exact shader identity, actual viewport/output coverage and consumer
dependencies before reducing a pass. Preserve native player shading, sky
motion and normals, neighborhood-filter support, temporal history and cubemap
inputs. The evidence does not identify another entire geometry eye to remove
or prove that all remaining stereo post-processing can be halved.

The existing `TagDepthShader`/`ReadDepthShader` machinery records bytecode
fingerprint and length at graphics-shader creation, but its early/world-audit
gate was inactive in V84. Future diagnostic expansion can reuse it and attach
the active final-processing method instead of relying on debug names. A hash
match remains a search aid; it is not permission to replace a shader without
validating the complete resource/constant contract. No unchanged V84 rerun is
needed. V80, V82 and V83 remain offline experiments.

Both eyes used the accepted fused precompiled depth/hand path. The log includes
the previously observed caught XR teardown exception after comparison and
shutdown, with no active-render crash established by this capture.

No runtime code, DLL, shader, cache or setting changed during this analysis.
The request was consumed and has not been rearmed. Evidence and reproducible
analysis are in `tests/artifacts/v84-live-native-afw-20260926-121920/`, including
`analyze_run.py`, all six reports, `draw-ranking.json` and the frozen manifest.
