# V68 visually accepted

The user reports: "that fixed the issue visually. I think this looks good now".
Keep V68 as the accepted visual baseline for subsequent performance work.

Frozen run: tests/artifacts/v68-live-border-quality-20260923-224235/.
All 32 installed hashes, 524 deployment evidence files and restored Community
Shaders settings match. Both eyes logged ViewQuality V68, gameProjection=1,
historyColorBorderPx=26. All seven core shaders loaded precompiled. Native-hand
history-first composition and world skipping remained active; sampled engine
receipts confirm scene reductions with no state/restore failures.

This is visual acceptance, not a performance result. Runtime profiling rejected
280 samples with state_or_identity and accepted none. The run logged normal
OpenComposite shutdown followed by the existing caught XR teardown exception;
do not describe that tail as error-free. No new texture capture was armed.

The next user request is to optimize performance and include native rendering
in comparisons. First repair and validate GPU measurement, then compare full
native stereo with complete AFW in the same scene and run. Report rendering,
AFW preparation/generation, total cost and net gain; do not substitute V59's
rendering-only savings for actual AFW savings. Preserve V68 quality and effects.
