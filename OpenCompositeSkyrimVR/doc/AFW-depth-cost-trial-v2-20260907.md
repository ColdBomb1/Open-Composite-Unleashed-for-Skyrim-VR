# AFW depth-cost trial: first-run audit and corrected harness

Completed-run result and next deployed capture are documented in
[material boundary v3](AFW-material-boundary-v3-20260907.md). The corrected v2
trial did execute retained depth and collect all three GPU measurement phases.

## First run: invalid performance comparison

User completed the requested stationary one-minute test. Capture directory:
`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/MaterialBoundary-138788-2242973671`.
Both sample bundles were saved (world eyes 1 and 0); each depth plane is
5156 x 2578 x 4 bytes. They are experimental AFW depth, NOT native truth.

Baseline, stereo-depth and recovery each observed 600 control frames. Mean
cadences were 13.3321, 13.3307 and 13.3328 ms. **This does not measure retention
cost:** stereo-depth issued 0 draws and accumulated 1,532,600 missing-clear
rejections. Including diagnostics there were 4,583,529 missing-clear rejections,
zero issued draws, and zero GPU timing samples in every phase.

The old ClearDepthStencilView/ClearRenderTargetView vtable-slot hooks logged
installation but no clear invocations. D3D11 public entries are mutable (the
draw observer already handles this); a one-time slot write is not coverage.
The matching original clear prerequisite must NOT be removed to force draws.

Separately, `InitGpuTiming(dev)` is explicitly commented out in XrBackend due
to historical microstutter, irrespective of `enableGpuTiming=true`. Publishing
already-completed results from that inactive producer could not yield samples.
The earlier assumption that it was collecting timestamps was wrong.

The 96-event trace was flooded by duplicate PS t14 reads of a slot-zero-only
attachment before any useful later consumers. That earlier candidate likely
corresponds to a Utility shadow mask, not material completion. Shader semantics
are still unverified; no boundary is certified from these bindings alone.

## Corrected experiment (no new displayed warp)

- Dedicated `AFWDepthClearObserver.h` learns up to 8 current public clear
  function bodies at frame/Utility setup/restore boundaries. No runtime vtable
  replacement, threading-mode changes, invented clears or added stencil copies.
  Nested forwarding notifies once after the original call. Conflicting hooks
  fail closed. Existing legacy stencil logic remains otherwise unchanged.
- Clear validity still requires the live main resource, immediate context,
  current control sequence, ordinary full mip-zero DSV and depth clear to 1.
  Logs now distinguish all observed depth clears and matching main-depth clears.
- A separate `AFWTrialGpuTimer.h` supplies opt-in trial timestamps. A 250 ms
  lease must be renewed through `OCUAFWNativeSceneDepthPerfControlV1`; only
  warmup/baseline/depth/recovery renew it. Diagnostic captures and ordinary
  unarmed play do not issue timestamps. The old production timer/OVR hook
  remain disabled. Both A and B have the same timing instrumentation.
- Query allocation requires the experimental INI option plus enableGpuTiming.
  One query set maximum: poll once with DONOTFLUSH, never wait/Flush and never
  overwrite an unread sample. Skip measurement frames if a result is pending.
  End once at a fixed endpoint before overlay construction. Reader reports
  only completed samples with their original frame-begin timestamp.
- These are **elapsed GPU timestamp spans**, including possible CPU submission
  gaps, not pure GPU busy time. Timestamp instrumentation itself may perturb
  cadence; this is a diagnostic build, not a new production optimization.
- Final report explicitly flags no issued depth draws and missing GPU samples.
  `gpu_cost_comparison_available=1` needs issued draws in B and at least 16
  valid GPU samples in each A/B/A phase; it is NOT proof of complete depth
  coverage, acceptable cost, equal scene load, or absence of measurement bias.
- Deduplicate bound-read events within the existing bounded trace. Depth
  snapshot waits for a higher-MRT dependency, not a slot-zero-only shadow-mask
  candidate. Candidate bindings still do not prove shader consumption.

Depth retention remains request-gated and automatically ends at 50 seconds.
No original second-eye color render, private player replay, world warp, DLSS
algorithm, Community Shaders file, or native-layer visibility contract changed.
Retention may affect existing screen-space consumers; observe any visual change.

## Verification and isolation

Input and isolated OC Release builds pass. WARP and hardware D3D11 debug tests:
15,837 checks, 8,664 exact depth pixels, 38 original draw callbacks; no debug
warnings. Tests exercise real original clear -> client clear epoch, synthetic
mutable clear entries and nested original forwarding, inactive-trial rejection,
actual GPU timestamp collection around GPU work, no unarmed query issuance,
no duplicate query endings, retained origin, and both captured depth parities
after 120 repeated shadow-mask candidates. Empty GPU work can have identical
begin/end timestamps on hardware, so the timing test deliberately issues work.

The isolated source was compared before mirroring: only the reviewed backend
timing additions, common ABI header and new timer were changed. Its ASWProvider
and DlssUpscaler hashes remain respectively
`649FD106C1CDBFC9DD499D9DB5BF70F219E6EFD1A1699883CA50D1CC990F82E5` and
`A588D4F52A2EE037FF8CE036CB376E2CE8D84E484AA52B6EBFF19AC47C226760`.
The main development OC binary remains undeployed.

Previous deployed DLLs, INI, run log and isolated backend files are backed up
under `OpenCompositeSkyrimVR/build_clean_vs/afw_backups/20260907-depth-trial-v2`.
Original capture files remain untouched. No commit or push made.

## Next user test

Same outdoor save, headset on, face a fixed scene with nearby objects and hands.
Stay approximately still for **60 seconds after loading**, then quit normally.
No exact movements or button timing are needed; avoid menus during the test.
Warmup 10 s, baseline 8 s, depth retention 8 s, recovery baseline 8 s, diagnostics
16 s, then ordinary AFW. Stop early if uncomfortable. This run must establish
actual depth execution and GPU samples before judging the performance tradeoff.

## Deployment / armed state

2026-09-07 08:50 local: game exited; both DLLs deployed to game and Vortex,
matching hashes verified. INI unchanged (AFW/render skip/native depth experiment
on; DLSS/DLAA/FSR/ASW off; enableGpuTiming true). Sole game-root request is
`AFWMaterialBoundary.request`, version 2, 587 bytes. Prior capture/log preserved.

- OC SHA256: `B544672121A51E7A097D5F6FCAEDE6C28A340EB4DA7B74A280A340E52F56F558`
- Input SHA256: `C6F4FA1354B7B2250CBF185E0611D39721A847A94E641AC5FEDBFAD0CF7586F8`
- INI SHA256: `CD48513F1C0813B81F23BB31AFB149D7686359FB289D29A365BC0A7F177351A1`

Existing native-player and body-probe hardware/debug suites also pass. All
four native-scene-depth exports verified in compiled isolated OC. The corrected
experiment has not yet been exercised in Skyrim; user confirmation is required.
