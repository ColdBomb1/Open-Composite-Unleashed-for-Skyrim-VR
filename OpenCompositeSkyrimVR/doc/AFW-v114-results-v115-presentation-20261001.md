# V115 completed and visually accepted (2026-10-01)

V115 COMPLETE was logged at 04:18:21.452: 1,536 reconstructed stereo pairs,
1,536 physical submissions per eye, 768 selected source frames per eye, one
menu reset and 523 post-reset pairs. There were no stop receipts. The user
answered "No flashing or new visual problems" for the active reconstruction
period, including hands, moving NPCs, peripheral edges and UI. This is the
first successful displayed finished-partner quality result, rather than the
return to native rendering at diagnostic completion.

Archive: tests/artifacts/v115-finished-presentation/run-20261001-042034.
Its result and original log/deployment hashes are preserved. V93 backend,
V88 Input game/Vortex and the exact prior INI were restored and verified at
04:20:35.0304384 after the game exited. No game process was left running.

This does not establish complete one-eye Skyrim postprocessing or whole-frame
GPU savings. Unused upstream partner postprocessing, unsupported native work
and the diagnostic native-menu/reset path still remain. The component timing
excludes substantial work. The requested ordinary native/V93/new comparison
must use equal display output and settled sampling; expanded-canvas native is
a separate reference, not ordinary native rendering.

V116 working-source copy cleanup is described in
AFW-v115-accepted-v116-source-ownership-20261001.md. It is locally validated,
not deployed and not a replacement for the remaining postprocessing work.

---

# V114 color boundaries confirmed; V115 finished partner presentation

V114 completed 1,040 accepted frames, 520 per selected physical eye, with one
menu reset and 78 post-reset frames. Completion was logged at 03:51:55.358 on
2026-10-01. There were no stop receipts. The user saw white flashing until
opening/closing the menu, then normal rendering about one second after closing.
The diagnostic cancelled its reductions at completion; that return to normal
was native rendering, not successful displayed reconstruction.

All 24 original eye images were saved: two consecutive stereo pairs at each of
three matching stages, before and after the menu. Every game-final to actual
OpenXR copy was byte-identical. The real eye contained the expected scene; the
incomplete partner contained mostly sky and small retained geometry, already
before final UI. The copied pixels explain the bright flashing without a new
white-producing post effect. The completed reconstruction was still offscreen.
The archive contains original files as hard links, stage comparisons, hashes,
logs, result and a contact sheet:
`tests/artifacts/v114-xr-color-capture/run-20261001-035518`.

Accepted runtime Submit receipts also confirm that final submission occurs
inside RenderPlayerView with all audited leases restored. World/player receipt
identity and restoration remain essential; the parent function need not return
before consuming a sealed packet. V114 recorded worldConfirmed=2,029,636,
depthConfirmed=1,425,823, deferredReduced=1,040, nativeGroups=314,146,560,
issuedGroups=157,248,000, selectedDepthDraws=7,280, selectedPlayerDraws=26,000
and retainedVertices=128,983,920. Component timing excludes significant work and
is not a complete frame comparison. No displayed quality or GPU savings pass.

Baseline V93 backend, V88 Input game/Vortex and exact prior INI were restored
and verified at 03:56:32 before implementing V115.

V115 introduces `OpenOVR/Compositor/AFWFinishedEyePresentation.h`. A completed
partner packet has an exact immediate context, sequence, resource generation,
physical source eye and target crop. At the first physical Submit, the packed
postprocessed world and both same-eye UI planes already exist. The backend
consumes the selected eye even when it is physical eye one, before releasing
eye zero to XR. It publishes the world/player/UI result only after successful
reconstruction. Original physical submission order remains zero then one.

The partner takes an exact CopySubresourceRegion into its OpenXR display crop.
Encoded UNORM bytes are preserved for typed or typeless sRGB swapchain images;
there is no gamma conversion. The completed partner bypasses compositor AA,
upscaling, CAS and sharpening. No per-frame image readback or capture is armed.
The original source and pixels outside the display crop are unchanged. Stale,
duplicate, wrong-device, wrong-generation and wrong-layout packets are rejected.

GPU hardware and WARP tests exercise both physical source eyes, first/second
partner submission, typed/typeless linear/sRGB destinations, asymmetric nonzero
crop, exact encoded pixels, unchanged guard/source pixels, invalid identities
and menu reset/re-prime. Existing actual Utility and instanced tree depth tests
remain green with zero D3D warnings. Production backend and test executable
built successfully. Six final-DLL configuration/parser cases and twelve actual
readiness export checks passed without VR initialization. Unchanged shader,
producer depth/reduction and scope proofs were reused after hash verification;
the new presentation control was tested freshly.

This is a first displayed reconstruction quality test. It still retains unused
upstream second-eye postprocessing and unsupported native rendering families.
Menu uses native rendering/reset/re-prime temporarily in this diagnostic. That
is not the final menu solution. The standing goal remains an entire one-eye
Skyrim/post pipeline, correct per-eye UI with AFW active, completed reconstruction
with no subsequent partner postprocessing, and settled native/V93/new timings
at equal output. DLSS remains deferred.

The bounded V115 test completes after 1,536 fully released reconstructed pairs
and at least 64 post-menu pairs, or at a cap of 4,096 pairs. It withdraws
reductions after releasing the final complete pair. Frame counts schedule the
diagnostic; readiness remains receipt-driven. No fixed startup wait was added.

Artifact: `tests/artifacts/v115-finished-presentation`. Guarded deployment and
rollback: `tests/deploy_afw_v115.ps1`, `tests/restore_afw_after_v115.ps1`.
Deployment at 2026-10-01T04:12:35.1841232-04:00. Backend SHA256:
`f7160b39ccade5f714cbea311c13565a832bb1e4e03edd9fdd72accf7203b8f3`.
Production Input remains byte-identical to V113:
`ec347c60538bdc73e1ada2ca6dd4886ffbf2d1f58c4dd9b38bbf0931ed82c795`.
Test INI remains `b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8`.
Five request markers include the new `FinishedEyePresent.request`.

Headset test pending: usual outdoor save for about 45 seconds; move, strafe,
turn and move hands/weapon while watching NPCs. Open the menu after about 12
seconds, close after a couple seconds, then continue moving. Note flashing,
missing world/hands, moving NPC edges, peripheral seams and UI changes during
the active early portion. Quit and report. Archive logs/deployed hashes before
restoration. Require actual completed partner submissions, both selected eyes,
nonzero reductions and successful menu re-prime; normal rendering only after
withdrawal is not a quality pass.
