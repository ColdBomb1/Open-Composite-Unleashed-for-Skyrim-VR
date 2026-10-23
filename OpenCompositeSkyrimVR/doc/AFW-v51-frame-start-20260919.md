# V51: observable frame-trace starts and pre-depth retry

V50's untraced comparisons pass at 31.9853% gross render savings. Its new stage
profile produces no accepted traces. The boolean start API cannot identify why.
V51 addresses this observability gap while preserving the V49 rendering policy,
the four measurement windows, all native hooks, shader files and cache.

`OCUAFWRenderFrameTraceV2` returns a distinct result for disabled mode, missing
timer, wrong thread, frame mismatch, missing context, failed or closed timer,
completed render, duplicate start, invalid metadata, query allocation and
allocation failure. V1's boolean ABI remains available. The Input client requires
V2 for this diagnostic. It logs the first occurrence of each result per boundary
and phase, keeping logging outside the normal timing windows.

Player-view entry remains the preferred start. If no trace starts there, the
already-hooked native depth entry retries while inside player view, after
re-reading sequence and selected eye. Accepted traces record `start=player_view`
or `start=depth_prepass`. The report refuses to compare different accepted start
boundaries. A depth-start trace leaves preceding work in the unclassified
`outside_world` interval; it does not recover missed water or other earlier
stage timestamps. Unobserved optional stages remain unknown.

The timer excludes every start attempt in a query-allocation frame, including
the later retry. This closes a latent measurement-contamination bug introduced
by allowing retries. No GPU waits, flushes, extra disjoint queries, render-state
changes or changes to eye suppression are added.

Each completed diagnostic block logs its accepted starts per eye. Fewer than
three produces an explicit failure. The report joins these counts to frame
receipts and continues to require complete GPU/CPU/policy receipts and at least
three valid traces per eye in every block. A failed diagnostic still releases
the experimental compute policy at the end of the bounded sequence.

## Validation and live check

Release Input/backend builds pass. Hardware and WARP debug tests pass 9,216
pixel comparisons each, existing shader/state tests and coarse-frame lifecycle
tests. Added GPU checks exercise closed-entry rejection, later start with fresh
identity, allocation-frame retries, invalid eye, duplicate start and starting
after the render endpoint. They validate the timer behavior, not the unobserved
live cause of V50's rejection. 109 Python tests pass, including mixed/missing
start boundaries, insufficient/mismatched quotas and zero-sample failure.

Live result: V51 reports `timer_closed` at both attempted boundaries in every
phase, with no accepted traces. The old comparisons pass at 30.8068% gross
render savings. See [V51 live results](AFW-v51-live-results-20260919.md).
V52 replaces this retry strategy with exclusive native player-view timing.

Deployment and validation artifacts: `tests/artifacts/v51-frame-start/`.
V50 rollback: `build_clean_vs/afw_backups/20260919-v51-frame-start/`.
