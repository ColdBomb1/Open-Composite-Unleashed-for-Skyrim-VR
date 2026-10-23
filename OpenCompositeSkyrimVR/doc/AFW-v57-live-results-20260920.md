# V57 live results: filter replacement did not execute

Capture: `tests/artifacts/v57-live-blur-20260920-155308/`. All 32 installed
file hashes and settings match; 130 deployment evidence files verified. The
original logs, report and parser snapshot are preserved.

Primary GPU rendering: native 9.955879 ms, single-eye 6.956614 ms, saving
2.999265 ms / 30.1256%. Including submission: 10.004045 -> 7.001610 ms.
Matched V45/scene rendering: 7.178762 -> 6.957416 ms (0.221347 ms / 3.0834%).
These independent timing comparisons pass, with AFW preparation/generation off.

The corrected V2 world census and the independent fine attribution both pass:
48 frames each, balanced across eyes and phases. The earlier V56 helper-label
defect is resolved in these receipts.

The blur experiment FAILS validation. Both exact shader variants were tagged,
but every receipt reports zero seen, qualified and replaced dispatches. Fine
timing sees 24 calls per arm for each original kernel. Vertical: 0.199680 ->
0.195968 ms; horizontal: 0.095189 -> 0.097195 ms. These are original filters in
both arms, not evidence for the replacement's benefit. Do not compare the
overall percentage against V56 as a causal filter regression.

Code inspection found that ComputeBefore returned immediately outside
RenderWorld, and receipts were emitted at that function's return. V58 extends
only exact blur routing to the already-audited enclosing player-view lifetime,
checks the current frame identity on each dispatch, and emits boundary counts
after player-view return. Live receipts must establish the actual placement;
tagging alone does not prove execution.

The current optimization cycle is bounded: budget one corrected filter run and
one final comparison, with another only if validation fails, then move to actual
warp generation cost and net AFW benefit. The existing roughly 30% gross saving
is not a proven ceiling and is not net working-AFW performance.
