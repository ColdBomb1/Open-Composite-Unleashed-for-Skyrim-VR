# v27: verify the original world/UI boundary

**Superseded startup:** the first live run exposed an early draw-hook ownership
collision and worker-thread attachment. See `AFW-v28-menu-observer-startup-20260910.md`
for the crash evidence, corrected Input deployment, and rearmed test. The successful
second v27 run had no capture marker and produced no menu samples.

The requested result remains correct current per-eye UI with second-eye world
color suppression during ordinary world-backed menus. This change prepares the
missing producer evidence. It is **not completed AFW menu rendering**, and does
not change menu eligibility, reconstruction, history, hand masks, or recovery.

## Boundary findings

Source inspection and the existing v12-v15 original final-color captures establish:

- `dx11compositor.cpp` passes submitted/post-UI color into `ASWProvider::CacheFrame`.
  There is no qualified UI-free world image or same-eye UI color in this path.
- The captured scene chain includes CopySubRegionCS, cinematic HDR processing,
  and the late CopyDynamicFetchDisabled draw. The latter writes the same resource
  subsequently submitted in the v12 samples. Its full SBS viewport, t0, no DSV,
  ONE/SRC_ALPHA RGB blend and neutral `(0,0,0,1)` source are observed facts.
- All those inspected UI crops were empty. They do not establish visible menu
  coverage or rule out earlier UI already present in the destination. Adding an
  overlay to the existing historical image would not remove such earlier UI.
- `CaptureBridgeResources` exports motion and main depth, not the menu images.
  CommonLib's actual VR color-target enum has PROJECTEDMENU/HUDMENU/FADERUI and
  WORLDUI0..6. Color target names differ from similarly named depth slots. Neither
  a name nor a raw `.texture` identifies the resource viewed by an SRV.
- OC still disables suppression in render control, independent eligibility, and
  native runtime; Input independently excludes menus; XrBackend selects native
  menu output. Removing only the last gate cannot achieve world-render savings.

The first three points concern observed boundaries, not a proof that every Skyrim
or mod UI element shares a single layer. No CS source or installed CS DLL changed.

## Implemented evidence collector

`AFWMenuBoundaryCapture.h` owns two bounded original menu-frame captures independently
of NativeMaterialTrial. It reuses MaterialOracle's state serialization and staging,
but never calls its Control, material/coverage producer, or native-frame lease.

The marker is **`MenuBoundaryCapture.request`**. Do not rename it to AFW*.request:
that prefix intentionally claims legacy diagnostic ownership and would prevent the
persistent native-hand runtime from activating. A real runtime integration test
covers this marker alongside the existing passive parallax observer marker.

Selection starts after a world-backed menu has remained open for two seconds.
Each frame captures both eyes. There is one bundle in flight, at most 128 MiB of
payload per bundle, bounded identities/events/metadata, an event query, and at most
one nonblocking staging Map per frame. File writing is asynchronous. A three-minute
deadline starts when a world presentation is first observed. Readback continues
after menu close; missing eye pairs fail explicitly. No artificial world draws,
render skips, performance controls, or gameplay warmup exceptions are issued.

Recorded evidence:

- Named Render/Dispatch order; actual draw/dispatch resource and view identities;
  PS/VS/CS constants; geometry buffers; viewport depth range, scissor, raster,
  predication, sampler, topology, blend state, and draw arguments.
- Native named color-target texture and SRV-resource identities at the frame and
  at observed image draws, with COM references preventing identity reuse.
- Same-grid, unresized central 512-square source and destination-before/after
  crops for both eyes; a full t0 image for the first final copy when it fits the
  separate 64 MiB source limit and leaves submit headroom.
- Original per-eye submitted color/rect/resource/flags/color space before OC's
  warp cache, correlated with the exact AFW control sequence and main-depth identity.
- Published suppression state and cumulative reduced draw count. These are
  receipts of the existing policy, **not a GPU performance measurement**.

Independent passive subscribers keep named scopes and compute observation alive
when the native runtime pauses. They do not publish rendering permissions. The
ordinary no-marker path performs one startup marker check, no GPU staging or
pipeline queries for this observer, and cheap inactive callback checks thereafter.

The existing omission limits remain explicit: unscoped events are metadata-only
and bounded, Copy/Clear APIs and VR FakeDispatch are not directly observed, mono
resource eye assignment is not guessed, and central crops cannot certify all UI.
Unknown/unsupported/over-budget cases fail or record omissions instead of gaining
rendering permission. Original calls retain their prior forwarding chain.

## Verification and live test

Curated OC and Input Release builds succeeded. Hardware and WARP D3D11 debug tests
verify asymmetric eye colors, neutral/opaque/translucent UI, unchanged before/after
pixels, byte-exact draw-to-submit correspondence, nonblocking completion across
menu close, missing-pair rejection, a bounded deadline, and independent compute
pause. FinalColorHooks tests cover passive/native pause and exception isolation;
the preexisting final-color GPU fixture also passes. Runtime integration tests
verify the marker does not seize diagnostic ownership. Detailed run receipts and
deployment hashes are stored beside this document's associated backup manifest.

One purposeful run: load the usual save, let AFW initialize normally, open Journal
and leave it visible for about 15-20 seconds, then close it, allow several seconds
for pending writes, and quit. Exact frame timing is unnecessary. This run answers
whether visible UI is in t0 and whether the final destination already contains it;
it does not benchmark AFW savings. Analyze MenuBoundary's completed bundles with
`tests/afw_menu_boundary_audit.py`, inspect both-eye images/state, and preserve logs.

## Next production step, conditional on evidence

If the late boundary actually owns the affected UI: capture qualified world color
before its first UI write, retain current per-eye UI with its observed geometry and
color domain, reconstruct only world, then apply the original blend in the same-eye
coordinates. ONE/SRC_ALPHA means RGB contribution plus destination transmittance;
conventional source-over would be incorrect. If UI is already in the destination,
trace that earlier writer instead of overlaying another copy or subtracting pixels.

Only after producer qualification should the OC/Input suppression, native runtime,
history input and XrBackend output contracts be updated together. Keep loading,
main menu and invalid resource domains distinct. Preserve the validated native
hands and history-first world ownership. Measure incremental retained-layer/copy/
composite GPU cost with lightweight timestamps separately from capture, and verify
second-eye world suppression while menus are open. Terrain depth and DLSS remain
separate follow-ups; settings were not changed by this boundary investigation.

## Installed receipt

Deployed to both game and Vortex with SkyrimVR closed. Exact previous DLLs,
both INIs, CS user settings, and Input/SKSE/CS logs were copied and hash-verified in
`build_clean_vs/afw_backups/20260910-193133-menu-boundary-v27/`.
`before.json` maps each backup to its target; `deployed.json` records sources and
new hashes. Settings and logs were verified unchanged after deployment.

- OC SHA-256: `939E8F81EAA798B77FBF2DDC31164BEC4B43F8E9002046908C5BBC1DE3F74C4B`
- Input SHA-256: `59C2D31E6E0D2D909C60A139D9ABA1425CE43CC584D0AAD77E20E6EE6939401F`
- Only `MenuBoundaryCapture.request` was armed. No live v27 run yet.
- Final menu tests: 49,194 checks on each of hardware and WARP, D3D11 debug enabled.
- Final runtime integration: 1,447 checks on each backend; 13 Python wiring tests.
- FinalColorHooks lifecycle/forwarding tests passed; existing final-color hardware
  debug fixture passed 961 checks.
- Synthetic pixel-audit report/previews: `tests/artifacts/v27-menu-boundary-fixture/`.
  These are synthetic fixtures, not in-game quality or performance evidence.
- Curated/broad compositor diff was checked: only the preexisting FP mask serial
  bookkeeping differs. No broad-tree-only code was copied into production.
