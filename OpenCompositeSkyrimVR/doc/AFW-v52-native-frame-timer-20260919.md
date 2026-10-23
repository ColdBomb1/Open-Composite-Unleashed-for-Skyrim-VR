# V52: native player-view timing with exclusive ownership

V51 reports `timer_closed` at player-view and depth entry throughout the
diagnostic pass. Retrying another early boundary does not produce samples.
V52 therefore measures the native player-view call directly, from entry to
return. Its stage totals are diagnostic player-view costs, not the existing
compositor-bounded render timing or a theoretical saving limit.

## Timing ownership and identity

The new `OCUAFWFrameTimingOwnerV1` export requires render isolation, the backend
timer and its owning thread. Acquisition fails while the compositor disjoint
interval is open. Once acquired, automatic compositor timing cannot start;
already-ended pending results may drain. The native timer uses the same tested
TrialGpuTimer/GpuTrace implementation in Input, with its own query objects.
Only one of the two disjoint intervals may be active. Native ownership persists
across sparse samples and ends after its last interval has closed. This changes
diagnostic timing ownership, not rendering, eye selection or submission.

The native timer starts before depth, shadows, light projection and world,
and ends when the player-view original returns. Compositor begin/end callbacks
cannot close this timer. Query allocation still excludes the allocation frame.
Result reads remain nonblocking; there is no GPU wait, Flush or image readback.
Pending results are published in OpenCompositeInput.log. They are never consumed
and silently dropped by the separate start call.

Each player invocation gets a token. The GPU trace initially has no engine
frame/eye identity. At the single world invocation inside that same call, the
controller binds the actual sequence, eye, phase, attempt and policy exactly
once. Missing/duplicate worlds, wrong policy or changed attempt invalidate the
trace. An eye whose quota is already ahead is discarded without consuming
quota or publishing an orphan. This avoids predicting a later world identity
from an earlier entry and preserves balanced asynchronous sampling.

GPU and CPU receipts retain both the player token and observed world sequence.
The analyzer joins world/draw/compute receipts by sequence and phase windows by
token. It requires exclusive ownership acquisition/release, closed native timer
at release, identical player-view bounds, complete stage partitions and at
least three traces per eye per phase. The coverage-end event is now emitted at
completion, before the next player's diagnostic entry, rather than deferred to
the following world entry.

The first three windows and suppression policy remain unchanged. The fourth
window disables the automatic timer lease and uses native timing only. No
shader, shader cache, CS DLL or rendering settings change. AFW preparation and
generation remain off. A named stage cost includes GPU scheduling/idle time
inside its boundaries and timestamp overhead; it is not all removable work.
Unobserved optional stages remain unknown.

## Validation and next run

Release Input/backend builds, 110 Python tests, native-entry byte audit and
old/new export checks pass. Hardware and WARP debug tests each pass 9,216 pixel
comparisons plus the timer/scope tests. Added cases exercise refusal to acquire
an open compositor timer, native timing when the compositor timer is closed,
automatic begin/Submit callbacks during a native interval, actual world binding
after entry, rejection of missing identity/wrong phase/wrong policy/rebinding,
discarding an unwanted eye, and ownership release. These validate the mechanism;
successful in-game stage measurements remain pending.

Artifacts/deployment: `tests/artifacts/v52-native-frame-timer/`.
V51 rollback: `build_clean_vs/afw_backups/20260919-v52-native-frame-timer/`.

Use the same outdoor save/view for about 90 seconds after phase switching
starts, then exit normally. The fourth window remains deliberately separate
from the ordinary savings comparison. No shader recompilation is expected.
