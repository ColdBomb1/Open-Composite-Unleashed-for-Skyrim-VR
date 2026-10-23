# V50 live results — September 19

The existing native/scene timing, matched V45/scene timing and coverage windows
pass. The new coarse frame-stage profile fails: its phases ran, but it recorded
zero accepted trace receipts and zero GPU stage traces. Earlier-stage costs and
a theoretical saving limit remain unknown. All 20 installed hashes match V50.

Frozen logs, settings, installed hashes, report and analysis sources:
`tests/artifacts/v50-live-frame-20260919-190215/`.

## Valid comparisons

605 primary GPU samples from completed attempt 2; two initial shader/entry-set
changes restarted the primary window. 812 matched GPU samples. Block means
receive equal weight, as in prior reports.

| Comparison | Baseline | Scene controller | Reduction |
|---|---:|---:|---:|
| Native versus scene: render | 10.156979 ms | 6.908241 ms | 3.248738 ms / 31.9853% |
| Native versus scene: render + Submit | 10.210741 ms | 6.951122 ms | 3.259618 ms / 31.9234% |
| V45 versus scene: render | 6.992722 ms | 6.870562 ms | 0.122161 ms / 1.7470% |
| V45 versus scene: render + Submit | 7.036309 ms | 6.913798 ms | 0.122512 ms / 1.7411% |

These are gross rendering savings with AFW preparation and generation off and
the partner eye deliberately blanked. They do not establish net working-AFW
performance, visual correctness, fully single-eye rendering, or a maximum.
V50 retains V49's rendering policy; the different percentage across runs is
not evidence of an additional optimization.

The matched world counters show IA vertices -1.2042%, VS invocations -0.9880%,
PS invocations -0.5068%, and world CPU time +3.9232%. The CPU measurement covers
the world wrapper, not the entire application. Qualified/mono/confirmed helper
counts are 657.229 -> 652.313 per frame. No extra matched PS work is evident.

## Failed diagnostic

Frame hooks report ready at 18:59:19.600. Diagnostic boundaries 0–4 run from
19:00:14.675 through 19:00:28.329, sequence 4435 through 5459, attempt 0, with
stable VS/PS counts 1003/2007 and discovery epoch 25. Compute policy is released
at 19:00:28.339. The ordinary backend GPU timer continues returning samples.

There are no `AFW FrameScope sample`, `AFW Attribution draws` or
`AFW Attribution frame` receipts. V50 has a boolean-only trace-start API, so it
cannot distinguish closed timer, wrong thread, frame mismatch or allocation
failure. The exact live rejection reason is not established. In particular,
the absence of traces does not prove that WaitGetPoses runs inside player view.

V51 adds explicit start results and a pre-depth retry with freshly read frame
identity. It records the accepted boundary, rejects comparisons mixing start
boundaries, reports insufficient starts, and excludes the query-allocation
frame even when a later boundary retries. Rendering policy and shader cache
remain unchanged. This is a diagnostic correction, not a claimed saving or a
confirmed explanation of V50's failure; it requires another live run.
