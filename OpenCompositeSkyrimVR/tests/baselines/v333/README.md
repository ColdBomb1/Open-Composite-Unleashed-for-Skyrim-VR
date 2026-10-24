# V333 performance baseline

Accepted on 2026-10-23 after all six benchmark phases completed and the user reported no new visual problems in water, hands, UI or peripheral edges compared with V332. This preserves the accumulated V329-V333 performance work following the V328 quality baseline (`e34882b`).

At **3647 x 3647 per eye** (7294 x 3647 atlas), mean phase medians were:

| Mode | WithSubmit GPU queue interval |
| --- | ---: |
| Native | 25.209856 ms |
| Render-only | 15.847936 ms |
| Render plus warp | 18.315264 ms |

Net reduction: **6.894592 ms / 27.348796%**. The interval starts at player-render entry and ends after both submissions. Earlier rendering work is excluded; this is not whole-frame GPU-busy time. Scene workload varied across builds, so cross-run changes cannot all be attributed to shader optimizations. The final hands/UI stage decreased from 0.406016 ms in V332 to 0.289792 ms in V333. This run generated 2202 partner-eye images without failures.

The accepted changes cache source usability, fuse water correction with history resolve, share background donor loads, evaluate water material-motion candidates cooperatively, reduce gather shader duplication, and compose world/hands/UI directly into the target atlas half. Resolution, retained player rendering and per-eye UI boundaries are preserved. The architecture remains qualified native-atlas suppression/replacement plus finished-eye reconstruction, rather than a physically single-eye engine pipeline.

The focused hardware and WARP suite passed before the V333 run. Saved-source comparisons and final-composition tests are summarized in `validation.json`. Final composition is not bit-exact on hardware: occasional RGB differences are bounded to one UNORM code; alpha is exact and the other atlas half is untouched. The user approved the resulting image quality. Rejected V334 experiments are excluded from this implementation.

`result.json` records accepted measurements and DLL identities. `assets.json`, `warp-programs.json` and `direct-programs.json` describe content-addressed local copies of the exact DLLs and compiled shader dependencies. Resolve manifest paths relative to this directory before loading. The ignored **local-runtime/** directory is intentionally local, is not included in Git, and must be retained during artifact cleanup. Source, shader fixtures, tests and these baseline records are committed; generated captures, logs and build products are excluded. The V328 baseline remains intact.

The user's normal DLLs/settings were restored after collection. Saving this baseline does not deploy a test or require another headset run.
