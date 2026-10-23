# AFW rendering budget after the reported 3560-square comparison

The user has deferred DLSS integration. V93 without DLSS remains the accepted
quality baseline. They report native 50 FPS / 19.2 ms GPU versus AFW 56 FPS /
16.6 ms GPU at 3560x3560 per eye, SteamVR 100%. They want a larger architectural
improvement, targeting at least a 30% performance increase without a quality
regression. This is not a request to disable features to inflate savings.

The readings imply 2.6 ms saved, 13.54% lower GPU time, 15.66% higher reciprocal
GPU throughput, and 12% measured FPS gain. FPS and the reciprocal GPU time need
not match because the displayed measurements can have different averaging and
frame-pacing constraints. No new high-resolution run logs are available locally:
the logs/configuration still belong to the preceding DLSS session. Do not assign
its `compute_policy_lost` failure to this reported non-DLSS result.

Thirty percent more GPU throughput from 19.2 ms would require 14.769 ms, another
1.831 ms below the reported AFW result. Thirty percent less GPU time would require
13.440 ms, another 3.160 ms. These are target budgets, not predicted FPS or proof
that the savings are attainable in the present scene.

## New check against the existing renderer inventory

`tests/audit_afw_rendering_budget.py` joins V92 draw identities across native and
AFW modes, requiring identical VS/PS/GS/render-target/depth bindings. The three
largest matching groups switch from two-instance indexed draws to single indexed
draws. They are the same observed shader/resource groups across the modes, not
unrelated unknown shader labels.

| Native / AFW draw identity | Native diagnostic ms | AFW diagnostic ms |
| --- | ---: | ---: |
| 32 / 124 | 2.4480 | 1.1543 |
| 64 / 155 | 0.7898 | 0.4001 |
| 35 / 127 | 0.5977 | 0.3360 |

This confirms substantial early removal of second-eye world work. It does not
prove every pass is mono. The remaining 1.15 ms group must not be described as
an unexplored redundant second eye: its matching native group already costs
about twice as much. Shader names remain unknown; counts do not name materials.
Draw call counts vary modestly between phases, and diagnostic instrumentation
affects timings. These are not additional removable budgets.

Two six-index full-size draws (101 and 70) retain approximately their native
cost: 0.2380 -> 0.2360 ms and 0.1505 -> 0.1604 ms. Their targets remain
5156x2578. Exact effect names are not established by this evidence. V92 also
retains substantial lighting, stereo depth/visibility and full-resource traffic.
The archived uninstrumented comparison saves 2.9286 ms in rendering, spends an
extra 0.9697 ms in preparation, and nets 1.9589 ms. Preparation includes more
than reconstruction: cache, depth/motion, composition and submission work.

## Architectural direction

The remaining opportunity is to carry one-eye WORLD COLOR ownership through
the full lighting/post-processing/resource chain, while preserving current
native hands and per-eye UI. Geometry is already reduced in the qualifying
scopes; later consumers still often expect complete two-eye color resources.
Increasing resolution raises the cost of those retained pixel operations and
AFW's own image work. That is consistent with weak scaling but has not been
measured directly at 3560 square in this audit.

A coordinated design must account for filter neighborhoods, exposure, cubemap
readers, temporal histories for each eye, native player lighting, and fallback
submission. Separate world color processing from the small native player/UI
contribution and propagate the required regions through all consumers. Prefer
resource/view ownership and correctly ordered fallback over adding full-size
protection copies. V89's isolated sparse late-color copying design lost more
time than it saved; V91's guessed partner depth failed visibility correctness.
Neither is a qualified implementation of this broader design.

Before another headset run, identify the whole chain and its maximum credible
budget from existing captures. Then use a settled native/AFW comparison at the
requested resolution, with separate gross rendering and preparation intervals,
explicit active-path receipts, and a batched diagnostic inventory. Do not repeat
one test per small pass or claim 30% in advance. The prior 12-19% results do not
establish a hard limit, but existing evidence does not certify another 1.8 ms.

No runtime code, DLL, shader, setting or request marker changed. Reproducible
arithmetic and source hashes: `tests/artifacts/v93-high-resolution-budget-20260928/budget.json`.
