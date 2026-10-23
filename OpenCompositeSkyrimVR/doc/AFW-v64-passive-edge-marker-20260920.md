# V64: repair passive edge-capture startup

V63 produced no image samples. The diagnostic setup was wrong: Input reserves
every `AFW*.request` filename for an exclusive rendering experiment. The new
`AFWEdgeAudit.request` matched that rule, so persistent native-hands/history-first
rendering could not activate. Consuming the marker later in the backend did not
release the latched ownership. The game ran the legacy reconstruction path.
V63 is not usable evidence about the remaining seam or black sky.

The frozen run is `tests/artifacts/v63-live-edge-provenance-20260920-202238/`.
All 32 installed hashes, 235 V63 deployment evidence files and settings matched.
`EdgeAudit-47296-556981843/` contains only capture.txt and request-consumed.txt:
two files totaling 475 bytes, zero samples. Their copies are hash verified in
texture-capture-manifest.json. Logs show no NativeHands composition activation.
The original V63 deployment and live files remain unchanged.

V64 renames the passive observer to `NativeEdgeAudit.request`, following the
existing `NativeParallaxAudit.request` convention. Input's exclusive diagnostic
protection is unchanged. Only the backend DLL needs replacement. A missing
qualified frame now generates a durable failure receipt after 65 seconds of
temporal-renderer observation. This bounds a diagnostic; it does not change
renderer readiness, loading behavior, or shader compilation.

A new integration regression runs the real Input marker discovery, V2 readiness
and backend recorder together using a shared marker constant. With the V63 name,
the test fails because the observer claims policy. With the corrected name,
readiness activates from frame evidence at a constant timestamp, survives marker
consumption, and records/verifies a texture. Old exclusive markers still own
policy. Hardware and WARP debug runs each pass 1,584 integration checks and
12,425 capture checks. The capture fixture also verifies a never-qualified
request reports failure. All 67 Python audit tests pass. Release backend build
reuses all seven precompiled shaders with zero compilations.

No image reconstruction changes are included: V61 moving-NPC selection, V62
sky/edge code, native hands/UI, rendering reductions, Input DLL, settings and
shader caches are preserved. This is not a visual fix or performance result.

The four-sample full-eye capture remains eyes 0/1/0/1 at 10/12/35/37 seconds after
qualification, with a 65-second selection window, 20 planes and 512 MiB payload
per sample. At the current resolution the complete set is about 1.8 GiB. GPU
readback is nonblocking and disk writes are on a worker. Captures perturb
timings, so this is not a performance comparison.

Next run: usual outdoor save, about one minute of short strafes and thumbstick
turns with roofs, trees and sky visible, then exit normally. Freeze with
`capture_afw_run.py tests/artifacts/v64-passive-edge-marker edge-provenance`.
Preserve/hash the new `AFWCaptures/EdgeAudit-*` before further deployment.
Require four complete samples and inspect full inputs, history/stereo/native
stages, current rendered-eye output and own-eye UI before changing shaders.
Use `afw_edge_capture_audit.py SAMPLE --output report.json --images images`.
Bloom remains a hypothesis until the input/stage comparisons identify the seam.
