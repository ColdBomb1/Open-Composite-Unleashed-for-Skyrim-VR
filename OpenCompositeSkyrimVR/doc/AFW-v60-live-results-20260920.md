# V60 actual AFW: visual feedback and invalid performance profile

Frozen run: `tests/artifacts/v60-live-runtime-warp-20260920-180017/`.
Capture verified all 32 installed hashes, 209 V60 evidence files and the
Community Shaders settings. Original logs, source snapshot and report are retained.

The user reported mostly expected output, but a duplicated narrow strip of
face/body in the moving NPC's direction of travel in the warped eye. Native
hands and UI were not reported broken. The two screenshots show the scene;
the moving artifact is primarily the user's observation, not a proven cause
from a still image. Screenshot overlay values are not controlled timings.

The runtime profiler produced **zero frames, zero per-eye controller receipts,
and no completion**. The report is invalid; V60 provides no usable stage cost
or saving percentage. Installation logged ready=true and the backend timer
initialized, but that does not demonstrate controller execution. The existing
AFW path did execute, with current/temporal output, history-first native hands,
and world-color skipping. All seven core shaders loaded from build bytecode.

Source review found that V60 assigned the controller owner to the thread that
handled DataLoaded installation. Player/world hooks reject other threads. V59
instead acquired ownership at a validated world callback. V60 did not log the
installer ID, so the logs cannot directly prove the mismatch. V61 removes that
unsupported assumption and logs installer, validated owner, player entry and
backend caller IDs, with bounded startup/bridge diagnostics.

V60 changed no warp algorithm. The residual NPC issue matches a limitation
already recorded in V31/V32: depth-consistent history can retain old animation
color while newly exposed pixels use the current eye. V61's exact-shader fixture
reproduces this: translated textured geometry at unchanged depth yields old
texture in the overlap. This establishes a mechanism, not proof that every live
NPC artifact has the same cause. V32's rejection of old foreground during the
last spatial fallback remains necessary and is preserved.

The rendering-only cycle remains closed. Continue with actual AFW integration,
generation costs and visual validation; do not infer a net saving from V59's
gross rendering-only percentage or reopen minor isolated render probes.
