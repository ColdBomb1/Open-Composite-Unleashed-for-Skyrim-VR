# V68: exclude post-processed history borders

The user reports that V65 fixed black sky and moving NPCs, but locomotion still
moves a bright source-edge seam into the reconstructed eye. V66 captured this
path: the affected lower-right region takes historical color and spatial fill.
This establishes the color route, not which post-processing effect caused it.

The proposed V67 shadows-off diagnostic was cancelled before a run. The exact
original SettingsUser.json was restored and the unused capture request removed.
V68 directly implements the user's proposal with shadows and effects enabled.

## Implementation

- Exclude the outer 1% of the smaller eye dimension, rounded up, from cached
  color. At 2578 by 2578 this is 26 pixels on every edge.
- Enforce the exclusion on every bilinear tap in both validated history sampling
  and fallback history sampling. Fallback cannot reintroduce the rejected band.
- Keep full depth/mask coverage. Current-eye color, native hands and per-eye UI
  retain their existing behavior; valid current coverage wins before gap filling.
- Start remaining border fills at a safe interior texel. Only unresolved border
  or sky gaps can extend the existing directional search to 512 pixels; ordinary
  geometry retains its 128-pixel limit. Depth and historical-hand rejection stay
  active throughout. This is approximate background, not newly rendered detail.
- Reuse the unused native-history guide-up constant with guideMode=-2; the
  512-byte ABI is unchanged. Mode -1 remains available with no exclusion.
- Keep V65 game-projection sky coefficients and camera-relative NPC motion
  classification. No added render pass, texture, second world eye or fixed wait.

Only the backend DLL changes. Input remains V62. Two AFW shaders are rebuilt
and five reused. AFW stays enabled and the game's shader cache stays intact.

## Validation

Release backend and test builds pass. Hardware and WARP debug fixtures each
pass 98,817 view-edge checks, 38,432 moving-history checks and 61,446 current-world
gather checks. The new contamination fixture fails with the frozen V65 shader.
The Python audit suite passes all 67 tests.

Eight captured full-eye frames were replayed: four V66 locomotion-run samples
and four older V64 turning-run samples, compared against V65. The V66 run had a
roughly ten-second controller-battery interruption; only its last captured sample
contains meaningful actor translation. Treat the other samples as stationary
regressions, not four independent moving-camera observations.

All eight replays have zero black clear-depth sky pixels and exact RGB for
2,525,428 native-hand pixels. All four locomotion-run samples have zero unresolved
fill pixels. Two older turning samples retain 515 and 37 unresolved pixels at
locations already black in V65. No previously nonblack pixel becomes unresolved.
Black accepted current-eye or historical source color is counted separately from
an unresolved fill; black RGB alone is not proof of a hole.

The zero-inset control retains baseline color and depth exactly. The moving
sample has the same 38 pre-existing one-half-code motion-vector differences
(maximum UV difference 9.536743e-7, about 0.00246 pixel) in shader replay. Each
full four-frame replay retains eight known production FLOAT/UNORM UAV warnings;
the synthetic fixtures have a clean debug layer. Do not claim the full replay
has a clean debug layer or is entirely byte-exact.

Artifacts live in tests/artifacts/v68-history-border-exclusion/. The authoritative
production source snapshot is production-provider.cpp. The *-wide-fill results
use this algorithm. A temporary denser search was removed after changing zero
RGB pixels; final-* results were produced during that experiment. The final
coverage-* replay uses the production source with only unresolved output alpha
tagged to zero. Its RGB matches final-* and *-wide-fill exactly. This diagnostic
shader is never deployed. release-* logs are the final fixture results.

There is no current native-world oracle, new perceptual score or net GPU timing
claim. Excluding edge color trades unavailable detail for current-eye coverage
or safe interior color extension; some edge stretching can remain. The 1% width
is a starting value for live validation, not proof of a universally correct
post-processing radius.

## Next live check

No texture capture or effects-off phase is armed. Load the usual outdoor save,
strafe in both directions and make normal thumbstick turns for roughly a minute,
with ground, buildings and sky near the view edges. Check the bright seam and
any new edge stretching. A naturally passing NPC and a brief menu check provide
useful regression coverage; no need to follow an NPC or maintain exact timing.

After the run, freeze logs with capture_afw_run.py against the V68 deployment
artifact. Verify ViewQuality V68, gameProjection=1 and historyColorBorderPx=26
for both eyes before interpreting the live result. Keep the V64/V66 capture and
V65/V67 deployment evidence immutable.
