# V44 live results — September 18, 03:21–03:22

The benchmark and all draw/deferred/Burley/shadow/compute-attribution validations
pass. The unused eye's complete shadow routine is demonstrably omitted on
candidate frames. No repeat is needed to establish that work reduction.
The user was not watching shadows closely, so visual shadow quality remains
unconfirmed; this run must not be described as a visual approval.

## Measured rendering cost

| Measurement | Native stereo | Combined single-eye candidate | Saved |
| --- | ---: | ---: | ---: |
| Rendering | 10.062163 ms | 7.250496 ms | 2.811667 ms / 27.9430% |
| Rendering + submission | 10.108649 ms | 7.295379 ms | 2.813271 ms / 27.8303% |

AFW preparation and reconstruction remain disabled. These are gross rendering
savings, not final AFW net benefit or proof of complete second-eye elimination.
V43 measured 27.3165% in a separate run; the difference between those percentages
does not isolate V44's incremental gain. Within-run dispatch and scope evidence
below does establish that the intended shadow work is removed.

Primary attempt 1 completes after one shader/draw-entry discovery restart. There
are 603 accepted GPU samples, distributed 120/175/187/121 across ABBA blocks.
Their rendering means are 9.987482 / 7.206420 / 7.294572 / 10.136843 ms. The
separate diagnostic attempt 0 has 48 complete traces, six per eye/block. Native
rendering resumes and the reduction policy is released at comparison completion.

## Shadow omission confirmed independently

Every accepted primary shadow receipt contains two qualified engine eye calls:
one per eye, with zero rejections or stereo-sync fallbacks. Native blocks skip
zero routines; candidate blocks skip exactly one. Primary coverage has 18–19
complete receipts per eye/block; diagnostic coverage has six each.

The two exact raymarch bytecodes are objects 64 (left) and 65 (right), identified
by independently established bytecode fingerprints/contracts, not ID order.
For every traced frame, native rendering dispatches each once; candidate
rendering dispatches only the current selected eye. Each object drops from 24
native dispatches to 12 candidate dispatches, for 48 -> 24 combined. No candidate
frame dispatches the partner's raymarch.

Combined raymarch diagnostic cost falls from **0.257664 to 0.128811 ms**, a
50.0083% reduction. The 0.128853 ms difference is a diagnostic scope saving,
including instrumentation/scheduling effects; it is not a separately measured
incremental primary benchmark. The engine hook also omits that eye's constant
setup and dispatch-list work before D3D dispatch.

The shader catalog has 74 objects and 18 observed nonzero compute identities.
Unknown ID 0 contributes zero time and zero calls. All per-shader counts exactly
match the parent compute count; the largest printed-time partition discrepancy
is 2.22e-16 ms. Total compute entries are 364 native and 341 candidate. This is
24 fewer shadow dispatches plus variation in background cubemap/probe updates.

## Remaining costs

| Compute work | Native diagnostic ms | Candidate diagnostic ms |
| --- | ---: | ---: |
| Deferred composite | 0.411404 | 0.282979 |
| Burley diffusion | 0.407851 | 0.258304 |
| Volumetric-lighting blur H + V | 0.289877 | 0.319445 |
| Three unnamed stripped shaders (25/26/31) | 0.182799 | 0.214592 |
| Shadow raymarch pair | 0.257664 | 0.128811 |
| LightLimitFix cluster build + cull | 0.051157 | 0.050901 |
| Other cubemap/probe work | 0.031323 | 0.031617 |
| Total compute | 1.632075 | 1.286649 |

The blur identification remains a binding/thread-shape match to installed H/V
sources, not bytecode equivalence. Both blur objects still dispatch once per
frame in both arms. They remain the next known unreduced compute target.

The installed blur kernels process overlapping tiles of 232 output pixels with
12-pixel input halos and a group barrier. H uses groupshared samples across the
packed-eye seam; V uses the H intermediate. Prove actual bytecode, live texture
domains, producer/consumer dependencies and necessary boundary pixels before
skipping groups or changing dispatch dimensions. Preserve the selected eye's
original halo inputs and subsequent sampling. Do not simply halve arbitrary
thread groups or assume both full-sized intermediates can be discarded.

Other candidate scopes are Lighting 3.281739 ms, retained indexed helpers
0.504575 ms, tonemap 0.242389 ms, before-world residual 0.850007 ms, other-world
residual 0.498771 ms, and after-world residual 0.755456 ms. Residuals are not
identified pass costs and do not certify removable second-eye work. Blur alone
is unlikely to close the roughly 0.710 ms further rendering reduction needed
to reach 35% at this run's native baseline. Continue investigating larger
retained work as well; 35% remains a milestone, not a maximum or stopping point.

## Runtime provenance and startup

All 13 installed DLL/config/shader checks match the V44 deployment receipt.
Settings retain stereo sync disabled, foveation disabled, and the audited
53-sample raymarch variants. No runtime files, quality settings, or shaders were
changed after the run. All six legacy FPMask hooks registered successfully here.
That means the V43 startup conflict did not recur; its cause is not established
and this is not proof that the intermittent ownership problem is fixed.

Frozen evidence is in `tests/artifacts/v44-live-shadow-20260918/`: three logs,
SettingsUser snapshot, installed hashes, attribution report, compute ranking,
and run summary. Keep V44 installed while planning the next reduction. Visual
shadow confirmation can accompany the next useful live test.
