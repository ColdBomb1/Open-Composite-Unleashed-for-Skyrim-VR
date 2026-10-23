# V70 current-eye copy and camera-field preparation

V69's rendering savings were consumed by preparation and reconstruction costs.
The current authoritative eye alone spent 0.6876 ms in an identity warp. V70
copies its cached color/depth to independently owned output textures and clears
output motion to zero when the actual transform is identity, projections match,
depth/color grids match, V is not reversed, debugging is off, and no warp
upscaler is active. Other cases retain the existing general shader.

The original cache remains untouched when current UI writes the output, so UI
does not enter the next generation's world history. Temporal reconstruction,
moving-NPC rejection, native hands, sky handling, and the V68 historical color
border exclusion are unchanged. All seven shader bytecode entries are unchanged.

During single-eye rendering, the omitted eye's generated camera-motion texture
has no consumer: next frame's temporal source is this frame's authoritative eye.
V70 skips that texture's generation and cache copy. Both camera matrices continue
to update, and current per-eye depth, hands, game motion, and UI remain available.
Explicit native-oracle captures retain both camera fields. Startup and other
non-single-eye paths retain their previous behavior.

New profiler stages distinguish current-eye copies, camera-motion generation,
and cache texture copies. A V70 comparison requires one current copy, one
temporal history kernel, one camera-field generation, two cache-copy scopes,
both cache submissions, both eye-processing scopes, and final output per AFW
sample. Native samples must contain zero AFW work. Unexpected fallback therefore
invalidates the optimized comparison instead of being counted as a speedup.

Validation:

- Hardware and WARP each compare nine cases / 53,178,089 pixels: eight full-eye
  live captures plus a synthetic pattern with nonopaque alpha, sharp depth edges,
  sky, and non-workgroup-aligned dimensions. Copy and general-shader color, depth,
  and motion are byte-exact; live current-eye color is byte-exact. Output mutation
  does not alter cached history. Unsupported transforms/layouts are rejected.
- Hardware and WARP each pass 447 GPU timer/ABBA checks, including the new copy
  stage and rejection of native controls contaminated by that stage.
- 47 targeted Python tests pass. The updated reporter exactly reproduces all
  V69 measurements and keeps V69/V70 stage requirements separate.
- Release backend builds successfully; seven precompiled shaders reused, zero
  compiled. No game shader-cache reset or settings change.

Next live test: usual outdoor save and same reasonably stationary viewpoint for
about 90 seconds, with no menus/reload during the comparison. It automatically
runs native / optimized AFW / optimized AFW / native, then restores AFW. Both eyes
remain visible. Afterwards, briefly check locomotion, turning, moving NPCs and
menus, then exit. No texture capture is armed.

Artifact: `tests/artifacts/v70-current-eye-copy/`.
Marker: `NativePerformanceCompare.request`, exact bytes `V70 native-afw-abba\n`.
No net performance gain is claimed until the live measurement completes.
