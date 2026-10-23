# V76: retained rendering attribution on separate diagnostic frames

V75's unchanged repeat measured native 10.2088 ms versus full AFW 9.3283 ms,
including all preparation: 0.8805 ms / 8.62% net saving. Its two AFW phases
differed by 1.1687 ms, mostly game rendering; preparation remained near
1.31 / 1.26 ms. This differs from the previous run's preparation variation.
All samples remain retained. See AFW-v75-repeat-results-20260925.md.

V76 measures remaining game passes together before changing their rendering
policy. Coarse scopes reuse the previously audited depth, shadow-mask, light
projection, world, first-person and water boundaries. Read-only shader tags
identify DeferredComposite, Burley and the two exact shadow-raymarch binaries.
The latter tags are now recorded at shader creation even though their old
render-isolation switches remain off. No dispatch size, shader, constant,
target or rendering policy is changed by this diagnostic.

Additional timestamps run only on the existing separately sampled work-counter
frames (every seventeenth successful sample), already excluded from comparison
quotas and averages. Normal timing frames retain the original 18-stage schema
and timestamp stream. Diagnostic CPU child spans are folded back into their
render parent in that schema; separate render-stage rows expose the breakdown.
Inclusive parents overlap their children. Exclusive render stages plus pacing
must equal the rendering endpoint; the reporters validate both GPU and CPU
conservation. Work-counter query overhead can influence these diagnostic spans,
so they are not substituted into the net performance calculation.

The profiler accepts render stages only on the owner thread, inside an active
diagnostic render sample and before its render endpoint. It rejects wrong
stages and invalid nesting. Missing observer ownership cancels the diagnostic
sample. Query pool overflow rejects the sample, never wraps storage. Shader
classification uses existing private metadata, not compilation or reflection
inside Dispatch. Unrecognized shaders remain in the enclosing/residual cost;
a missing observation does not prove zero shader cost.

Validation: release backend and Input builds; 588 GPU timer/ABBA/attribution
checks each on hardware and WARP, including nested conservation, invalid and
overflowing scopes, late calls, and unchanged ordinary timestamps. 68 Python
tests cover performance, diagnostics, separate render attribution, missing or
invalid scopes, nonfinite timings and preserved historical reporting. Eight
precompiled shaders exactly match release compilation and create on hardware
and WARP. All eight also match V75 bytes. Rendering/warp shader sources and
settings remain unchanged; no cache clear. Historical report reproduction and
installed-file/backup hashes are recorded in the deployment evidence.

Next test: usual outdoor save, headset worn and viewpoint reasonably steady
for about 90 seconds without menus/reloads, then exit. Both eyes remain visible;
AFW resumes after native/AFW/AFW/native comparison. Native baseline, all AFW
preparation/generation, 64-frame transition exclusion, quotas, deferred logging
and 10% native drift limit are retained. No live improvement is claimed for
this diagnostic build. No further unchanged repeat is queued.

After the run, capture using tests/capture_afw_run.py with deployment folder
tests/artifacts/v76-render-pass-attribution and label native-afw. Run all three:
afw_performance_compare_report.py, afw_submission_diagnostics_report.py, and
afw_render_pass_report.py. Preserve invalid/unfavorable outcomes. Select the
next optimization from measured retained costs and its native-player lighting
dependencies, not from the fastest phase or an assumed 35% target.
