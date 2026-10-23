# V125 compact source-eye foundation and allocation mapping

V125's allocation mapping run is complete and archived. The observer was
removed and the exact prior INI and accepted V93 backend/V88 Input hashes were
verified at **2026-10-02T08:54:13.8577163-04:00**. No compact rendering candidate
is installed. Skyrim has not been launched by tools.

The goal remains one alternating physical eye throughout Skyrim rendering and
postprocessing, then AFW generation and direct XR pair submission. The compact
pipeline is not yet implemented end to end. V125 establishes no new savings.

## Completed run

Archive: `tests/artifacts/v125-single-eye-domain/run-20261002-085413-824`.
The resolved report contains 228 creation calls: two startup generations of 114
calls, one renderer, **206 owned texture descriptors and 22 alias property
records**. Both main allocations were 7294x3647, or 3647x3647 per eye.
The independent save screenshot changed from 160x192 to 128x192 between the
generations; the complete target sets are not dimension-identical.

SKSE InputLoaded saw 114 records and DataLoaded 228. Both PreLoadGame/PostLoadGame
pairs remained at 228, so this save reload reused the existing targets. Message
identities were verified against the local CommonLib SKSE interface enum.

The original observer report rejected aliases with no texture pointer. Native
code at dbc5ee..dbc6e4 creates their views from parent target 49 and never assigns
an owned texture to the alias slot. The updated parser validates alias property
dimensions and mip bounds against the earlier captured parent descriptor. This
resolves the report without another run. **Actual native alias view descriptors
were not captured**; the raw log and initial report remain archived. See
`post-run-validation/verification.json` for snapshots, hashes and restoration.

## Creation-domain contract and native instruction replay

`src/AFWCompactCreationDomain.h` is an implemented, locally tested creation
contract, disconnected from live rendering. It separates the original physical
eye grid from scene image count. A compact epoch requires qualification of
creation, shader variants, camera/viewport, feature allocations/dispatch,
cross-eye/temporal ownership, independent targets/UI and submission together.
It cannot fall back to packed native shaders against compact textures.

The single-image width must enter the native creation function **before** its
downsample and mip calculations. Resizing each completed allocation separately
would get odd bloom rounding and alias counts wrong. Independent local map
targets 16/17 and screenshot 76 retain their original widths with an exact
shape check and a private 40-byte property copy. Other arguments stay unchanged;
height and all opaque VR fields are preserved. Book targets derive size from
eye height and need no width correction.

`tests/afw_native_target_replay.py` executes the archived x64 creation body in an
isolated Unicorn 2.1.4 CPU emulator. Unknown calls and global reads reject the
fixture. External allocator, CS, cube and initializer bodies are intercepted
and never executed. It uses explicitly **modeled globals**, not a captured live
global snapshot. The compact counterfactual changes only the width producer's
emulated register result, with independent-width exceptions; no game code or
archived instruction bytes are patched.

Across both startup generations, 104 native caller dimensions match the run.
Ten rows per generation are excluded explicitly: eight external CS shims, one
cube-generated depth target, and the save screenshot's uncaptured changing
preset globals. This is dimension-production evidence, not GPU view or callee
behavior proof. The modeled compact producer changes 75 target sizes at this
grid, with bloom rounding and parent-derived alias sizes retained.

`tests/verify_afw_compact_creation.py` checks the compiled C++ contract against
1306 color property rows replayed from native instructions at seven native and
compact grids. Hardware and WARP each pass 71 actual mip-view cases, including
3647x3647, odd non-square grids, SRV/RTV/UAV parent and subresource identity,
pixel readback and absent compact mip rejection. Native pointers and opaque
tails survive unchanged; no D3D warnings occur. These GPU views are **separate
fixtures**, not observations of actual Skyrim alias views. Twelve parser and
seven replay tests pass.

Evidence and source snapshots: `tests/artifacts/v125-single-eye-domain/offline-target-replay`.
No new headset run is required to validate this offline foundation. The coupled
runtime shader/viewport/history/UI/submission path remains to be implemented
before a compact rendering candidate can be tested.

## Implemented foundation

`tests/prepare_afw_compact_domain.py` freezes all 150 installed HLSL/HLSLI files
in a workspace artifact and stages compact variants of the shared VR and
framebuffer helpers. It does not modify installed shaders or ShaderCache.
`AFW_COMPACT_EYE=0/1` selects a physical camera independently of the sole image
slot. The variants retain VR's two-camera constant layout, place scene geometry
across the full image, use unit texture coordinates, retain the original noise
pixel grid, remove packed-midpoint texture/DR clamps, and use one-eye radial
coordinates. Default framebuffer projection helpers select the physical eye.
The old scoped eye buffer cannot override a compact variant's camera.

This is a source foundation, not a runtime shader selector or readiness
mechanism. Native variants remain necessary for independent targets. Distinct
cache identities and complete permutation qualification are still required.
The staged manifest lists ten cross-eye helper call sites in reflections and
stereo synchronization that need a policy for their missing partner source.
Those effects are not silently disabled or made to sample the compact source
under the other camera. Raw packed coordinates elsewhere, native fallbacks,
feature allocation/dispatch extents, temporal ownership, UI composition and
compact submission are not fully qualified. No compact shaders are deployed.

## Native allocation observer

The archived creation function explicitly doubles requested per-eye width.
VR color properties occupy **40 bytes**, and depth properties **28 bytes**.
The public SE-prefix structures are smaller and must not be used to copy/edit
these native VR arguments. The target-manager pointer is not a renderer pointer.

Color manager RVA 0xdc7980 was already detoured by Community Shaders in the
archive. The observer uses intact native renderer workers 0xdbc440 (color) and
0xdbc860 (depth), with exact entry-prefix checks. It preserves the four incoming
ABI arguments and calls the original once. Full opaque properties are recorded
before the call and checked afterward. Actual GPU descriptors come from the
worker's renderer: color texture offset 0xa60/stride 0x30, depth texture offset
0x21d0/stride 0x98. The static audit now validates 34 instruction anchors.

The observer performs no parameter edits, shader/state changes, GPU image
copies/readback, frame waits or extra image allocations. It logs at most 2048
creation calls plus SKSE lifecycle messages. Overflow/invalid observations
invalidate the report. It covers native color/depth workers, not all direct
D3D feature allocations or view subresources. It is not a GPU-time benchmark.

## Local validation

Hardware GPU and WARP checks pass with the D3D debug layer and no warnings:

- 29 shader compilations per device, including both physical-eye VS/PS variants
  of installed Lighting, skinned Lighting/Effect, Water and cloud Sky. This is
  representative coverage, not every permutation or a material pixel replay.
- 24 GPU helper cases per device cover camera selection, geometry placement,
  UVs across the old midpoint, DR scaling, full-image clamps, noise/pixel grids
  and motion UVs. PerFrame remains 1392 bytes and VRValues 48 bytes with native
  offsets. The DR comparison excludes nonzero clamp insets; live constants
  and those insets still need qualification.
- The actual installed ISFullScreenVR PS matches selected native-eye pixels at
  an odd 97x53 eye grid with nonzero radial brightening/tint. Quantization noise
  is disabled for this spatial comparison. The whole post chain is not replayed.
- Native helper/final-post bytecode is identical without the compact macro.
- Six allocation cases per device preserve original pointers, opaque VR tails,
  original-call count and actual GPU descriptors. A real x64 MinHook trampoline
  forwards the native four-argument ABI and original GPU allocation once. Mock
  workers test the ABI/layout contract; the archived run checks game workers.
- The predeployment suite had nine parser tests covering malformed/truncated records, false/unknown booleans,
  missing/duplicate ordinals, overflow, aliases, and UI/unknown same-size targets.
- The accepted V93 DLL successfully parses the temporary native configuration
  without VR initialization.

Evidence: `tests/artifacts/v125-single-eye-domain/local-validation`,
`domain-audit.json`, and `compact-shaders/shader-domain-manifest.json`.
Configuration smoke is in `local-validation/native-config-smoke`.

## Archived deployment and next action

Only a separate `AFWTargetDomainAudit.dll` was added for the completed run to game SKSE plugins, with
`AFWTargetDomainAudit.request`. Accepted V93 backend and V88 Input binaries in
game/Vortex remain hash-identical. The temporary INI runs both eyes natively,
AFW/DLSS/upscalers off, supersampleRatio=1.0. The exact prior INI, including the
user's AFW and DLSS preferences, is backed up. Installed shader sources/cache,
engine-eye INI and configured headset resolution are not edited. No flashing
or performance-phase changes are intended.

Manual cycle: start normally, reach main menu, load the outdoor save, open/close
the menu, reload the same save once, quit. No timed wait/motion exercise is
needed. Main allocations define generations; a save reload may reuse them.
SKSE messages independently witness save-load events.

The observer log and deployment receipt were archived before restoration with
`tests/restore_afw_after_v125.ps1`. It removed the observer and
restored/verified exact prior INI and baseline hashes even though the initial
alias analysis was incomplete.
The report prepares a non-mutating allocation plan: known matching scene
targets are candidates only, aliases need source/view checks, independent UI
targets are preserved, and matching dimensions alone never authorize a change.

Use the observations to implement the coupled creation/view/shader boundary.
Keep a native two-eye reference at the same per-eye grid for later timing.
Progress to blank, solid and then warp after compact rendering is measured.
