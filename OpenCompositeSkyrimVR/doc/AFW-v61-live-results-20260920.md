# V61: NPC accepted, view edges and runtime integration still need work

Frozen run: `tests/artifacts/v61-live-edge-feedback-20260920-191413/`.
All 32 installed hashes, 248 V61 evidence files and Community Shaders settings
verified. The user reports moving NPCs now look good. Remaining reported issues
are lines and other artifacts at view edges while strafing or thumbstick turning.
Screenshots show a vertical transition, stretched border pixels and a large
missing sky region in the reconstructed eye.

Both eyes logged MovingHistory with history-first, game motion, camera motion
and current-eye input available. Keep the V61 NPC fix. This is live visual
acceptance of moving NPCs, not a new acceptance of every other render feature.

The profile is again **invalid**, with zero samples and no controller receipts.
No GPU saving or generation-cost result can be claimed. V61 diagnostics establish
the installer was thread 85660, while validated world/player/backend calls were
97180. The V61 owner correction worked. The first controlled world then failed
`scene_binding_entries`, slot 33, `patch_changed`, at sequence 742. Controller
reductions stopped; the existing AFW reconstruction path continued.

The backend installed its OMSetRenderTargets/RTUAV hooks at gameplay entry
(19:08:37), after the Input controller had captured its patches at DataLoaded
(19:08:28). These two modules own distinct MinHook instances. Their legitimate
chain change invalidated the controller's original entry fingerprint. V62 waits
for explicit backend RT-hook readiness before attaching its observers, retaining
the hook-loss guard rather than accepting arbitrary patch changes.

The runtime GPU timer also assigned thread ownership during query-pool creation
at compositor setup. An offline cross-thread setup/render fixture reproduces
failure to begin. V62 acquires ownership on its first valid immediate-context
Begin; wrong contexts still cannot acquire it. The exact V61 setup-thread ID
inside the timer was not logged, so this is a reproduced lifecycle defect, not
a directly observed second thread mismatch in the live log.

Sky source review found clear depth being projected as a finite far-plane
surface. Real yaw can exceed the four-ulp projected-depth tolerance. Current-eye
gather rejected clear sky, and final fill reused the failed depth test, yielding
black outside stereo coverage. A new exact-shader test reproduces the black
border. It also covers the first fallback skipping a valid nearest border texel.
These mechanisms can explain the screenshots, but not every possible edge
artifact is established from still images alone.

Rendering-only optimization remains closed. Continue actual AFW integration,
quality and measurement with the next combined live check.
