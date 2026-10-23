# V110 result and V111 readiness correction - 2026-10-01

V110 stopped at 00:31:24.864 with zero accepted combined pipeline frames and
`pipeline_frame_not_observed`, after 600 pending frame attempts. It did not
complete. Player selection ran during those attempts; cancellation restored
native rendering. This matches the user's initial visible/invisible hands,
followed by solid hands. No combined world/depth/deferred reduction or new GPU
savings can be claimed from this run. The Journal was opened after the stop,
so this run also does not establish the combined pipeline menu reset.

Archive: `tests/artifacts/v110-finished-pipeline/run-20261001-0032`, with four
live logs, matching deployed hashes, receipt, and failure result. Accepted V93
backend, V88 Input game/Vortex, and exact prior INI were restored and verified
at 00:33:39 before the correction.

The backend readiness export required its legacy output-merger hooks even
though AFW/ASW are disabled in the native source-input test. The test therefore
waited for hooks its configuration never installs. No FPDepth installation or
engine error is logged. The render owner was learned correctly. Direct tests
of the actual V110 backend reproduce false readiness in this configuration on
hardware and WARP; the corrected V111 backend returns true. Null/deferred
contexts are rejected by both. This confirms the readiness mismatch locally;
completed Skyrim pipeline frames still need the next live run.

`AFWRenderBindingReadiness.h` now distinguishes configurations requiring legacy
target hooks from configurations without them. Required, partial, or previously
attempted hook installation still needs matching context and readiness. AFW
benchmark overrides cannot bypass this wait: planned configuration is used,
including `AFWRenderSkipConfigured()`, while the existing active skip getter
keeps its prior semantics. The original backend hook installation conditions
are unchanged. Engine frame authorization still checks the armed eye/sequence,
registered immediate context/render owner and healthy scene-binding observer.

V111 logs the first frame begin or a bounded readiness reason. A pending
pipeline export provides non-authorizing receipt diagnostics (sequence/eye,
depth/world calls, restoration/failures); only S_OK plus the existing complete,
restored, reduced-work checks authorizes a counted frame. Geometry ABI and
pixel, depth, world, deferred and reconstruction algorithms are unchanged.

Local validation:

- Final Input/backend Release builds pass; consumer shader bytecode is reused.
- Actual production backend export: six configurations on hardware/WARP,
  twelve device checks. Native reference and AFW without skip proceed;
  planned AFW skip and active experimental ASW wait; legacy ASW proceeds;
  source-canvas configuration correctly suppresses experimental ASW.
- Scene-binding tests on hardware/WARP: 565 checks each with the late backend
  hook chain, 563 checks each with no backend hooks; 61 callbacks / 20 discovered
  entries, source eye/CB lease restoration and lost-hook rejection.
- V110 pixel/scope/deferred/depth proofs reused after verifying unchanged
  production dependency hashes against its frozen checkpoint. V109 original
  player geometry/collector and V106 world/player/UI consumer proofs remain.
- The parser smoke can run the production export runner in an isolated
  DLL/INI/profile directory, without VR initialization. Parser logs are captured
  before DLL detach because external-state cleanup can otherwise replace them.
  Earlier fixture expectation/log-capture failures are preserved as development
  history; final candidate proofs are indexed by `binding-export-summary.json`.

V111 installed at 2026-10-01T00:48:04.6541398-04:00; four installed files/four markers and all
150 installed shader sources verified at 2026-10-01T00:49:45.955146-04:00. EngineEye INI
and installed shader/cache files were not modified. Backend SHA-256:
`b0810db255d56dc25a2405ff2f9ab1086ea16373b16bedb3bad44da7a707653b`. Input game/Vortex SHA-256:
`a244c6f94c5800dc713f1fb6572fcb0f196275e486ae81ada86b2dbe1d9a3f7a`. Test INI remains
`b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8`.

Next headset run: usual outdoor save, about 45 seconds; show hands/weapon,
strafe/turn, open and close a menu around 5-10 seconds, continue, quit. Native
partner incompleteness/flicker is expected while reconstruction remains
offscreen. Archive live logs/hashes before restoring with
`tests/restore_afw_after_v111.ps1`. Require combined pipeline/consumer COMPLETE,
both physical eyes, actual nonzero world/depth/deferred reductions, restored
state and menu reset/reprime. Runtime verification remains pending.

Next engineering work remains one-eye original post-processing/retained stages,
world disocclusion/foliage gaps, displayed reconstruction/XR, then settled
native/V93/new AFW timings at equal output resolution with every render, copy,
mask, warp and submission cost included. V111 makes no total performance claim.
