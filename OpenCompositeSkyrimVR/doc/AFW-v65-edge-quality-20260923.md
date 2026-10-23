# V65: game-camera sky depth and camera-relative motion confidence

V64 succeeded: four complete 2578-square samples, 20 planes each, 135 files,
1,887,748,435 bytes. Frozen at tests/artifacts/v64-live-edge-provenance-20260923-053108/.
All 32 installed hashes, 238 deployment files and CS settings matched. Both eyes
activated native-hands/history-first. The copies of EdgeAudit-79916-762692421
are hash verified. UI composition matches exactly in all four samples; three
have no UI RGB changes, the fourth changes seven pixels. The seam/sky defects
already exist before UI composition.

AFWEdgeReplay reproduces all captured history/stereo/native stages, output
motion and output depth exactly on hardware. It binds the complete recorded
inputs and original constants/shaders. Target color supplies only native hands;
there is no fully rendered target-world oracle. The original shaders emit eight
pre-existing D3D validation messages about FLOAT declarations on UNORM UAVs.
The replay records those specific messages and fails on other warnings/errors;
this is not a claim of a clean D3D debug layer. Synthetic fixtures use compatible
float storage and run with a clean debug layer.

The sky projection used XR depth defaults (near=5, far=100000), giving infinite
depth about 1.0000500. The game VP actually gives about 1.0000367. During turns,
this mismatch failed the strict sky projection check, rejected valid history,
and also prevented fallback from using it. Every one of the 158,611 black-sky
pixels in the four original outputs had this failed projection check.

AFWProjectionDepth.h derives the infinite-depth coefficient from the spatial
clip-Z and clip-W rows of each actual game VP. It validates finite standard-Z
perspective structure and is invariant to camera rotation/translation. Native
history reuses otherwise inactive guide constant fields for current/previous
coefficients, with guideMode=-1. The 512-byte constant ABI stays unchanged;
legacy paths retain their existing behavior. Remaining sky disocclusions behind
wide foliage can search up to 512 pixels, bounded by resolution, using only
hand-free exact-clear-depth taps. This is explicitly spatial approximation.
Geometry retains its old 128-pixel search limit. No new pass or texture is added.

The ground seam arises at the current eye's coverage boundary. A fixed half-pixel
game-versus-camera motion threshold classified broad stationary ground as moving
during large camera motion. That unnecessarily switched to the other eye's
post-processed color. V65 adds the same five-percent camera-relative tolerance
already used by the camera-MV producer, retaining the half-pixel absolute floor.
True independent motion still chooses depth-validated current color. Bloom
itself has not been identified or changed; no border blur/feather is applied.

Offline results: black clear-depth sky 28,169/127,238/0/3,204 becomes 0/0/0/0.
The captured ground seam disappears in the comparison image. Native-hand RGB
matches the retained current native tuple for all 1,179,007 hand pixels.
Moving-color preferences become 80/510/5,207/44 from 541,086/554,224/187,584/449,554;
these are routing counts, not quality scores. Source-free outer-edge stretching
and newly exposed geometry remain approximate. Live motion/NPC quality is pending.

Regression fixtures on hardware and WARP: 60,871 view/projection checks,
38,432 motion/history checks, 61,446 current-world-gather checks each; 67 Python
audit tests pass. New sky-projection and camera-noise cases both fail with the
frozen V64 shader, then pass with V65. Independent actor motion, masks, depth
rejection and exact hand ownership remain covered. The Release build compiles
two changed shaders and reuses five, then reuses all seven on the final build.

Deploy only the backend DLL, keeping Input V62, the 31 other installed paths,
settings and game shader caches unchanged. Back up originals first. V64's
one-shot marker has been consumed; V65 arms no capture. No extra world rendering,
menu AFW disable, rendering-isolation experiment or readiness delay is introduced.
This run is for live quality; no net GPU saving is claimed from capture replay.

Next live check: about a minute of outdoor strafing and thumbstick turning with
buildings/trees/sky at the edges, plus a walking NPC. Follow naturally as needed.
Exit normally and report the seam, black sky, and whether moving NPCs remain good.
Freeze using capture_afw_run.py tests/artifacts/v65-edge-quality edge-quality.
Check AFW ViewQuality V65 logs show gameProjection=1 for both eyes.
