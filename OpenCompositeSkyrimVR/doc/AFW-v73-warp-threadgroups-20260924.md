# V73 reconstruction scheduling

V72 measured native rendering / total GPU work at 10.5868 / 10.6337 ms,
versus full AFW at 7.6465 / 8.9448 ms. That is 2.9403 ms gross rendering
saving and 1.6889 ms net (15.88%). All 512 samples were valid, with native
control drift of 5.24%. See the frozen V72 live report for limitations.

V73 changes the thread-group layout of history reconstruction, stereo world
depth/color and final native-hands/fill from 8x8 to 8x16. Dispatch dimensions
match, including nondivisible heights. Legacy body and diagnostic atlas kernels
keep 8x8. Every pixel operation, sampling threshold, border exclusion, depth
decision, native UI/hands policy and rendering reduction remains unchanged.

Six group layouts were compared on eight saved 2578x2578 eye captures from
two runs. Each intermediate color result, atomic depth winner, final color,
depth and motion output matched byte-for-byte. Across the five alternatives
this checked 1,595,060,160 pixel tuples. This is comparison against the accepted
algorithm, not an independent native-render correctness oracle.

Short initial timing sweeps were noisy and are retained as exploratory data.
The final sweep queues pre-recorded batches before waiting, alternating forward
and reverse candidate order: 24 samples per layout/capture, 64 full pipelines
per sample, timestamp-disjoint validation and warmup. This avoids CPU starvation
between individual shader dispatches. The active desktop/runtime and hardware
scheduling can still contribute to elapsed time; GPU clocks were not locked.

On this RTX 4090, mean per-capture medians were 0.725328 ms for 8x8 and
0.664927 ms for 8x16: 0.060401 ms / 8.33% less reconstruction time in this
standalone workload. All eight captures improved, ranging from 7.49% to 9.38%.
This is not a measured in-game or total-AFW saving. V72's temporal-eye stage
was only 0.5025 ms; expect a modest incremental gain, not another multi-ms cut.

Hardware and WARP checks cover moving same-depth NPCs, native hand ownership,
sky and historical edge-glow rejection. Pixel operations are also compared
against V72 after removing only numthreads annotations from embedded sources.
Compiled bytecode group dimensions and production dispatch sizes are checked.
48 Python checks cover scheduling, stage accounting, shader cache, readiness,
lighting and mask contracts; V69/V71/V72 frozen reports must reproduce exactly.

Deployment changes only the backend DLL. Input remains V72, external shader
caches and settings stay intact, and all seven core shaders are precompiled.
V73's automatic native/AFW/AFW/native comparison includes both rendering and
preparation/generation costs. Both eyes stay visible and AFW resumes afterward.

Next user test: usual outdoor save, reasonably still viewpoint for about 90
seconds without menus or reloads during the comparison. Then briefly check
moving NPCs, hands, menus, strafing and turning, and exit. No texture capture.
Live V73 timing and visual verification remain pending.

Offline evidence: `tests/artifacts/v73-threadgroup-investigation/`.
Deployment: `tests/artifacts/v73-warp-threadgroups/`.
