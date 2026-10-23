# V98 R4 results and V99 offline isolated-eye Journal proof

The 19:58 V98 R4 run captured both original Journal producer bundles and all
24 expanded-source eye frames. The layout reserve/hook correction worked:
the shader metadata pool reached its 128 MiB limit, while 98 layouts occupied
22,616 bytes in their separate reserve, with no layout hook failures. The native
render-thread handoff was accepted. Neither capture changed rendering policy.

Raw inputs:

- `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/UIProducerV98-22496-1246870328/`
- `C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/SourceInputsV98-22496-1246870328/`

Preserved logs, deployment hashes, input adapters, replays and scoring:
`tests/artifacts/v98-source-inputs/run-20260928-1958/`.
The authoritative UI results are under `ui-final/`. Earlier `ui-hardware`,
`ui-warp` and `ui-report` folders are development intermediates.

## Boundaries verified by the live capture

The independent source auditor passes all 24 frames. In both Journal producer
samples, final RGB is `UI.rgb + world.rgb * UI.a`, with no pixel exceeding the
rounding tolerance (maximum error 0.498047 on the 0-255 scale).

Each captured Journal producer is one six-index, two-instance draw, sampling
the same 2048-square PROJECTEDMENU texture. It draws into the 7660x2758 packed
UI target. The original vertex/pixel shaders, four vertices, six indices,
layout, used constants, texture and sampler were captured before the draw.
UI alpha is **remaining transmittance**: the producer's alpha blend uses ZERO
and INV_SRC_ALPHA with a clear value of one. No additional alpha inversion is
needed. An initial offline clear-to-zero reproduced RGB but failed alpha; that
intermediate result was rejected and corrected before certification.

The capture reports omissions for some bound textures. Do not erase those
omissions or call this a general complete-state recorder. Disassembly of the
exact recorded shader hashes establishes that t4/s4 are behind two disabled
permutation bits and t76/t77 are behind disabled image-based-lighting settings.
Other omitted slots are not declared by this shader. `prepare_afw_ui_replay.py`
and the C++ replay validate the shader hashes and controlling CB values. If
those branches become active, the replay rejects the inputs instead of using
fake content. The live recorder currently does not inspect PS slots above 15.

## Isolated-eye implementation

`AFWUIProducerReplay.cpp` is an EXCLUDE_FROM_ALL standalone D3D11 tool, linked
by Input's CMake. It first reproduces the original stereo draw using the saved
bytecode, geometry, constants, raster/blend state and unprojected menu texture.
Then it renders each eye separately into a 3830x2758 surface, using one instance:

1. Select that physical eye's original World and ViewProj matrices.
2. Place them in shader array slot zero and disable side-by-side packing.
3. Draw the original menu quad with the original pixel shader and blend state.

This preserves perspective, per-eye placement and transparency. It does not
warp a flattened UI image with world depth. The GPU input directory excludes
native world, native partner depth and assembled stereo UI. A synthetic far
depth buffer is explicitly used: these Journal samples do not need scene
occlusion, but this does **not** prove correctness for occluded world UI.

The CPU report alone reads native images and composites reconstructed UI over
the native reference world for comparison. That preview is not presented as a
finished source-only world reconstruction. No per-eye game postprocessing is
run by the replay. The source UI texture is shared by both eyes.

## Validation

Release builds and D3D debug runs pass on hardware and WARP. Each backend runs
12 draws covering two poses, original stereo and isolated left/right, with two
different finite poison textures in the statically inactive resource slots.
Poison outputs are byte-identical. Four negative input cases reject an enabled
grayscale branch, enabled IBL branch, unexpected PS eye override and changed
shader bytecode before producing an image.

The hardware original-stereo replay matches **every RGBA byte** of both live
assembled UI targets (42,252,560 total pixels). Independent left-eye rendering
is also byte-exact. Independent right-eye rendering changes 245 and 2,365 pixels
respectively out of 10,563,140 per eye, with maximum channel error 2/255;
only 1 and 33 pixels exceed 1/255. CPU final-composite comparisons have maximum
error 2.470582/255, with 21 pixels exceeding 2/255 across all four eyes.
Both contact sheets were generated; sample 1 was visually inspected.

WARP isolated-eye versus WARP stereo has maximum error 1/255 (left is exact).
Hardware and WARP are **not** bit-identical: the original stereo draw itself
differs by up to 12-13/255 at some filtered text pixels; maximum across all
isolated cases is 14/255. The report preserves these discrepancies instead of
claiming cross-driver identity. The initial cross-driver 1/255 assertion failed;
the final verification compares each driver's mono output to its own stereo
control and separately records cross-driver differences.

This certifies the recorded Journal projection, not all Skyrim menus, runtime
integration, performance, or scene-occluded UI. Both UI samples have the same
raw menu texture with different pose constants.

## Fresh world reconstruction check

The unchanged source-only world replay also ran on four gameplay cases from
this recording (1,286,376 checks; no D3D debug warnings). Native partner images
and masks remain CPU-only references. Whole-image unknown coverage is
0.653-0.875%, and known depth disagreement is 1.71-2.02%. In observed player
LIGHTING regions, 0.56-2.32% is unknown and 3.61-7.66% has depth farther than the
native player. A contact sheet shows holes at hand and foliage silhouettes.
These are different scenes/poses from R3, so their lower whole-image unknown
count is **not an algorithm improvement**. This prototype remains unsuitable
for promotion. No newly wrong history was concealed with native partner depth.

## Installed state and next work

After preserving the recordings, `restore_afw_after_v98.ps1` restored and
verified the accepted V93 backend, V88 Input in game and Vortex, and the exact
pre-test INI. That INI includes the pre-existing DLSS setting. The consumed UI
request is not rearmed; no new headset test is required for the offline work.
See `restoration-latest.json` for the installed-state receipt.

The independent Journal geometry path removes one obstacle to a mono world
pipeline. Remaining work is source-only hand/disocclusion handling, broader
UI ownership/occlusion contracts, then coherent engine allocation/physical-eye
selection through depth, visibility, lighting and post. Do not turn on engine
mono rendering with the known hand gaps or restore a current partner-native
hand/depth dependency and call it the requested endpoint.

Eventual native/current/new timing must include the expanded source area:
3830x2758 is 1.61939 times one 2554-square display eye. No new performance gain
has been measured here; capture traffic and this offline UI proof cannot be
used as a frame-time comparison.
