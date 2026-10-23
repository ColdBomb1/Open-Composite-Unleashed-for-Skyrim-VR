# V90: demand-driven repair and architectural review

The new runtime candidate builds a compact GPU work queue for stereo repair.
It preserves the accepted reconstruction, native hands, menus, motion fields,
depth winners, sky policy and history-edge exclusion. Live performance and
headset validation are pending. Residual locomotion seams remain a separate
quality task, as requested.

## What changed

The native-world history kernel now optionally writes one unresolved-pixel bit
per 8 by 16 target tile. A 64-thread queue builder conservatively projects each
source tile's entire eligible depth frustum into the target. Source tiles whose
bounds touch no unresolved target tile cannot contribute to repair and are
omitted. The remaining source tiles execute the original forward projection,
body exclusion and atomic depth-winner calculation through DispatchIndirect.
The original color resolution and native-hand composition follow unchanged.

This schedules work from image demand instead of dispatching full-image repair
regardless of how much the history/current-eye gather already resolved. It
does not reduce resolution, shade fewer frames, or omit useful repair pixels.
At 2578 squared the scratch resources total about 409 KiB plus 12-byte indirect
arguments. There is no CPU readback or new full-resolution image copy.

The frustum bound uses the eight corners over the original .87-to-1 eligible
depth range, source flips, asymmetric FOV and actual stereo pose transform.
Perspective-coordinate extrema occur at the vertices while the denominator
stays positive. Near-plane/nonfinite bounds conservatively retain all work.
A one-pixel guard covers rounding; bounds spanning over 64 demand tiles also
retain work to avoid expensive searches. Inactive/debug/legacy paths, missing
resources, incompatible grids and unsupported dispatch sizes retain dense
repair. Queue counters reset every dispatch. Scratch resets on resize/shutdown;
slot 4 caller state is restored, including early exits.

Three new shaders are compiled and embedded at build time. Release startup
still performs no HLSL compilation. Optional shader/allocation failure retains
the dense path rather than preventing AFW readiness.

## Offline exploration and results

Evidence: `tests/artifacts/v90-current-first-reconstruction/`. Original input
captures remain in the V64 turning and V66 locomotion artifact directories.
Only V66 sample 3 contains substantial locomotion; its other three captures
are not independent locomotion trials. None is a simultaneous native-world
oracle. Target-world color is deliberately poisoned, then changed again, to
verify that skipped native world shading is not being used.

| Reconstruction variant | Standalone result | Decision |
| --- | --- | --- |
| Current-eye gather first, no forward scatter | Saved 0.32-0.36 ms in V66; changed millions of pixels and introduced a visible sky brightness seam | Reject |
| Accepted history first, remove forward repair | Saved roughly 0.25-0.40 ms across eight captures, but changed useful edge pixels | Reject |
| Exact inverse enumeration of source candidates | Exact image, but 1.70-2.78 ms slower | Reject |
| Conservative source-tile gate with separate demand pass | Exact; saved 0.03-0.09 ms in V66 | Superseded |
| Fused demand with full-grid source-group launch | Exact; saved 0.08-0.11 ms in V66 | Superseded |
| Fused demand and compact indirect queue | Exact; saved 0.07-0.21 ms across eight captures | Integrate for live comparison |

The queued prototype's V66 savings were .127720, .147494, .123914 and
.151750 ms; V64 savings were .213442, .202718, .182816 and .067822 ms.
These are complete standalone reconstruction-chain ABBA GPU medians, 24
samples per mode, with raw observations retained. They are not game-frame
savings, headset FPS, or a new native-rendering baseline. The integrated
version also caps pathological demand searches and preserves caller UAV4.

Production shader replay compares frozen pre-change shaders with the actual
new embedded shaders and the runtime queue helper. It checks byte-identical
final RGBA, depth, motion and forward atomic depth winners, plus exact native
hand tuples and absence of target-world color dependence. Real-capture debug
runs count the existing FLOAT/UNORM slot-0 warnings explicitly (24 per set);
other warnings fail. Ownership-count fields are null where not measured.

Synthetic hardware and WARP tests each cover 360 cases: odd/partial grids,
empty/full/sparse demand, repeated counter reset, flips, asymmetric projections,
multiple depth layers and cutoff values, semantic masks, near-plane crossing,
offscreen geometry, resize/recreate and dispatch capacity. Every depth winner
matches the old dense shader, with zero debug warnings. Eleven precompiled
shader blobs also match fresh release compilation and create on both devices.

## Broader architectural opportunities

There is no untouched second main-world eye render waiting to be removed.
V84 identified the same dominant geometry groups changing from two instances
to one; their combined instrumented cost fell from 4.6410 to 2.2651 ms. The
settled V84 ordinary comparison was 11.0742 ms native versus 8.1025 ms AFW,
including preparation (2.9717 ms / 26.83%). That is a prior scene/run result,
not a prediction for this build. Parent and child stage timings overlap.

| Direction | Opportunity and limitation | Next concrete requirement |
| --- | --- | --- |
| Coherent one-eye depth and visibility | Most promising remaining renderer architecture. Earlier V54 clearing/omitting partner depth expanded utility visibility draws from 430 to 910-941 and raised world cost. Both-eye native hands also require correct depth. | Coordinate visibility queries, depth ownership, selected-eye culling and native-player depth; prove visible-set completeness and reduced total work together. Do not repeat per-draw depth suppression alone. |
| Shared shading/material cache or interleaved shading | Could reduce work inside the already single rendered eye, beyond stereo duplication. Introduces invalidation for animated geometry, lighting, transparency and disocclusion. | A proper material/lighting history contract with motion/depth validation and measured refresh cost. This is a new renderer feature, not an inexpensive AFW switch. |
| Variable-rate shading | Could reduce pixel-shader work independently of AFW. Does not remove geometry, depth or fixed costs, and changes spatial shading quality. Existing VRS scheduling assumes eye submission and is unsuitable as-is for packed stereo geometry. | Scope rates to safe world materials; keep depth, motion, native hands and UI full-rate. Verify runtime extension/device capabilities and quantify peripheral quality before enabling. |
| Direct buffer ownership and copy reduction | Existing cache copies are about .216 ms and output about .048 ms in a prior instrumented run. Useful but not another full-eye saving. Resource lifetime and native fallback remain hard requirements. | Prove which texture versions can be safely retained/reused through both submits without copying or breaking fallback. |
| Sparse late color | Real V89 replay saved only .09-.10 ms in the candidate shaders; safeguarding full inputs cost more, producing a net loss. | A complete-output or lazy-repair ownership contract without those copies. No unsafe sparse output deployment. |
| Lower world-render cadence | Could offer a larger arithmetic reduction, but changes animation latency, temporal reconstruction and interaction quality. | Treat as a separate rendering mode with explicit quality evaluation, not a transparent optimization. |

The variable-rate shading distinction follows NVIDIA's primary documentation:
[VRWorks VRS](https://developer.nvidia.com/vrworks/graphics/variablerateshading).
The numerical budgets and failures above come from this repository's local
captures, not general graphics literature. They do not establish a maximum
possible saving or a guaranteed 35-percent target.

## One live comparison

V90 accepts the one-shot game-root marker `NativePerformanceCompare.request`
containing `V90 native-dense-queued-queued-dense-native` plus a newline.
The schedule is native, old dense AFW, queued AFW, queued AFW, old dense AFW,
native, then normal queued AFW. Every phase excludes 64 settling frames and
requires the existing per-eye quotas; no readiness timeout was added.
Mode age resets when the repair implementation changes. Each AFW phase must
have matching actual execution receipts, not just the requested mode.

GPU timing boundaries remain unchanged. Queue building and indirect dispatch
are inside stereo-depth cost; fused demand is inside history-kernel cost.
Diagnostic work samples remain separate from ordinary timings. The deferred
capture has capacity for six phases and allocates once before recording.

Use `tests/afw_repair_comparison_report.py INPUT_LOG BACKEND_LOG --output FILE`.
It validates the original six-phase capture and derives two symmetric paired
comparisons using the established validator: native versus dense and native
versus queued. It reports the incremental dense-to-queued difference, total
native saving, rendering/preparation costs and phase drift. Retain the raw
six-phase log. Original four-phase-specific reports cannot be applied blindly.

Next user test: load the usual outdoor save, stand in one place with a stable
view for approximately 90 seconds, then briefly move/strafe and check hands,
NPCs, UI and periphery. All six modes produce complete images; no blank eye or
visible phase transition is intended. Quit and report completion. Do not ask
the user to follow a moving NPC without walking.
