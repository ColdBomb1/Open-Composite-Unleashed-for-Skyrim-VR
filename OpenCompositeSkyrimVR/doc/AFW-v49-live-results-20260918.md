# V49 live results — September 18

V49 completed all three windows with no fatal controller or state errors.
All 20 installed hashes match. The native post region released an active AFW
lease once per sampled scene-candidate frame and restored its incoming stereo
flag. Effect qualification recovered and the excess pixel-shader work is gone
in this scene. Native output and compute-policy release occurred at 12:36:20.875.

Frozen logs, settings, hashes, analysis sources and results:
`tests/artifacts/v49-live-scene-20260918-123738/`.
The game was stopped for collection. No runtime, shader, cache or settings
changes were made after this run.

## Measured rendering

613 primary GPU samples from completed attempt 1; one new pixel shader caused
the initial attempt to restart. 790 matched samples from completed attempt 0.
Each comparison weights the two baseline and two candidate blocks equally.

| Comparison | Baseline | Scene controller | Reduction |
|---|---:|---:|---:|
| Native versus scene: render | 9.929182 ms | 6.833396 ms | 3.095786 ms / 31.1787% |
| Native versus scene: render + Submit | 9.976895 ms | 6.875878 ms | 3.101018 ms / 31.0820% |
| V45 versus scene: render | 7.196210 ms | 7.046946 ms | 0.149265 ms / 2.0742% |
| V45 versus scene: render + Submit | 7.244109 ms | 7.091674 ms | 0.152435 ms / 2.1043% |

These are gross rendering savings with AFW preparation and generation disabled.
The benchmark deliberately suppresses the partner eye. It does not establish
net working-AFW performance, visual correctness, a complete single-eye frame,
or a maximum saving. The matched improvement is a result from this run; do not
use the difference between V48 and V49's primary percentages as a controlled
cross-run measurement.

World-scope pipeline counters, equally weighting phases and eyes:

| Work | Native versus scene change | V45 versus scene change |
|---|---:|---:|
| IA vertices | -32.3333% | -1.1638% |
| VS invocations | -30.6142% | -0.9322% |
| PS invocations | -24.6180% | -0.5525% |
| World CPU time | +2.5471% | -4.3939% |

World CPU time is not total application CPU time. Matched qualified helper
receipts are 645.210 -> 639.004/frame, a remaining difference of 6.206/frame.
Object-instanced mono receipts remain zero; no expanded live instancing
coverage is established. Flush counts are not distinct object/draw counts.

## Coverage and native ownership

Separate diagnostic phases 40/43 versus 41/42, equal phase/eye weights:

| Qualified helper-entry family | Native | Scene |
|---|---:|---:|
| Lighting | 506.432 | 507.056 |
| Effect | 32.933 | 33.164 |
| Water | 83.553 | 77.704 |
| Sky | 11.000 | 11.000 |

No already-qualified entry loses its draw receipt. Binding repairs and state
failures are zero. Outside-scope eligible entries are 0.772 -> 1.000/frame,
with the candidate entry confirmed mono.

Both guarded native regions run once per sampled scene frame and restore
their incoming flag. The pre region has no active lease to release at entry;
the post region releases one per candidate frame. Native baselines release
none. These receipts exercise the post-region ownership boundary that V48
could not observe. Alongside the reproduced regression test, recovered Effect
coverage and matched PS change of -0.5525% (V48: +29.7812%), they support the
V49 correction. They do not identify the historical V47 generic failure.

## Next renderer boundary

The read-only `tests/afw_frame_scope_audit.py` verifies the installed address
library and saved loaded-code capture. `Main_RenderDepth` is RVA `1323250`
(ID 100421), distinct from world RVA `1323b10` (ID 100424). Depth reads its
accumulator through `34859d8`; the current world controller guards `34859e0`.
Depth calls the pre-accumulator dispatcher at `132340f` and `132350c`.
Merely broadening `inWorld_` would still fail the accumulator identity guard.

Player-view entry enables stereo, depth contains a nested stereo save/enable/
restore, and world writes stereo itself. This prevents treating an entry-only
flag change as a persistent selected-eye mode. The saved player-view depth
call at `5b961e` is consistent with the reference CS hook offset `+0x2ee`;
its external detour target is not resolved by this capture. Reference CS is
newer than the installed RC59 and was not built or deployed.

The next experiment should measure depth and other pre-world work together
at frame boundaries, with matching frame/eye/attempt receipts, before choosing
the scope expansion. It must preserve existing detour chains, establish a
selected-eye depth shader/target contract and account for depth consumers.
Current evidence does not quantify removable depth work or justify applying
the world shader contract to all Utility/shadow variants.
