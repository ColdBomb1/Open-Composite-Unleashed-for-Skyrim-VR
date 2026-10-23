# V51 live results — September 19, evening

The three existing comparison/coverage windows pass, with all 20 deployed
hashes matching. The frame-stage diagnostic fails with zero traces. Its new
status receipts identify `timer_closed` at both player-view and depth entry
in every phase. No wrong-thread, frame-mismatch or allocation rejection is
reported. The automatic compositor timer continues publishing ordinary samples.
This establishes that its open interval is unavailable at the requested native
boundaries; it does not locate WaitGetPoses inside the engine call graph.

Frozen logs, settings, hashes and reports:
`tests/artifacts/v51-live-frame-20260919-225035/`.

| Comparison | Baseline | Scene | Reduction |
|---|---:|---:|---:|
| Native versus scene: render | 10.082837 ms | 6.976633 ms | 3.106204 ms / 30.8068% |
| Native versus scene: render + Submit | 10.132514 ms | 7.019260 ms | 3.113254 ms / 30.7254% |
| V45 versus scene: render | 7.170811 ms | 7.031442 ms | 0.139369 ms / 1.9436% |
| V45 versus scene: render + Submit | 7.214920 ms | 7.073884 ms | 0.141036 ms / 1.9548% |

614 primary GPU samples and 819 matched samples. Block means receive equal
weight. Matched world counters: IA vertices -1.3670%, VS -1.1097%, PS -0.5889%,
world CPU +1.6046%. World CPU is not total application CPU. Rendering policy
is unchanged from V49; cross-run percentage differences are not additional
optimization results.

These are gross savings in the existing compositor-bounded render interval,
with AFW preparation/generation off and the partner eye deliberately blank.
They do not establish total application work, net working-AFW savings, visual
correctness, fully single-eye rendering or a ceiling.

Diagnostic phases run from 22:48:14.871 to 22:48:28.523, attempt 0, stable
VS/PS 1003/2007, epoch 25. Every block reports zero accepted starts for both
eyes. The report also rejects completion-boundary ordering: the coverage-end
receipt is logged at the next world entry, after the diagnostic player entry.
V52 moves that receipt to the actual end of the last coverage world call.
This logging defect does not explain the closed timer.

No earlier-stage costs can be ranked. V52 replaces reuse of the unavailable
compositor interval with an exclusively owned native player-view interval.
The old untraced comparison remains separate; see the V52 design and tests.
