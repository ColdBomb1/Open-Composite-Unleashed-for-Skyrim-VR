# V108 results; V109 matched selected-eye player depth and lighting

V108 completed 3799 frames on September 30, with source eyes 1900/1899,
3796 world/player history frames, 92093 selected original player Lighting draws,
465199599 retained selected-eye vertices and 3799 player/UI frames. It recorded
one menu reset and 64 frames after reset. There was no STOPPED receipt. The
latest logged component median was 1.1428 ms at frame 3584 / 1793 samples; the
completion receipt has 1901 samples and does not provide a final median.

The user reported hands alternating between normal and white. This test
deliberately displayed native stereo while shading hands in only one eye; its
reconstructed partner was offscreen. Utility still drew stereo. Inspection of
the installed Utility shader confirms a white-output branch, including opaque
depth permutations. A stereo Utility / mono Lighting mismatch is therefore a
plausible explanation. The exact live pass responsible for the white pixels
has not been proven. Do not treat this as accepted displayed AFW quality.

The logs, deployment receipt and four matching installed hashes are archived in
`tests/artifacts/v108-selected-player/run-20260930-0545`. The accepted V93 backend,
V88 Input in game and Vortex, and exact prior INI were restored and hash-verified
at 05:49:04 -04:00 before implementation continued.

V109 gives audited original player Utility depth draws the same immutable b7
physical-eye selector as Lighting. It issues one original instance, with no
extra depth replay or retained depth geometry. Utility ancestry is classified
independently of the Lighting-only ownership mask. A depth draw cannot become a
body-mask redraw, and its original VS/PS b7 buffers and D3D11.1 ranges are restored
immediately after issuance. The Lighting selector still remains through its
ownership-mask redraw.

Submit arms the upcoming sequence/eye. The prepass accepts that armed frame
before the compositor advances its published sequence at world entry, or after
that one advance. Lighting and retrieval require the exact armed sequence.
Reduction requires the dedicated Utility depth VS/PS contract (null PS allowed),
the registered main D24 resource, writable LESS_EQUAL depth without stencil,
full packed viewport, matching packed color MRTs, solid unscissored raster,
no geometry shader/SO/predication, and an original two-instance draw. Shared
shadow targets and normal/stencil/other Utility permutations remain native.
The guard uses the registered rectangular canvas, not a width = 2*height guess.

The geometry ABI sizes and existing operations are unchanged. New operations
`BeginSelectedEyeDepth` and `GetDepth` opt into selection and report selected
prepass draw/vertex counts. Depth shader metadata is tagged at object creation
only when this diagnostic requests it. No installed shader source/cache is
modified. Shader metadata helpers now live in a standalone header shared by
production, shader tests and the existing state-query benchmark.

Completion/STOPPED cancels selection immediately, including when the selected
Submit is eye zero. Cancellation on the owning context also restores an open
selected-eye lease and SO state. This fixes a lifecycle gap that could otherwise
leave selection armed until a later sequence ceased matching. Up to sixteen
distinct excluded player Utility shader/technique pairs are logged to make a
remaining white-output pass identifiable without another image capture run.

Local validation in `tests/artifacts/v109-selected-player-depth/local-validation`:

- Hardware and WARP: installed opaque, alpha-tested and skinned Utility depth
  shaders; exact selected source D24/stencil and original float MRT pixels;
  empty partner; both physical eyes on a 64x48 packed canvas; before/after-world
  sequence handling. The broader shader pixel fixture checks 24576 D24 pixels.
- Indexed and non-indexed original routing, white Utility MRT output, null PS,
  one original issuance, ranged CB restoration, cancel/reset and rejection of
  unrelated player ancestry, frames, targets, stencil, raster and draw shapes.
  No D3D warnings.
- Existing collector: 594 checks per device. Original V104 Lighting VS/mesh/
  bones/cameras: four cases / 100 draws per device, unchanged source raster and
  deformation, exact IA/SO halving and empty partner. Material coverage PS is
  synthetic in this Lighting replay; original material PS live tags still gate
  reduction. See V108 for that capture limitation.
- 104 native/patched shader compilations per device verify family tags and
  unchanged excluded permutations. Input/backend Release builds pass. Unchanged
  world/player/UI consumers reuse V106's recorded GPU validation.

Deploy with `tests/deploy_afw_v109.ps1`; restore with
`tests/restore_afw_after_v109.ps1` after archiving runtime logs and installed
hashes. The deployment uses the same native-reference source configuration and
three markers: FinishedEyeWorld, FinishedEyeMonoPlayer and FinishedEyeMonoDepth.

One test: load the usual outdoor save, move/show hands and weapon, and strafe/turn
for about 45 seconds. Open/close a menu early, after roughly 5-10 seconds, then
continue and quit. Native hands can still alternate or be absent in one eye
because the reconstructed partner remains offscreen. Report any white flashing.
Require both selected depth eyes, nonzero depth draw accounting, combined
consumer completion, history and menu reset/reprime, with no STOPPED/cancel error.
The bounded limit is 4096 frames; completion needs >=1536 frames and >=64 after
reset. No fixed shader warmup or readiness delay is introduced.

This removes an audited player prepass dependency; it is not a full-frame
performance comparison. World rendering/depth, other Utility and original
postprocessing remain native stereo. Source-only world disocclusion/foliage
gaps (136662 pixels across four V104 views), broader pipeline reduction and
displayed quality remain pending. Component timing excludes upstream rendering,
retention, boundary copies, extraction/mask resolve and XR submission. Do not
claim total GPU savings from it. The eventual comparison must include settled
native / accepted V93 / new AFW at equal display dimensions and every cost.
DLSS remains deferred.

V109 deployed 2026-09-30T06:45:53.6338294-04:00. All four installed hashes verified.
Backend b611db9ab63bd70245f8e3fa40d5734cf26e201ea2cd6ab72fc1acd27621c75a
Input 88ffabf463fc9ffeeea1806a727b978a4e223a1940fd46c565e97421b9ae02c9
Reference INI b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8
Receipt, rollback backups, parser evidence and frozen source are under
`tests/artifacts/v109-selected-player-depth`. No V109 runtime result yet.
