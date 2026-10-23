# V105 result and V106 packed player-mask correction

V105 did not execute a reconstructed frame. The September 29 09:03-09:05 run
stopped at frame zero with `source_layout`; native stereo submission continued.
There are no usable reconstruction timings or performance results from this run.
The observed allocation was source3594x2683, display2554x2554, as in V104.

Logs, deployment receipt, installed-file hashes, and the user's completion report
are archived in `tests/artifacts/v105-live-world/run-20260929-0905`.
Installed hashes matched V105. The accepted V93 backend / V88 Input / exact prior
INI were restored and hash-verified at 09:10:24 -04:00 before development.

## Cause and correction

`PlayerMaskResolve::Run` returns an R8_UINT texture on the full double-wide depth
grid. It writes only RequestV1.rect, leaving the partner half undefined. The new
Live consumer instead required a single-eye allocation and attempted CopyResource.
Its strict validator correctly refused that mismatch. The previous offline test
incorrectly supplied an already cropped mask, hiding this integration mistake.

The consumer now validates the full packed mask and copies the same selected-eye
box used for finished world color, depth, and motion. Its retained mask is still
single-eye, and the other producer half is never copied or sampled. This adds no
texture, shader, dispatch, or readback. The mask ABI comment now states the full
allocation explicitly; the producer binary and ABI remain unchanged.

Layout failures identify world, depth, motion, or player mask separately. On a
live failure the diagnostic logs each producer texture descriptor, without image
readback. Completed diagnostics no longer reenter configuration/reset checks.
The final completion line also includes the menu/load reset count.

## Verification

The revised test invokes the actual Input PlayerMaskResolve implementation on
captured source coverage/depth, rather than providing a hand-cropped mask. It
reproduced V105's `FAIL source_layout` before the fix. The unselected source planes
are deliberately invalid: magenta color, NaN depth/motion, fully occupied mask.

After correction, hardware and WARP each pass 11285 checks across all four V104
cases using the shipped precompiled shader bytecode. Both eye directions pass;
continuous world color/depth still match the independent offline dispatcher
byte-for-byte. Cropped/wrong-format masks reject without exposing old output or
history; input rejection and successful execution preserve the game state and
append-UAV counter. Both debug devices finish without D3D warnings.

Evidence is in the V105 archive under `producer-regression-before.txt`,
`producer-fixed-hardware*`, `producer-fixed-warp*`, and `v106-backend-build.txt`.
The backend Release build succeeds and reuses all four finished-eye shaders plus
the eleven existing AFW shaders. No shader math, quality policy, source dimensions,
or one-eye rendering policy changes in this correction.

## V106 live check

`tests/deploy_afw_v106.ps1` gates installation on the reproduced failure, all four
actual-producer cases on both devices, accepted rollback hashes, and production
configuration parsing. Exact V104 Input and the existing reference INI are reused.
Only `FinishedEyeWorld.request` is armed. Receipt, binaries, and frozen sources
are recorded under `tests/artifacts/v106-packed-mask`. Installation is confirmed
by its deployment receipt and installed hashes, not by this document.

Load the usual outdoor save, move/strafe/turn for about 40 seconds, briefly open
and close a menu after about 10 seconds, then quit. Native stereo remains visible;
there is no visible phase change. The missing live evidence is both eyes making
progress, consecutive-source history, menu reset/re-prime, and COMPLETE at 1536
eligible frames without STOPPED. Do not repeat V104 geometry/image capture.

Archive logs first, then `tests/restore_afw_after_v106.ps1` restores the accepted
baseline. This remains an offscreen integration check. It does not eliminate the
native second eye or establish an AFW speedup. Component GPU timing excludes native
rendering, boundary copies, depth extraction/mask resolve, player/UI composition,
and submission. The visible HUD includes the extra offscreen work.

After this gate, continue player/UI runtime integration, unresolved source-only
world disocclusions, and native-partner dependency removal. The objective remains
one real eye through Skyrim's rendering/postprocessing, reconstruct the partner,
compose current per-eye UI, and submit both. Only then compare settled native,
accepted V93, and new AFW at equal displayed resolution including all costs.
DLSS remains deferred; the source-only world gaps are not quality approved.
