# AFW native hands v21: opt-in persistent runtime

## Scope

The v20 timed candidate was visually validated by the user: hand/arm motion and
brightness were stable, the offset hand-shaped background distortions disappeared,
and small HUD duplication improved. Artifacts returned when the intentional
120-second candidate ended. See `AFW-native-hands-v20-sky-history-20260909.md` for
the run receipts and the limits of its performance comparison.

v21 separates that rendering path from the diagnostic lifetime. It does not change
the v20 warp shader, add new render passes, or enable another full-world eye render.
It adds `afwNativeHands=false` (default); explicit `true` opts into continuous use.
Live v21 quality, resume behavior, and sustained cost still require user validation.

## Runtime contract and ownership

- New `OCUAFWNativeRuntimeControlV1` Input export and 24-byte versioned control.
  Only exact reply `NativeHandsActive=5` authorizes persistent native hands.
  `S_OK`, other successful HRESULTs, and timed diagnostic replies cannot authorize it.
- OC independently requires AFW, render skipping, native scene depth, eligible
  gameplay, and no DLSS/DLAA/FSR/native-AA or ASW capture. Input also qualifies the
  native resource domain and original draw/coverage dependencies.
- Existing diagnostic control is called first. Any diagnostic request owns the
  process, including an invalid/orphan/conflicting or completed request. The
  persistent mode cannot silently take over a timed diagnostic session.
- Existing diagnostic timers and OC's separate bounded material lease remain
  intact. Runtime authorization has no candidate/recovery timeout and never
  disables `safeToSkip` to obtain a complete native world image.

## Lifetime, suspension, and provenance

The pure lifecycle has Disabled, Waiting, Warmup, Priming, Active, and Faulted
states. Eligible gameplay starts a 10-second warmup followed by 8 seconds of hook
priming. Active has no duration limit. Waiting is not live and owns no native
observers, but configured mode still permits learning the next renderer domain.

Menu/loading/disable, resource-domain changes, and discontinuous OC control revoke
the active lease. Input releases native resources, closes the Fog lease before
control, and pauses technique, final-color, and compute observers when neither
runtime nor an armed diagnostic needs them. Resume requires fresh qualification.

OC tracks resource generation, context/device, depth/MV identities and grids,
mode, and sequence. Mode/domain/gap changes invalidate all native-hand flags and
prepared source interpretation. Native draw exports and Submit check provenance
again. A later eye cannot reinstate a native frame after the same frame failed its
domain check. Ordinary unavailable/offscreen coverage or failed current caches
discard native history for that frame without restarting the 18-second warmup.
Functional observer/ABI/export/context failures fault closed until process restart.

The existing same-eye/current-hand composition and history-first world repair are
retained. Requalification must not reuse a native tuple from the earlier lease.

## Performance boundary

No continuous diagnostic image capture, GPU readback, benchmark queries, receipt
strings, or per-frame filesystem polling are enabled by persistent mode. Existing
user-configured HUD GPU timing is unchanged. Required original player/depth/shadow,
coverage and visibility work remains; its cost is not zero. Production tests and
source review establish the control behavior, not an isolated real-game cost.

AFW-only is intentional. Integration with temporal upscalers remains separate work.
No claim is made that every UI, parallax surface, or disocclusion is solved.

## Verification before deployment

- Input Release and curated isolated OC Release builds passed. Broad development
  OC is not the deployment source; unrelated dirty changes are preserved.
- Pure lifecycle: 30 checks. ABI/provenance contract: 100,067 checks.
- Actual Input core integration: 813 checks each on hardware+debug and WARP+debug,
  including activation beyond 20 minutes, suspend/resume, stale/current visibility,
  diagnostic ownership, functional faults, and no diagnostic timer queries.
- Source-wiring regression suite: 12 tests passed; separate read-only review found
  no deployment blockers in activation, cleanup, provenance, or diagnostic gating.
- Original material tests: 143,524 checks per backend; image-space tests: 524,865
  per backend; scene-depth tests: 21,535 per backend.
- Actual curated warp shader: 67,434 pixel checks per backend, including the v20
  clear-depth/history regression. Material oracle: 279,003 checks.
- Technique observation: 94 checks; Fog technique lease: 77 checks.
- Curated source whitespace validation passed. No commits or pushes made.

## Next live test

Start a fresh process with AFW on, DLSS off, `afwNativeHands=true`, and no request
marker. After roughly 18 seconds of eligible gameplay the validated rendering
should activate and remain active past five minutes. Check stationary hands
against sky, head/hand movement, strafing, thumbstick turning, small HUD elements,
and normal performance. Then open/close a menu or load a save; allow another
roughly 18 seconds for requalification and check that the correct rendering returns.
Baseline artifacts during warmup are expected; a spontaneous return after several
minutes of uninterrupted valid gameplay is not. Exact human timings are unnecessary.

The next user report must confirm this persistent deployment; automated tests and
the successful v20 timed run are not a substitute for that live result.

## Deployment receipt

With SkyrimVR closed, the previous v20 OC and v19 Input DLLs, both INIs, Input/OC
logs and the completed v20 performance report were copied and hash-verified under
`build_clean_vs/afw_backups/20260909-native-hands-v21-persistent/`.

Both DLLs were replaced in game and Vortex staging. `afwNativeHands=true` was added
to both INIs; the remaining options were preserved. Both INIs were verified to
keep AFW, render skipping and native scene depth on, with temporal upscalers and
ASW capture off. No `.request` markers are present and no new capture was armed.

Verified SHA256 in game and Vortex:

- OC v21: `CF74975E4E23C7785AC57E1B107CF29F435F27F8E4AB91494E88605158343EF7`.
- Input v21: `79B912CB6EBA25C1CB6E8CDCD92828BBE0E96629CDE68EB9540B5322943C3766`.
- INIs: `2940DA0B691DD00471B5901F89003B1CBDE2E8E64FD27D42B3D190C76D035CF3`.

Input export-table inspection confirmed both old diagnostic and new runtime
controls are present. Broad and curated shared runtime contracts are byte-identical
(`47056B97DA12248B438091BD384D0A0BA93EF50FCE4572CDA905B24A2EAE9E55`).
The final curated OC rebuild was up to date after all source changes. Root-rerun
regression suites passed with the counts above. User's next test is pending.

## Completed persistent run and remaining parallax report

The following user run visually validated continuous mode and sky hand repair.
The installed DLL hashes still matched the v21 receipt above. Input log records:

- Warmup 21:59:40.038; priming 21:59:50.033; active 21:59:58.030.
- Active until Journal Menu opened at 22:05:52.649, then waiting at 22:05:52.652
  (354.622 seconds continuously active, no timed recovery).
- Several short Journal Menu reopen/close cycles immediately suspended and reset
  qualification. Final close 22:06:14.125; warmup 22:06:14.133; priming
  22:06:24.129; active 22:06:32.132. Next menu suspended at 22:07:54.410.
- Sampled OC composite receipts reported `historyFirst=1`, same-eye native tuples,
  cross-eye body off and world skipping on. No sticky runtime fault was reported.

User: hands against sky had no surrounding distortion. Parallax backgrounds still
show scrunched stereo relief, surrounding-hand distortion and offset HUD duplication.
See `AFW-parallax-and-ui-audit-20260909.md`. This validates the persistent lifecycle
and reported sky appearance, not general parallax or every UI surface. Ordinary
menu suppression of the native runtime must not be confused with suppression of
AFW final-output substitution; the latter has a separate gating defect.
