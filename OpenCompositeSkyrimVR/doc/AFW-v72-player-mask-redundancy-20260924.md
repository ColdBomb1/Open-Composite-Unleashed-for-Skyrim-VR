# V72: remove discarded player-mask work

V71 measured native rendering/total at 9.9316/9.9780 ms and AFW at
8.0080/9.5725 ms: 1.9236 ms gross rendering saving and 0.4055 ms net (4.06%).
Its preparation/composition cost was 1.5645 ms. Phase variation remains material;
these are elapsed GPU intervals, not a universal saving or pure shader busy time.

The legacy BodyProbe still produced geometry-based masks even though native
original-pixel-shader coverage replaced them before reconstruction. In V71's
ordinary scene receipts this involved 18 strict plus 7 prepassed player redraws,
four full-stereo mask/depth clears, then an eye resolve and cache copy. The exact
number of redraws depends on player geometry and equipment.

V72 gives BodyProbe an optional, sequence-specific scope-only policy after the
backend obtains current native-hands permission. It keeps live first-/third-person
ancestry, geometry scope, setup observations and native material routing, while
skipping the discarded planes' clears and redraws. Submit skips their old resolve
and copy. The native original-PS coverage, final-depth visibility resolve and
cached native mask remain authoritative and unchanged. Missing native coverage
still invalidates AFW history; the old geometry mask cannot silently substitute.

The extension is separate from V1 eye collection control. Missing exports, stale
sequence grants, native-mode transitions, and explicit diagnostic captures retain
the old collector. Policy is snapped once at Begin; a mid-frame change cannot
expose untouched planes as current data. Capture requests may override scope-only
inside the producer. No render features, lighting, depth, UI or warp shaders change.

Validation:

- Actual BodyProbe on hardware and WARP: retained live ancestry for both player
  roots, no NPC matches, zero replay/clear/allocation in scope-only mode, byte-exact
  unchanged prior planes and scene color/depth, stale-mask rejection, reentry
  clearing, absent/stale/invalid policy handling and explicit capture override.
- Existing persistent native rendering integration: 1,584 checks on each device
  with D3D debug validation, including current native visibility and failure paths.
- 46 comparison/cache/readiness/lighting/policy Python tests plus 15 native wiring
  tests pass. Current reporter exactly reproduces frozen V69 and V71 results.
- Release backend and Input build. All seven reconstruction shaders reused and
  byte-identical to V71. No settings edits or shader-cache reset.

Both DLLs are updated; backups precede all destination writes. V72 receipts must
show Input scopeOnly=1/capture=0/legacyPlanes=0 and backend scopeOnly=1,
nativeReady=1, legacyResolveAllowed=0 for both eyes. The report rejects a V72
comparison without these receipts, as well as incomplete pipelines/native controls.
Receipts are periodic evidence; they do not individually time every discarded draw.

Next live test: usual outdoor save, reasonably stationary viewpoint for about
90 seconds without menus/reloads during native/AFW/AFW/native comparison. Then
check hands/body, a menu, moving NPCs, strafing and turning, and exit normally.
Both eyes remain visible. The comparison restores AFW when complete. No texture
capture is armed. Report rendering, preparation/composition and total for both
modes, separating gross and net savings. V72's live saving is not measured yet.

Artifact: `tests/artifacts/v72-player-mask-redundancy/`.
