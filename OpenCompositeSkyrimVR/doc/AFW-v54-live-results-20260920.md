# V54 live results - September 20, 2026

All 24 installed hashes match the deployment. The 48 depth/GPU lifecycle joins
are valid, six per eye per phase, with no rejected scopes, leaked state or guard
failures. These receipts certify execution, not a useful performance gain.

The untraced native/world-scene comparison is **9.801572 -> 6.798538 ms**, a
**3.003034 ms / 30.6383% gross rendering reduction**. This comparison does not
include the depth treatment or AFW preparation/generation.

The depth experiment is unsuccessful: depth GPU time is 0.540424 -> 0.543393 ms;
world GPU time is 4.787243 -> 5.037739 ms. Utility submitted index work totals
118,762,734 in stereo versus 127,953,642 in mono across 24 frames each. Tree
work does halve (4,112,136 -> 2,044,128). Utility draws rise from roughly 430 to
910-941 after depth reduction starts, then return to roughly 430 after stereo
returns. The first sample after each change still reflects the preceding mode.
The report's per-draw ratio alone must not be interpreted as halving total work.

Offline extraction from the installed Skyrim_VR - Main.bsa matched all four V53
auxiliary shader fingerprints. Native occlusion VS uses instance/2 for the
object identity and instance%2 for the eye; its early-depth PS writes visible=1
to that same object's UAV slot from either eye. A clear partner depth therefore
allows visibility from that eye. The phase-aligned draw expansion is consistent
with this visibility feedback. Reducing the occlusion test to one eye without
accounting for delayed results and alternating eye visibility is not validated.

Keep stereo depth while investigating other world geometry savings. Preserve
the captured V54 treatment for later culling work; do not claim a ceiling or
net production AFW result. Visual correctness was not explicitly reported.

Frozen evidence: tests/artifacts/v54-live-depth-20260920-045427/.
Native consumer evidence: tests/artifacts/v55-depth-culling/native-shaders.json.
