# v28: fix the menu observer's startup order

Update after the completed v28 run: both menu captures succeeded. Their boundary
analysis and the subsequent installed Journal layer candidate are documented in
`AFW-v29-current-eye-journal-20260910.md`. The pending test and installed-state
sections below describe v28 historically; do not re-arm its heavy capture for v29.

The user reported a save-load crash on the first v27 run and successful completion
of the menu steps on the second. Neither produced menu pixels. The first process
consumed the one-shot marker; the second had no marker and no observer activation.
This does not establish the world/UI composition boundary or AFW menu savings.

## Evidence

- `MenuBoundary-104100-2543600484` contains only the consumed marker and
  `failure.txt`: `menu_owner_thread_changed`. No selected-frame payload exists.
- Crash `crash-2026-09-10-23-48-06.log` reports execution at address zero. Its first
  stack return is Input RVA `0x6D716`, in `Hook_RestoreGeometry`.
- Disassembly of the exact installed v27 DLL shows the preceding instruction at
  RVA `0x6D710` calling the pointer at RVA `0x188988`. The existing DrawIndexed
  MinHook setup passes that same address as its trampoline output. This is
  `g_origDI`; the failing call is the legacy mask redraw.
- v27's new startup path called DrawObserver::Attach before checking whether the
  six existing game draw hooks had installed their trampolines. It could reserve
  those MinHook entries first, causing later original hook creation to fail and
  leave g_origDI null. The legacy redraw did not check the pointer.
- The observer also claimed the first SetupGeometry caller as GPU owner during
  loading. Subsequent render-thread entry therefore failed its thread check.
- The second run's log has no MenuBoundary activation. Native runtime became active
  at 19:50:10, Journal opened at 19:50:17 and closed at 19:50:46. These are existing
  native-menu/recovery behavior, not UI separation evidence.

Frozen crash/second-run logs, capture failure and exact DLL disassembly are in
`tests/artifacts/v27-first-live-run/`. First-process Input log was overwritten by
the second run; the report does not claim a preserved first-run MinHook error log.

## Fix

The observer now waits for all six non-null original draw trampolines, the existing
draw-hook installation flag, and the established native TechniqueProbe owner and
context after normal warmup. It neither discovers/consumes the marker nor installs
hooks during loading. Once attached, its independent lifetime still survives
ordinary menus; this gate does not force native rendering or change AFW policy.

Foreign-thread callbacks return before any immediate-context query or collector
mutation. The legacy mask redraw also requires a non-null g_origDI before changing
pipeline state. Qualified redraw behavior and native hand/history rendering stay
unchanged. No OC, shader, menu eligibility, recovery timer, or settings change.

New tests reject cold/partial hook installation, missing owner, wrong thread,
unready runtime and wrong context. A worker test passes an intentionally invalid
context pointer while an owner-thread menu frame is selected, proving rejection
before context dereference and preservation of the selected pair.

Release Input build passed. Menu D3D11 debug tests: 49,207 checks on hardware and
WARP. FinalColorHooks tests and all 13 native-runtime source-wiring checks passed.
In-game startup with the corrected observer is still awaiting validation.

## Installed state

Input deployed and hash-verified to both game and Vortex, with SkyrimVR closed:
`3B6C7111A872CD5ECC3A44B77FFEDCD354F537947840AB38DC8506A0A97D9660`.
Previous Input DLLs and before/deployed manifests are in
`build_clean_vs/afw_backups/20260910-195422-menu-startup-v28/`.

OC remains v27 `939E8F81EAA798B77FBF2DDC31164BEC4B43F8E9002046908C5BBC1DE3F74C4B`.
Game INI and CS settings retain the handoff hashes. Only
`MenuBoundaryCapture.request` is armed.

Repeat the existing bounded test: load the usual save, allow normal AFW startup,
open Journal for 15-20 seconds, close, wait several seconds, then quit. Analyze the
actual menu source/before/after/submit pixels before implementing production layer
separation. Correct per-eye menus with retained second-eye world-color suppression
remain the objective; observer startup repair is only the prerequisite.
