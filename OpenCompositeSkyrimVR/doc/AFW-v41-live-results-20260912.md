# V41 live result — September 12, 18:09 run

The benchmark, deferred-dispatch validation and separate detailed attribution
all passed. There are 605 accepted untraced GPU samples after one shader/
entrypoint discovery restart, and 48 detailed GPU traces (six per eye per block).
No lost policy or rejected deferred receipt. Native rendering and release of
the dispatch policy were logged after the comparison finished.

## Rendering result

| Run | Native stereo | Qualified single eye | Reduction |
| --- | ---: | ---: | ---: |
| V40, Lighting helpers | 10.084123 ms | 7.412404 ms | 26.4943% |
| V41, Lighting + deferred | 10.012086 ms | 7.108970 ms | 28.9961% |

V41 saved 2.903116 ms in the render interval, ending before the first eye's
compositor submission copy. Render plus submission was 10.058735 -> 7.150600 ms,
a 28.9115% reduction. Primary block render means were 9.932481, 7.014813,
7.203127 and 10.091691 ms, respectively; sample counts 122, 173, 189 and 121.

The measured reduction improved by 2.5018 percentage points compared with V40.
These are different runs, so neither the 0.303435 ms candidate-time difference
nor the percentage-point change is an isolated measurement of deferred's cost.
The primary comparison is valid within V41; movement/workload and scheduling
variation can affect comparisons across runs.

35% on V41's baseline requires 6.507856 ms. The remaining gap is **0.601114 ms**.
AFW preparation/generation remain disabled; full AFW must also pay those costs.
This is not a full theoretical limit or a claim of 29% end-user AFW savings.

## Deferred receipts

Every sampled primary frame qualified exactly one deferred dispatch, with
18–19 receipts for each eye in every block. All baseline receipts retained
208335 groups (645x323). All candidate receipts issued 104329 (323x323), a
49.9225% reduction in launched groups. Both eyes participated, no rejections,
one tagged deferred shader, unchanged baseline group counts. All 50 receipts
logged across the diagnostic pass also matched their arm; the timing report
accepted 48 actual traces separately.

These CPU receipts prove dispatched group counts. The shader's GPU resolution
guard can still run two pixel strips on a domain mismatch; its branch choice
was not read back in this run. Exact per-eye output and fallback correctness
were tested before deployment. The report does not equate groups with pixel
work in that fallback.

## Remaining work

Separate instrumented candidate scopes: compute 1.367868 ms, retained indexed
helpers 0.578219 ms, tonemap 0.262656 ms. Residual before world 0.878632,
inside world 0.546295 and after world 0.771925 ms. These are not guaranteed
removable costs, and instrumented values must not be mixed with primary timing.
Fog/other-final were unobserved. Utility inside world was 0.011093 ms, which
does not identify the cost of all depth work.

Next concrete candidate: selected-eye subsurface-scattering compute. Installed
settings enable SSS (SSMode=1, BurleySamples=16). The installed 8x8 SSS entry
contains Burley and horizontal/vertical separable variants. Unlike deferred,
these read neighboring pixels and use temporary outputs, so qualify the actual
compiled variant and prove the full producer/consumer chain for each eye.
The separable include's inclusive max-coordinate clamp can reach the adjacent
eye's first column; simply reducing its dispatch without auditing that boundary
is unsafe. Burley uses ClampToEyeUV before converting to pixel coordinates;
verify its endpoint behavior as part of the same audit. Do not blindly halve
all remaining compute or overwrite UI/NPC fixes to meet the target.

## Evidence and installed state

Frozen logs, report, compact summary and installed hashes:
`tests/artifacts/v41-live-deferred-20260912/`.
Input/OC/CS logs ended 18:10; SkyrimVR was stopped when archived. Installed
Input, deferred shader, OC and configuration hashes match V41's deployment
receipt. No code, shader, binary or configuration was changed after this run.
V41 remains installed. The next test should contain a new isolated optimization
or answer a specific unresolved question; this valid run needs no identical redo.
