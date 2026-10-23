# Larger rendering opportunities after V76

The user redirected work toward identifying larger rendering reductions before
another preparation/warp optimization. This is an audit of existing traces,
production code and installed shaders, not a new benchmark or deployment.
V78 remains installed and untested; its existing request marker was not changed.

The strongest architectural direction is to stop treating the reconstructed
eye as a full-screen color workload. Render one world-color view, retain the
current native player contribution in both eyes, and propagate the required
pixel regions through lighting and post-processing. Current stereo depth,
visibility, motion, UI and accepted reconstruction remain dependencies.
The evidence identifies opportunities, but does not yet demonstrate another
millisecond-scale saving available from a specific removable pass.

## What is already removed

V76's paired result is native 10.6937 ms versus AFW 8.7724 ms. Rendering saves
3.1022 ms; additional preparation costs 1.1809 ms; net saving is 1.9213 ms
(17.97%). Native endpoint drift is 8.61%, so precision is limited. Achieving
35% net reduction on this particular baseline would require another 1.8215 ms.
This is arithmetic for context, not a performance forecast or stopping target.

The engine already switches qualified geometry to its native mono draw path,
including input-layout selection and object instancing. In the older V56
render-isolation census, world index work fell from 8,336,127 to 4,167,174 per
frame. Draw calls stayed around 1,387: stereo instances shared draw submissions.
There is not evidence of another entire world-color geometry eye waiting to
be removed. The small remaining stereo water-stencil group had 1,452 indices.
V56's erroneous lease labels remain unusable; only its independently validated
issued counts are used. This is historical isolation evidence, not a current
production per-pass census.

Current V76 whole-render counters give a different, broader view: VS invocations
fall about 17.0%, PS invocations about 9.5%, while CS invocations increase about
11.2%. Those include shared work, stereo depth and AFW work inside rendering.
Counts do not measure time or prove which shader is expensive. They support
investigating full-screen work rather than expecting another geometry halving.

## Ranked targets

### 1. Restrict partner-eye color work across the rendering pipeline

This is the best direction for a larger improvement. The current world uses a
5156x2578 side-by-side resource domain even when only one 2578x2578 world-color
view is rendered. Full-screen outputs, temporary textures, copies and later
effects still have that wider domain. Mono geometry alone does not reduce them.

Known V76 full-AFW diagnostic costs:

| Pass | Current cost | Candidate change |
| --- | ---: | --- |
| Deferred composite | 0.2539 ms | Full real eye; expensive partner shading only where needed |
| Burley skin lighting | 0.4259 ms | Preserve native player skin and its sample support; reduce unused partner work and copy traffic |
| Screen-space shadow raymarch | 0.2780 ms | Preserve shadows needed by native player materials while reducing partner work |
| Combined | 0.9578 ms | Shared ownership/consumer contract across the passes |

An equal-eye, zero-overhead halving scenario is 0.4789 ms. This is only a scale
estimate: real-eye NPCs still need skin lighting, much of the partner Burley
shader already takes a cheap color-copy branch, and hands/filter support must
remain. Conversely, reducing surrounding copies is outside these dispatch-only
costs. Do not claim 0.96 ms removable or promise 0.48 ms.

Production `AFWEngineEye.h` explicitly retains these lighting passes in runtime
mode (`!runtime_` guards the isolation reductions). The reason is original native
player materials in the partner eye. `AFWNativeMaterialTrial::BeforeDispatch`
already resolves original-write coverage at the Burley boundary, before policy
transformation. This is a concrete place to begin selective lighting without
previous-frame ownership or CPU readback. It is not a ready-made mask for earlier
shadow prepasses, where current-frame material coverage has not yet been sealed.

Requirements found in the code:

- Deferred composite also produces normals and sky motion vectors. A color
  optimization must preserve necessary auxiliary outputs outside hand coverage.
- Burley reads neighboring input color/depth/materials and writes a temporary
  texture. The following whole-resource copy requires valid output everywhere.
  Removing unused output requires changing the consumer/copy contract too.
- The reference CS ordering has Burley, dynamic cubemap capture, then deferred
  composite. Cubemap capture reads MAIN and depth. Fusing Burley with deferred
  and deleting the copy is therefore not automatically safe; the intervening
  reader must receive the same needed content. The sibling checkout is reference
  evidence, not proof that its current source exactly matches the installed DLL.
- A hand mask alone is insufficient for later neighborhood effects. Their
  source-pixel support, temporal consumers, exposure and cross-eye reads need
  explicit ownership. Keep full fallback when the contract is not established.

The first implementation should establish this contract on existing resources.
Moving to single-eye color intermediates could then remove more bandwidth and
full-screen work across several passes. That is a broader renderer integration,
not a universal stereo flag or a scissor adjustment. It should preserve the same
visual effects and separate native hand/UI composition.

### 2. Attribute the remaining world and post-processing work as one batch

V76 leaves 4.1987 ms in world excluding the three named lighting dispatches,
and 1.7435 ms outside the named render subscopes. These are the largest search
areas, but include necessary real-eye drawing, shared work and possible command
queue gaps. They are not 5.94 ms of redundant second-eye rendering.

Earlier exact shader matches identify retained downsampling, reflection ray
tracing, fog composition and water-history blending. V56 also measured tonemap
at 0.2421 ms and the volumetric blur pair at 0.3275 ms before V59's vertical-blur
improvement. These historical numbers cannot be added to V76 or advertised as
current removable costs. Horizontal blur has a cross-eye sampling halo.

A single expanded rendering inventory should cover all remaining draw/dispatch
identities, copies, clears and their producer/consumer order, grouped into scene,
player, post-processing and shared resources. Instrument only separate diagnostic
frames; keep the settled native/AFW comparison untouched. In particular, account
for hand-coverage replay/resolve and the full depth snapshot inside rendering,
not just work at Submit. Existing code replays original hand pixel shading for
coverage, runs a full-domain coverage resolve, and copies depth at that boundary.
Their individual time is currently unknown.

This can select an entire pass chain to reduce and produce a combined candidate,
instead of requesting a headset run for each small shader change. A zero-call
first-person scope in V76 is an instrumentation gap, not absent hand work.

### 3. Revisit depth only together with culling and reconstruction consumers

Stereo depth excluding pacing costs 0.5401 ms in V76. A nominal half is only
0.2701 ms before overhead. More importantly, V54's mono-depth trial did not
reduce measured depth cost and increased Utility draws from about 430 to
910-941, worsening world work. Native visibility accepts an object visible from
either eye; a cleared partner depth makes that test overly permissive. Results
also feed later frames. AFW uses current partner depth for visibility and repair.

A useful earlier-engine change must therefore handle delayed culling across
alternating eyes and provide the depth needed by reconstruction and hands.
Simply restoring the old depth switch would repeat a failed experiment. This
is a higher-risk architectural target, behind the color/lighting pipeline.

## Evidence and next decision

Read-only aggregation is reproducible with:

```powershell
python OpenCompositeSkyrimVR/tests/artifacts/render-opportunities-20260925/audit.py
```

The resulting `audit.json` records source-report hashes, exclusive/inclusive
stage costs, invocation counts, calculations and verification of all 32 V78
installed file hashes. Source reports are V76 performance/render/submission
reports and V56's bounded issued-work recovery. No old report was modified.

Prioritize the partner color/lighting contract and broad retained-pass inventory.
There is no newly measured saving this turn. No runtime setting, shader, DLL,
shader cache or benchmark request changed; no headset run is requested by this
audit. The earlier V78 preparation candidate is still pending, not the answer
to the user's larger-rendering request.
