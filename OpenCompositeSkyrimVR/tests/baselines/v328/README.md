# V328 quality baseline

The user approved this version on 2026-10-23: moving NPCs, UI, peripheral edges and distant water were substantially improved; quality issues mostly resolved. This is the direct native-atlas reduction prototype, not a claim that every native pass runs on a physically single-eye texture.

`result.json` preserves the measured phase medians. The run reached final native but was interrupted by a menu before its completion threshold. The collector correctly rejected formal performance acceptance. The provisional mean phase medians are 24.891 ms native, 15.884 ms render-only and 19.746 ms render plus warp, at 3647 x 3647 per eye. These are queue intervals from player entry, exclude earlier work and are not GPU-busy measurements.

Source, shader fixtures and test tools are saved in this commit. Generated captures/logs/build products are excluded. Local `local-runtime/` preserves content-addressed copies of the exact Input/core DLLs and shader dependencies, described by `assets.json`. Manifests here use paths relative to this directory; loaders require these resolved to absolute paths. These machine-specific binaries are intentionally local and not published in Git. Keep this directory when cleaning test artifacts. Existing full V328 validation and captured V325 replay inputs remain under tests/artifacts.

V328 repairs bilinear depth on proven continuous planes without relaxing motion, player or disocclusion checks. Focused direct rendering/world tests passed on hardware and WARP. The new 32-case analytic plane test fails on the old shader and passes with the fix. Four saved-source replays lost no coverage. No new headset run is required to save this baseline.
