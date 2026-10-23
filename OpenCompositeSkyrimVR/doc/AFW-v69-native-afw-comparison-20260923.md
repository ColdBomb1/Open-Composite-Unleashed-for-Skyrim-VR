# V69: paired native stereo and complete AFW measurements

V68 is the user-accepted visual baseline. The user now requests maximum practical
performance improvement and native rendering time in every comparison. V69 first
repairs measurement and establishes a paired baseline. It makes no new speedup
claim and changes none of the seven accepted warp shaders.

## Timer correction

The old timer requires the player-view return before the first eye submission.
That function can enclose submission/frame end, leaving playerEnd and renderEnd
unset. A real D3D11 regression reproduces the rejection with the old timer, then
passes after making that return optional metadata. The rendering endpoint is
the first eye submission, and the total endpoint remains before overlay building.
Identity, successful output, stage balancing and timestamp validity are still
mandatory. Rejection logs now include failure bits. V68's 280 rejected samples
cannot be recovered into performance evidence retroactively.

OpenXR pacing/pose wait is a separate measured stage. Reports subtract that
interval from rendering and total application work. Remaining elapsed GPU
intervals may include CPU submission starvation; they are not shader-busy counters.
The headset compositor and overlays outside the endpoint are not measured.

## Paired comparison

A one-shot NativePerformanceCompare.request containing `V69 native-afw-abba`
plus a newline arms the comparison once current AFW gameplay is qualified. Its
name does not claim the Input plugin's exclusive AFW diagnostic ownership.

The four phases are native stereo, complete AFW, complete AFW, native stereo.
Normal AFW resumes afterward. Both eyes remain visible. Shadows, effects, scene
content, resolution and user settings stay the same. An in-memory native control
temporarily bypasses AFW rendering suppression, native-layer preparation, cache
copies and reconstruction; it does not write AFW off into the user's settings.
The normal engine renders both views. Accepted native samples require both eye
submissions, native bridge control and zero AFW stage calls. AFW samples require
the current control identity and successful full output. Menus/loading cannot
qualify either mode. Native phases are comparison controls, not a visual fix.

Phase changes happen only at player-view entry after the previous query resolves.
History is invalidated when switching modes, then the existing native-pair
recovery/readiness logic requalifies AFW. The first 64 qualified outputs per phase
are excluded from measurement. This settling window is not a rendering-readiness
delay. Thereafter one nonblocking query set samples every fifth eligible frame.
Each native phase needs at least 128 samples; each AFW phase needs 64 per source
eye. Phases also require at least 480 qualified frames. A phase cannot wait
indefinitely: 2400 attempted outputs or loss of qualification after settling
aborts it, with normal AFW restored at the next frame entry.

The report validates complete ABBA, phase/mode identity, both-eye quotas, engine
policy receipts, complete AFW stage calls, native purity, exclusive-stage sums,
finite ordered endpoints and separately recorded pacing. Native controls drifting
more than 10% invalidate the net comparison. Rejected samples never enter means.

Results include native rendering and native total, AFW rendering and AFW total,
additional compositor cost, net saved milliseconds/percentage, per-phase mean,
median and p95, and exclusive/inclusive AFW stage costs. Inclusive parents must
not be added to their children. Phase means are equally weighted for net savings.
V59's rendering-only 32.46% result is not a substitute for these measurements.

## Validation and next run

The release backend build reuses all seven shaders. Hardware and WARP debug
fixtures each pass 443 checks covering the enclosing-return regression, native
pipeline contamination, missing output, timing stacks and bounded ABBA lifecycle.
The old timer fails the new ordering test. The targeted Python suite passes 45
tests, including malformed/incomplete/drifting comparisons and net arithmetic.
Only the backend DLL and the new one-shot request are deployed; Input stays V62.
The V68 shader binaries, source and visual settings are preserved exactly.

Load the usual outdoor save, keep the viewpoint reasonably still for about
90 seconds, then exit normally. Avoid menus, save reloads and locomotion during
this measurement. No manual mode switching is needed and no blank-eye phase is
expected. NPC motion may continue naturally; the two native controls check drift.

After the run, freeze logs with capture_afw_run.py against the V69 deployment,
then run afw_performance_compare_report.py on the copied Input/backend logs.
Require a valid paired comparison before choosing the next warp optimization.
Live timing validation is pending. Keep V68 available as the accepted rollback.
