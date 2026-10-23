# AFW v26: reuse initialization, never old image data

## Isolated change

The v25 run isolated Terrain Blending depth bias and separately exposed an
18-second menu-close regression. This build addresses **only menu recovery**.
Terrain Blending remains disabled, AFW-only remains enabled, and warp shader
code is unchanged. Correct clean-terrain-depth integration is not deployed yet.

The new 40-byte `OCUAFWNativeRuntimeControlV2` adds a renderer-domain epoch and
menu recovery state. V1 stays available and uses its original cold-recovery
behavior. OC prefers V2 but can safely fall back to V1 with an older Input DLL.

Initial startup still requires the tested 10-second warmup and 8-second priming
interval. Once initialized, ordinary menu suspension can remember that fact,
but immediately revokes visible retention and releases native frame resources.
The compositor's existing menu gate requires two **completed new native stereo
pairs**, followed by its normal reconstruction readiness/recovery checks. Only
then can V2 reuse initialization without another wall-clock wait.

OC tracks bridge generation, context/device, main depth and motion identities,
and their grids through menu frames. Missing/replaced domains, control sequence
discontinuities, loading/main-menu state, disabled options, diagnostics, failed
reconstruction, and session suspension invalidate fast-recovery permission.
Input separately checks depth identity and epoch. Functional faults remain
latched until process restart. Domain changes do not inherit initialization.

All history and current-layer validation remains in place: generation changes
release private visibility/coverage state; BeginFrame invalidates old tuples;
OC invalidates native-hand history at mode transitions; per-eye composition
still needs a current sequence/resource-matched mask and depth. No hand image
or background history is retained across a menu just to speed recovery.

## Performance and scope

- No added scene draws, full-frame copies, shader passes, GPU readbacks, capture
  schedules, or steady-state benchmark queries.
- Domain snapshots also run while eligible ordinary menus are open. This adds
  resource-reference/control bookkeeping there, not world rendering work.
- This does NOT enable AFW world skipping inside Journal/menu presentation.
  Existing native-menu output/suppression gates are unchanged. True
  performance-preserving menu composition remains separate work.
- No DLL from the broad development OC build is deployed. Only the v26 hunks
  are applied to the curated `build_capture_review_source` tree; preexisting
  unrelated first-person mask serial changes remain excluded.

## Verification

- Lifecycle: 143 checks, including repeated short menu cycles, initial startup,
  clock reversal, hard suspension, changed identity/epoch, and sticky faults.
- Cross-DLL contract: 100,079 checks, including malformed V2 and V1 compatibility.
- Menu pair gate: 236 checks, including incomplete/stale/duplicate publications,
  late menu transitions, and session suspension.
- Real native-layer integration: 1,407 checks each on hardware/debug and
  WARP/debug. V2 resumes immediately but rejects previous and missing current
  masks; new snapshots resolve correctly for both eyes. No debug-layer warnings.
- Source-wiring guards: 13 tests, including cleanup and runtime domain gating.
- Curated OC Release and Input Release builds pass. Existing compiler warnings
  outside the changed runtime control remain; not a warning-free build claim.

## Next live check

Start a fresh process with existing settings and no request marker. Wait about
20 seconds after entering gameplay for initial activation. Check hands against
sky and terrain, then open/close Journal several times (including short close
intervals). After each close the improved image should recover within the
normal few-frame pipeline recovery, not after 18 seconds. Move hands/head and
strafe afterward. Quit and report whether artifacts return after menus. Exact
timings are unnecessary; ordinary logs record the recovery state and epoch.

## Deployment receipt

Deployed 2026-09-10 18:02 EDT with SkyrimVR closed. Game and Vortex copies
were individually SHA-256 verified against the final Release artifacts:

- `openvr_api.dll`: `9AC746DF80C97F70810B1EDDF92A996F262B9D5FE05D4BB9B4AE41B432E9C6D4`
- `OpenCompositeInput.dll`: `D83ACF7C6F4B3DD4AB182DC229DF8DB46B50051B50DC4EA685E6EEDE4715F9F6`

Previous game/Vortex DLLs, both INIs, Community Shaders settings and three SKSE
logs were copied and hash-verified into
`OpenCompositeSkyrimVR/build_clean_vs/afw_backups/20260910-menu-recovery-v26/`.
Both INIs and settings were verified unchanged after deployment. Terrain
Blending remains off; no request marker was armed. No Community Shaders DLL or
shader files were replaced. Final rebuilt Input passed all checks above,
including both GPU integration runs after the suspended-clock fix.

## Clean terrain source follow-up

The existing CS plugin API inspected here does not expose clean terrain depth.
Do not deploy the local CS checkout wholesale: it includes unrelated upscaling
and UI changes, and its depth producer differs from installed shader code.

An additional candidate exists: in the inspected TerrainBlending implementation,
`kPOST_ZPREPASS_COPY.depthSRV` remains redirected to blended (unbiased) depth
after `kMAIN.depthSRV` is restored. That SRV is NOT necessarily the resource in
the slot's `.texture` field. The old ASW raw prepass texture bridge is therefore
not sufficient proof of a clean source. Verify the installed producer, freshness,
grid/projection and resource lifetime before consuming it. Ideally merge a
qualified clean-terrain source with final main depth in existing extraction,
preserving late writers and avoiding any additional world-eye shading. A whole
prepass substitution or a global 1.625 depth correction is not equivalent.
