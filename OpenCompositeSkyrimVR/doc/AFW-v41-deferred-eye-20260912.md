# V41: selected-eye deferred composite

**Update:** the live run passed: 10.012086 -> 7.108970 ms, 28.9961% reduction.
Both eyes confirmed reduced dispatches. See `AFW-v41-live-results-20260912.md`
for evidence, remaining 0.601114 ms gap and interpretation limits. The text
below describes implementation and pre-run validation.

V40's valid render isolation measured 10.084123 -> 7.412404 ms (26.4943%).
Another 0.857724 ms would reach 35% against that baseline. Its separate
instrumented compute bucket was 1.4703 ms on candidate frames, but contained
multiple shaders and did not establish that all this cost was removable.

V41 adds a real dispatch reduction for the installed DeferredCompositeCS.hlsl.
Live timing is pending. Do not claim a new percentage or infer savings by
halving V40's entire compute category.

## Verified composition boundary

The installed deferred shader reads specular/albedo/normal/mask/depth at the
current pixel, plus optional GI/cubemap data. It writes MainRW (u0), normal
and TAA masks (u1), and sky motion vectors (u2). Its pixel program has no
group-shared data, barriers, atomics, or inter-thread output reads. Eye choice
uses packed pixel UVs and the actual frame constants. It does not render UI.
Subsequent stereo/UI composition and final copying retain their existing path.

The overlay preserves the entire original pixel function. Its new entry
maps selected-eye coordinates into the original packed target before calling
that function. This is a deferred-shading change, not a smaller viewport over
already-computed deferred output. Existing indexed Lighting suppression stays
active in the candidate arm.

## Qualification and fallback

CreateComputeShader reflects the actual shader bytecode once and tags the
created COM object only for the AFWDeferredEyeV1 b7/32-byte contract, 8x8x1
thread group, named deferred UAVs and depth binding. Dispatch does not compile
or reflect shaders. A separate compute policy subscriber survives production
and menu observer suspension. It forwards through the saved D3D trampoline
exactly once and restores the previous CS b7 after forwarding.

Qualification requires the current world/frame/eye and render-thread context,
actual tagged shader, u0 matching renderer MAIN, u2 matching MOTION_VECTOR,
three distinct same-size Texture2D UAVs, same-domain required SRVs, required
constant buffers, and the exact full-target direct-dispatch dimensions.
Indirect, partial, foreign/deferred-context, menu/loading and unqualified work
retain their original dispatch. Shader changes restart unfinished ABBA blocks.
Policy loss invalidates the comparison. The policy releases after both bounded
measurement passes finish; it is not enabled in production AFW mode.

At 5156x2578, native dispatch is 645x323; candidate is 323x323. The selected
eye is 2578 pixels wide. A per-pixel guard prevents the six padding lanes from
crossing its seam. Baseline dispatch binds disabled control and keeps its
original dimensions.

This first version optimizes full resolution only. GPU-side checks require
SharedData.BufferDim to match the target and both inverse dynamic-resolution
ratios to equal one. If the GPU constants disagree despite matching rounded
CPU dispatch dimensions, every lane executes up to two disjoint strips covering
the full original footprint. This retains native processing without readback,
stalls, or missing pixels. CPU receipts prove launched groups, not the number
of pixel-function calls inside this fallback. Dynamic-resolution optimization
is not claimed.

## Validation

Release Input plugin build passed. Hardware and WARP tests each passed
2,820,105 checks, including 2,819,880 bit-exact output components compared
against the unmodified installed pixel program. The tests cover both eyes,
native baseline, all three outputs, sky motion, nonidentical eye matrices,
aligned and unaligned boundaries, 5156-wide targets, stale/dynamic resolution
constants, original-request observer semantics, actual GPU CS invocation counts,
state restoration, wrong output identity, partial and indirect dispatch, inactive
policy, and foreign/deferred contexts. The debug layer has no warnings/errors.
Eleven shader variants compile, including terrain, cubemaps, skylighting, IBL,
GI/AO and interior/exterior combinations; pixel execution comparisons use the
base deferred variant.

Existing engine-eye pixel/state checks, 49,218 menu-boundary checks and 1,486
native-runtime integration checks passed. All 33 Python report/patch tests
passed. The isolation report now requires per-eye/per-block deferred receipts;
missing qualification, policy loss, a changed baseline or absent group reduction
invalidates the timing comparison.

Artifacts: `tests/artifacts/v41-deferred-eye/`. `patch_afw_deferred_eye.py`
creates the narrow overlay and archives the original shader. It does not
copy or build the sibling CS checkout. Original installed deferred SHA256:
`9AAC8CE2A1445DE8DEB802FBC8795A0485969997DBC25903E529C0137B6FAAD7`.
Patched SHA256:
`891937B50FC4D6DDB516A635FD5B3C3FAC2F4F8F3021D6D750FFEEE10F822703`.

## Live run

Deployed to stopped game and Vortex: Input DLL SHA256
`8B56A5E52C0FBDF46EEA950C0EC50F78738B7A2302C2139F0689B22BF8980442`,
the single deferred shader, and `deferredCompute=1` in both Input INIs.
The game shader is hard-linked to Vortex's
`cs-1.7.3-PL3.165-AIO-VR_RC59/Shaders/DeferredCompositeCS.hlsl`; that exact
owner was backed up and updated, not the different CommunityShadersTest tree.
All destination hashes matched. `deployment.json` records originals/outputs;
backups are `build_clean_vs/afw_backups/20260912-v41-deferred-eye/`.
OC, CommunityShaders DLL, Lighting shader/cache and resolution settings retained.

Use the same save, position, view and resolution as V40. Remain roughly
stationary for about 60 seconds after loading. The primary comparison is native
stereo versus Lighting mono plus deferred reduction, followed by the separate
diagnostic comparison. Black partner-eye blocks are intentional. AFW preparation
and generation remain disabled. Then archive Input, OC and CS logs and run
`tests/afw_attribution_report.py` against the first two logs. Require successful
deferred receipts for both eyes as well as the existing timing/draw validation.

This combined comparison measures progress toward 35%; its difference from a
previous run is not a controlled isolated deferred-pass timing. Full AFW must
still pay preparation/reconstruction costs before claiming an end-user gain.
