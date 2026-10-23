# V81 copy provenance: live results, September 26

The combined native/AFW run completed successfully. All five reports pass:
performance, submission diagnostics, render passes, retained rendering, and
copy provenance. There are 512 ordinary timing samples, no rejected ordinary
frames, and 31 separate diagnostic frames. The backend still identifies as V79;
the deployed Input diagnostic build is V81. This was an attribution experiment,
not a new rendering policy.

| GPU elapsed work, ms | Native | AFW |
|---|---:|---:|
| Rendering, excluding separately measured pacing | 10.60335 | 8.13074 |
| Preparation/compositor work | 0.04677 | 1.17592 |
| Total | 10.65012 | 9.30666 |

Rendering saves **2.47260 ms**. Added preparation costs **1.12914 ms**, leaving
**1.34346 ms / 12.6145% net savings**. Native endpoint drift is **8.1939%**;
the comparison passes its existing validator but cannot support a precise
cross-run improvement/regression claim. Native/AFW/AFW/native phase totals are
11.08645, 8.77376, 9.83956, and 10.21379 ms. These are GPU elapsed intervals,
which can include CPU queue starvation; they exclude XR pacing and headset
compositor time. Diagnostic work frames are excluded from these averages.

Both eyes report successful V78 fused, precompiled depth/hand extraction. The
user supplied completion, with no new visual verdict. A caught XR teardown
exception follows the completed comparison/shutdown, as in the preceding run;
it is not evidence of a failed active comparison.

The resource inventory is complete: 76 resources, 32 copy identities, 170
compute binding identities, 476 copy events, and 904 compute events, with zero
collector failures and exact observed/timed count agreement. Bindings establish
potential dependencies, not actual shader accesses or ordered resource lifetimes.
Draws, deferred command lists, and Copy*1 APIs remain outside the inventory.

On diagnostic AFW frames, full copies total 0.51595 ms / 13.25 calls; all copies
including regions total 0.54537 ms. Native equivalents are 0.40881 and 0.43868 ms.
These instrumented costs must not be added to the ordinary timing totals or
treated as wholly removable work.

| Copy ID | AFW ms | Source -> destination | Ownership finding |
|---|---:|---|---|
| 1030 | 0.08824 | SSS temporary -> MAIN color | Full R11G11B10 copy; V80 sparse commit already had mixed small gains. |
| 1034 | 0.06848 | MAIN depth -> MAIN_COPY | Later upscaling/underwater-mask consumer. |
| 1031 | 0.06414 | MAIN depth -> post-prepass copy | Later stage, consistent with deferred boundary before water; call attribution includes a hook. |
| 1028 | 0.06060 | MAIN depth -> post-prepass copy | Earlier depth-prepass stage. Same pair does not mean same contents. |
| 1053 | 0.04625 | MAIN depth -> AFW material snapshot | Preserves depth at the material boundary. |
| 1033 | 0.04230 | MAIN depth -> MAIN_COPY | Separate conditional copy site consistent with volumetric-lighting hook. |
| 1054 | 0.04134 | pre-UI color -> private backend snapshot | Snapshot lifetime extends beyond producer writes. |
| 1032 | 0.03965 | MAIN HDR -> HDR copy | Native color snapshot; ordered lifetime not proven. |
| 1055 | 0.03485 | UI color -> private backend snapshot | Preserves native per-eye composition. |
| 1035 | 0.01305 | underwater mask -> mask copy | Half-resolution mask read by later pixel shader. |

The two MAIN-to-post-prepass-depth copies cannot be collapsed merely because
their resource IDs match. Reference Deferred.cpp explicitly refreshes the depth
snapshot before water begins. The later MAIN_COPY pair also has consumers absent
from the compute-only inventory: reference Upscaling.cpp binds copied depth and
stencil as pixel-shader inputs for underwater-mask rendering. Its lack of compute
bindings is not evidence that the destination is unused. Proving that the two
later copies contain identical data and have compatible lifetimes would require
ordered producer/consumer evidence, including depth writes and pixel consumers.
No such elimination is deployed.

Installed CommunityShaders.dll disassembly independently locates the later
copy at return RVA 0x38929c in a function containing upscaling/underwater-mask
markers, followed by mask copy 0x389321. The conditional site returns at
0x3ff19b. The sibling CS source is a reference checkout, not an exact installed
binary symbol map. Native inspection uses the previously saved loaded code
image, not the packed on-disk executable. Native return 0x13096c6 follows a
hooked direct call, so the logged module alone does not identify the ultimate
CopyResource caller. See the saved snippets, disassembly, and hashes in the run.

An additional AFW coverage-conversion pass measured 0.11686 ms on diagnostic
frames. V82 tested removing that conversion and reading original coverage later.
It was equivalent offline but saved only about 0.03 ms in most cases; wider
downstream reads offset much of the eliminated pass. See
[V82 offline results](AFW-v82-offline-direct-coverage-20260926.md). It remains
offline and does not justify a headset run by itself.

No installed DLL, shader, setting, cache, or rendering policy changed. The V81
comparison request was consumed; no new request is armed. The larger remaining
direction is coordinated partner-eye color/lighting/intermediate ownership,
with required native-player pixels and downstream filter/temporal consumers
preserved. This inventory demonstrates no additional millisecond-scale removable
copy block and does not establish a maximum possible AFW saving.

Evidence: `tests/artifacts/v81-live-native-afw-20260926-044751/`.
