# V44: omit the unused eye's shadow routine

V44 adds a narrow render-isolation experiment on top of V43. The September 18
run passes: 10.062163 -> 7.250496 ms, 27.9430%, with AFW preparation and
reconstruction disabled. Shadow dispatches halve and their diagnostic cost
falls from 0.257664 to 0.128811 ms. Visual shadow quality remains unconfirmed.
See [live results](AFW-v44-live-results-20260918.md); the details below record
implementation and pre-deployment validation.

## Earlier boundary verified in the installed DLL

The installed RC59 DLL has a callable per-eye raymarch routine at RVA 0x34fa80.
Its seven arguments are the lambda capture, annotation name, compute shader,
eye index, light projection, and two inverse viewport dimensions. The capture
contains context, viewport, foveation state, dynamic resolution, sample/read
counts, and the ScreenSpaceShadows object. The installed PDB and disassembly
agree on this layout. This is not inferred from the different sibling checkout.

Prepass at 0x34e0b0 inlines DrawShadows. Its two eye calls return to 0x34e8d0
and 0x34e9d7. Before them, Prepass clears the complete R8 shadow UAV to white.
After them it clears compute state, optionally runs stereo sync, and binds the
shadow SRV for Lighting. The live stereo-sync bool is at object offset 112;
the inlined Prepass check and standalone DrawStereoSync both confirm that offset.
The lambda installs its shader, builds Bend dispatch lists, updates constants,
and dispatches. Skipping this routine avoids all of that eye's work, including
CPU setup; no zero-work dispatch or shader early-return is substituted.

Installation verifies PE identity and SHA-256 of Prepass, the eye routine region,
and DrawStereoSync in loaded memory. Those ranges have no base relocations.
Changed or already-hooked code retains native shadow rendering. Only the two
audited Prepass call sites qualify; standalone DrawShadows stays native.
No game code is executed by the offline image/MinHook validation.

The installed RaymarchCS sources independently compile to V43's exact bytecode:
left 23704 bytes / fingerprint 1160234456365451722; right 23836 bytes /
13260713293378336515. Production qualification uses full SHA-256, not those
diagnostic fingerprints or shader creation order. This experiment recognizes
only the audited 53-sample R24-depth variants, with normal/skip-validation
compiler modes. The current settings produce these variants. Other sample
counts, terrain depth, compiler options or changed shaders remain native.

## Runtime qualification and dependencies

The hook requires the active isolation decision, matching current sequence/eye,
world scope, render thread/context, active policy, and exact feature vtable.
Both feature shader fields must carry the appropriate verified eye identity.
Viewport dimensions must match MAIN's packed full-resolution dimensions, dynamic
ratios must both be 1, inverse dimensions must agree, and bound depth/output views
must have the audited formats, complete 2D domains, and distinct resources.
Active foveation falls back in this first experiment.

The stereo-sync setting is read on every call. If enabled, both eye routines
execute normally. No setting is changed or cached as a permanent permission to
omit the opposite eye. Shader source, shadow quality settings, white clear,
selected-eye code, output consumer, and cleanup all remain native. The skip
changes no D3D state. The existing comparison completion releases the shared
policy; the shadow hook then only forwards to its original routine.

The depth texture is preserved. This change removes the partner shadow
raymarch, not the depth it might read. Lighting's t45 shadow consumer performs
a same-pixel load. The original per-eye shader write bounds prevent the skipped
routine from contributing selected-eye output; stereo sync is the additional
cross-eye output dependency guarded above.

## Validation and its limits

Hardware and WARP debug tests pass: 5,464,710 checks each, 1,820,672 candidate
output pixels, 48 omitted routines, 1,016 non-white native shadow pixels.
Fixtures cover both eyes, alternating eyes, odd eye widths, width 5156, multiple
Bend sweeps, clear-to-white behavior, poisoned partner depth, unchanged context,
live stereo-sync fallback, dynamic-domain fallback, and rejected contracts.
Sixty-four independent native repeats establish each fixture's reference;
all tested reference pixels are stable and equality is byte-exact. No D3D debug
warnings occur. Installed-image hash checks, changed-code rejection, and real
MinHook creation/enable/disable/restoration on the mapped code pass.

An additional native-only diagnostic records existing scatter instability at
certain other fractional/on-screen light positions: 46 pixels vary across six
fixtures (6/3/20/15/0/2 respectively). The shader appears to have competing
scattered writes in these cases; their exact cause has not been proved. Earlier
strict equality attempts failed there even between two unchanged native runs.
These cases are retained as a separate reproducible diagnostic, not counted as
passing optimized equality tests. V44 does not fix native scatter or promise
bit-identical output for all light positions. Live visual confirmation is still
required. Run the shadow test with additional `hardware probe` arguments to
reproduce that native-only diagnostic.

Engine-eye regression tests pass on hardware and WARP: 1024 pixel comparisons,
six Lighting variants, state restoration, subsequent stereo, catalog/trace
partitioning, and unchanged timestamp counts. All 60 Python report tests pass.
Reprocessing V43 preserves its exact valid benchmark and attribution values.

Shadow receipts record both qualified eye calls and the skipped routine. Primary
validation requires six complete receipts per eye/ABBA block; detailed validation
matches each traced frame and requires three per eye/block. A requested but
inactive hook, fallback, missing eye, wrong phase, or missing skip invalidates
the new comparison. Per-shader traces independently show whether the unused
raymarch stops dispatching. No incremental gain is inferred from kernel cost.

## Deployment and next measurement

Only OpenCompositeInput.dll and AFWEngineEye.ini (`shadowEye=1`) are deployed to
the game and its Vortex owner. OpenComposite, Community Shaders, all shader
sources, AFW/UI/NPC code paths, and quality settings are unchanged. No cache wipe
or new shader compile is needed. Exact backup and verification receipts are in
`tests/artifacts/v44-shadow-eye/deployment.json`; backup directory is recorded
there. The sibling CS checkout is not built or deployed.

Next run: same outdoor save/view with NPCs visible, hold approximately the same
position/view for about 60 seconds. The existing two ABBA sequences still compare
native stereo with the combined candidate while AFW preparation/generation are
off. Candidate partner-eye blanking is intentional. Check completion, shadow
receipts, per-shader dispatch counts, visual shadows, and the untraced benchmark
before accepting a performance result. This is one modest step toward the larger
savings goal; volumetric blur and other retained costs remain to investigate.

The V43 legacy FPMask hook conflict remains recorded and unresolved. Resolve it
before resuming full AFW/first-person-mask readiness claims.
