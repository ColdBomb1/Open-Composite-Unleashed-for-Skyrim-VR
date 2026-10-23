# AFW single-eye integration: V141 capture activation and cached world cameras

Updated 2026-10-04. The target remains one alternating physical eye through
Skyrim and Community Shaders scene/post processing at unchanged native per-eye
grid/FOV, then AFW partner generation, correct per-eye UI and finished-pair XR
submission. All seven whole-pipeline readiness domains remain closed.

## V141: explicit observer activation

V140 was collected and restored, but failed before any rendering work was recorded.
Its only health event reported compute=false with computeReason=none, no context
owner and zero named boundaries. The later installation log reported context=false
although draw/compute/resource installation succeeded. Early draw hooks had called
the refresh path while the capture was already Active but its own installation was
still incomplete. This run cannot qualify actual input layouts or performance.

V141 separates startup creation retention from issued-work observation. Initialize
retains bounded original shader code and initial CPU data while pending. Attaching
the immediate context alone does not enable callbacks. Start publishes Active only
after the context and complete observer set pass health validation. Pre-activation
draws cannot refresh partial health or spend command/sample budgets. Missing context
or required observers still terminate the census; elapsed time never enables it.
Health records now separate compute-subscriber and named-boundary status.

Hardware and WARP tests reproduce the early native draw and preserve all 221 pixels,
then retain four issued commands/663 pixels and six world/four menu frames over
render-thread handoff (3,536 pixels). Initial CPU uploads remain available while
pending, and three missing-context/compute/resource cases reject activation. The
public resource/IA/PerGeometry regressions also pass with 1,989 unchanged pixels
and no warnings per device. A test reader was fixed to handle explicitly unknown
shader metadata without indexing a missing bindings field.

The V140 camera/instancing/native-post adapters and their immutable offline proofs
are unchanged. They remain disconnected from the live compact renderer. All seven
whole-pipeline gates remain closed; these tests do not measure in-game savings.
Evidence: `tests/artifacts/v141-capture-activation/verification.json`.

The capture driver now defaults to V141. Next combined headset run: wait for normal
shader compilation, load the outdoor save, look/move normally for 60 seconds, open
journal/inventory for eight seconds, close it, continue 15 seconds and exit. Expect
native visuals without phase changes or a blank eye. Original CS/backend, native
per-eye resolution and FOV are unchanged; AFW/DLSS are temporarily off for observation.
Collect then restore after the game exits. This supplies the missing actual IA
frequencies and per-draw camera matrices needed to connect the single-eye scene path.

## V140: original input layouts and stereo-instance compaction (historical)

V139 completed and was collected/restored. Its capture has 30,928 issued
commands, 121,803 resource operations, 195 exact executed programs and 18 closed
sampled frames (six world, four menu). All 91,555 reflected global snapshots
were available; no non-null CPU uploads or bound program metadata were lost.
CPU payloads occupy 462,512 bytes. No unknown DXBC needed another copy.

The observed native world uses 46 stereo vertex programs over 15,127 world/menu
draws: distant trees 4,874; lighting 4,442; utility 3,642; grass 1,294; water 452;
effects 303; sky 120. Trees/grass use multiple pairs per draw (up to 690 instances
in observed grass), while ordinary scene draws use two. This is direct
StereoEnabled=1 evidence, not classification from an even draw count or image
shape. Actual SharedData BufferDim is (7294,3647,1/7294,1/3647); dynamic resolution
parameters are all one. Current/previous projection matrices contain distinct
physical-eye data and must retain their original array ABI.

`AFWCompactStereoInstances.h` now prepares per-camera input layouts from exact
original public creation descriptors and qualified cached vertex programs.
It halves a confirmed pair draw's count and its nonzero even per-instance step
rates, preserving per-vertex data and zero step rates. StartInstanceLocation is
a starting data-record address and is preserved, as are buffer offsets, strides,
indices and vertex/index starts. The caller must prove InstanceID only selects
the stereo camera; a bare even instance count never grants this contract.
One-draw leases restore the original layout. Unknown layouts, odd frequencies,
independent allocations, wrong camera objects, stale generations, nested leases
and GS/HS/DS/stream-output work cannot use the adapter. It is not enabled live.

Hardware and WARP each compare 452,568 pixels across 24 camera/instancing cases,
preserving all 96 expected objects. Pipeline statistics confirm half the IA
vertices per selected camera. The negative control that merely halves the draw
without fixing instance frequencies produces 708 wrong pixels. There are 228
rejections and zero debug warnings per device. This fixture verifies geometry
mechanics and two distinct cameras; it is not an in-game savings measurement.

All 46 observed stereo vertex recipes reproduce their exact native DXBC from
the frozen original source/compiler settings. Both compact physical-eye variants
compile with compatible active constant-buffer ABI (92/92). The actual variants
are exported once to workspace bytecode, then installed into Input's shader bank
on hardware and WARP. Both verify 92 persistent cache round trips and 184 camera
or independent-native selections without live compilation. Keys cover native
code, effective source contents, compiler contents, the complete ordered recipe
including null/empty macros, and physical eye. Changed source/recipes miss the
cache. Total variant code is 451,712 bytes; installed CS files/cache are untouched.
Successful bank loading does not establish actual Skyrim scene pixel quality.

The bounded schema-5 census additionally observes original CreateInputLayout
descriptors, all bound IA vertex/index resources/strides/offsets, and named VS
PerGeometry uploads on direct instanced draws. No vertex/image GPU readback is
added and the existing budgets remain unchanged. Missing creation descriptors
stay explicitly unknown: recreating an input layout does not reliably return
the same D3D object. Layout metadata is shared with the earlier UI/hand observer
through `AFWInputLayoutMetadata.h`, without changing its GUID/byte layout.
Hardware/WARP resource fixtures verify exact IA metadata, missed creations,
three geometry uploads, global/same-slot exclusions and 1,989 unchanged pixels.
Native execution/startup/thread-handoff regressions also pass. V139's seven
native post adapters are unchanged and their immutable prior proofs are retained.

Evidence: `tests/artifacts/v140-world-camera-domains/verification.json`.
The capture driver's V140 receipts are in `tests/artifacts/v140-native-execution`.
At that point `afw_native_execution.py` defaulted to V140; use explicit historical versions
for old collection/restoration. Collect then restore after the next run exits;
verification requires normal baseline Input/INI and cannot run while staged.

The V140 test requested: wait for normal shader compilation, load the outdoor save, look/move
normally for 60 seconds, open journal/inventory for eight seconds, close it,
continue 15 seconds and exit. Expect native visuals with no phase changes or
blank eye. Original CS/backend, per-eye resolution and FOV remain unchanged.
AFW/DLSS are temporarily off for passive native observation. This run qualifies
actual bound instancing frequencies and per-draw matrix data, not performance.
The adapter and camera bank remain disconnected until coherent creation,
resource/view/transfer/history/post/UI/presentation ownership is connected.
ENB remains separately unqualified. The intended production order remains one
real-eye scene/post result, warp, per-eye UI, completed-pair XR submission.

## V139: native post binding adapter and named world globals (historical)

V138 completed and was restored before implementation. Its schema-4 capture
contains 27,193 commands, 107,516 resource operations and 18 closed sampled frames
(six world, four menu). All 193 executed programs have exact code/declarations;
15 stripped programs recover 70 executable slots. There are no unavailable
bound identities/metadata. The 20 unavailable CPU bindings are null buffers,
not lost non-null uploads. The newly identified GS expands glyph points into
quads using a TransformMatrix and typed glyph buffer; it is not a scene-size CB.

Joining actual descriptors, instructions and uploads qualifies seven native
image-space compute programs across 50 invocations and 11 distinct CPU payloads:

| Program | CB slot / logical bytes / allocation bytes | Compact output | Output pixels per group |
| --- | --- | --- | --- |
| Horizontal / vertical Gaussian | b0 / 32 / 688 | 1823 x 1823 | 960 x 1 / 1 x 540 |
| Copy region | b0 / 32 / 688 | 3647 x 3647 | 8 x 8 |
| Horizontal / vertical native bilateral | b0 / 32 / 688 | 3647 x 3647 | 960 x 1 / 1 x 540 |
| Horizontal / vertical tiled bilateral | b1 / 16 / 64 | 3647 x 3647 | 232 x 1 / 1 x 232 |

These extents are explicit proposed creation-domain fixtures derived from the
captured 7294 x 3647 parent, not live allocation ownership. Half-resolution
compact images use floor(3647 / 2) = 1823. The Gaussian/bilateral normalized
clamp is `1 - inverse dimension`, not 1; both reciprocal and maximum fields
must change. Tiled bilateral uses b1, with unrelated bytes after its 16-byte
prefix. The earlier synthetic V138 fixture did not qualify these complete
live-upload details. Native predecessor and tiled blur dispatches also have
different executable footprints despite identical observed group counts.

`AFWCompactNativePost.h` prepares an owned constant buffer per exact qualified
program before a compact epoch. It executes original bytecode, plans work from
registered actual SRV/UAV mip extents, copies the complete current CPU upload,
rewrites only qualified dimension fields, and restores the prior buffer/range
after the dispatch. Engine shared uploads remain unchanged. There is no shader
compile or heap allocation in the dimension rewrite path. The caller must
provide exact creation identity and fresh CPU upload provenance; a missing
contract never authorizes packed execution against compact allocations. This
adapter is implemented and tested but is not connected to live compact rendering.

Hardware and WARP each validate 100 captured-upload/camera combinations and
146,299,406 nonuniform output pixels at these grids. Both reject changed codes,
unexpected fields, missing upload bytes, stale epochs and nested leases. They
preserve complete shared payloads, nonzero D3D11.1 ranges and odd mip views,
with zero D3D debug warnings. The inverse-only Gaussian rewrite demonstrably
changes edge filtering. This is exact native-code/compact-binding fixture
evidence, not Skyrim scene quality or a measured performance gain.

An offline observed-epoch resolver derives 47,094 additional references within
closed frames, with no recovery across recorded writes, command lists or frame
boundaries. Its five negative/boundary tests pass. Stream-output writes and
CopyStructureCount are outside the observer, so derived bytes are not live
freshness/rewrite authority. The derived report is deduplicated to 3.2 MB instead
of 45.9 MB. All 7,565 recovered VRValues uses reference one payload with
StereoEnabled = 0: mono/shadow data, not the missing main-world stereo upload.

The V139 capture extends CPU snapshots to four exact reflected global names:
VRValues, VS_PerFrame, FrameBuffer::PerFrame and SharedData::SharedData, including
large and instanced draws. Bare b12/b13 declarations and unrelated per-draw
buffers remain outside that additional scope. Hardware/WARP fixtures verify
complete 48/1408-byte globals, two camera flags, same-slot exclusion and 1,989
unchanged pixels per device. Native execution/thread handoff regressions pass.
The original metadata/DXBC/CPU/shadow budgets remain unchanged; no image readback,
private CS ABI or render modification is added. The code manifest now references
9,354 existing native binaries.

Evidence and source/binary receipts are in `tests/artifacts/v139-live-upload-domains`;
the capture driver receipts are in `tests/artifacts/v139-native-execution`.
At that point `afw_native_execution.py` defaulted to V139. Use an explicit `--version` for
historical collection/restoration. After the next run exits, collect then restore;
verification expects baseline Input/INI and must not be called while staged.

The completed V139 run requested: wait for shader compilation, load the outdoor save, look/move normally
for 60 seconds (include strafing, turns, hands and an NPC if available), open
journal or inventory for eight seconds, close it, continue 15 seconds and exit.
Expect normal native visuals with no phase change or blank eye. Observation
temporarily uses AFW/DLSS off with original CS/backend and unchanged resolution/FOV;
it is not the final single-eye architecture or a benchmark. This run is needed
to qualify actual world-camera selection/placement and shared screen fields.

Remaining integration: connect qualified creation ownership, complete camera
shader banks, geometry/instancing, screen constants, transfers and temporal/UI
boundaries into one registered compact epoch. Shadows, probes and volumes retain
their independent domains. Whole-pipeline readiness and ENB remain unqualified.

## V138: combined upload/transfer capture and native compact post implementation

V137 completed successfully and was restored. It captured 38,208 issued commands
across 20 closed sampled frames, including six world and four menu frames;
195 programs, 736 resources, 1,293 states, three calling-thread changes, and
zero unavailable bound VS/PS/CS identities/metadata. This is sampled execution
evidence, not whole-graph coverage or timing. Original CS/backend and all 150
shader sources remain unchanged.

The next offline audit exposed a significant metadata gap: stripped engine
shaders can return valid D3D reflection with no resource/CB declarations.
Fifteen executed programs had omitted bindings. V137 also recorded GS presence
in 128 draws without its creation identity. `AFWShaderDeclarations.h` now
recovers exact executable register declarations through the public disassembler;
all 195 captured programs parse without failures. Recovered slots have an explicit
declaration source and no invented reflected type or named constant layout.

V138 adds public GS/HS/DS creation/binding identity, bounded CPU-write shadows
for CBs/indirect arguments, and passive observation of 18 immediate-context
resource APIs. These include Map/Unmap, update, copy, resolve, mip generation,
clears, command-list execution, and D3D11.1 update/copy/discard/rectangle clears.
CPU snapshots retain exact range bindings and code/data hashes. GPU-written,
GPU-copied, discarded or unobserved contents remain explicit, and command-list
bodies are unobserved. There is no GPU readback, replay, changed shader,
draw/dispatch modification, or private CS structure in this capture.

Rare GS/HS/DS code has a separate 8 MiB/512-entry window so VS/PS startup churn
cannot consume its retention budget. The main pending-code window remains
64 MiB/8,192 entries. Metadata is capped at 128 MiB, new unknown DXBC at 64 MiB,
and CPU snapshot files at 16 MiB. CPU shadows are capped at 4 MiB/512 entries.
No image, PDB or ShaderCache bundle is captured. The manifest references 9,353
existing exact native code files rather than copying them into another bundle.
Execution records use schema 4; the reference manifest remains schema 2.

The implementation work is in `AFWCompactWorkDomain.h` and
`AFWCompactConstantDomain.h`. Native post dispatches have an explicit output
footprint derived from their actual code, rather than assuming `numthreads`
equals the number of output pixels. A typed immutable dimension-field recipe
is keyed by exact native code, logical CB size and qualified fields. It validates
every original field before rewriting, preserves all other bytes, handles aliasing,
and rejects changed code, unexpected values, invalid origins and duplicate fields
without touching the upload. The caller must supply registered image domains
from the same resource epoch. A failure does not authorize a native pass on
compact allocations.

Five actual executed native DXBC programs run unchanged against compact buffers:

| Pass | Thread group | Output footprint | Native -> compact fixture groups |
| --- | --- | --- | --- |
| Engine horizontal Gaussian | 978 x 1 | 960 x 1 | 3 x 1633 -> 2 x 1633 |
| Engine vertical Gaussian | 1 x 558 | 1 x 540 | 1934 x 4 -> 967 x 4 |
| Engine CopySubRegionCS | 8 x 8 | 8 x 8 | 242 x 205 -> 121 x 205 |
| Native tiled volumetric horizontal blur | 256 x 1 | 232 x 1 | 9 x 1633 -> 5 x 1633 |
| Native tiled volumetric vertical blur | 1 x 256 | 1 x 232 | 1934 x 8 -> 967 x 8 |

Fixtures use 967 x 1633 per eye, including an odd 1935 x 3267 parent allocation
whose output mip is 967 x 1633. Both physical cameras use compact origin zero.
The GPU tests compare 15,791,110 uniform/copy pixels and 12,495,716 nonuniform
interior pixels on each hardware/WARP device, with zero D3D warnings. Copy inputs
are different for the two cameras. Naive group sizing leaves demonstrably
unwritten pixels in all four blur cases. Nonuniform horizontal blur inputs also
show the native packed texture sampling across its middle eye boundary; compact
textures clamp independently. That border difference is recorded separately,
not described as real-scene quality qualification or proof of the old headset seam.
Fixture dispatch reductions are not game GPU timing/savings measurements.

Capture tests preserve 1,547 pixels per device, recover stripped bindings, retain
GS code through deliberate creation churn, verify exact CPU writes/ranges and
invalidate stale GPU-written data. The existing 663-pixel and 3,536-pixel
thread-handoff regressions still pass. Collection checks retain partial evidence
as incomplete and accept complete sampled handoffs without granting graph coverage.
The analyzer verifies CPU hashes and range offsets. Input Release builds.

Artifacts: `tests/artifacts/v138-execution-domains` (offline proofs and source
snapshots) and `tests/artifacts/v138-native-execution` (test driver receipts).
The driver now defaults to V139; historical receipts require explicit `--version`.
After a staged game run exits, use `collect` then `restore` before interpreting
the execution. Do not call `verify` while staged: it expects restored baseline
Input/INI. Collection checks closed frame counts, all six stages, CPU/bytecode
references and hashes, and preserves incomplete/corrupt logs as unqualified.

V138 completed and is restored (`deployment.json` status `restored`). Its staged Input SHA-256 was
`4cf29e562fe1f0c909d9ab0871339865a649dbed1f6c4a7920f8e0b0de01e8af`.
`staged-integrity.json` verifies exact original backups, active Input hardlink,
original CS/backend/source files, sole request marker and code manifest.

The next headset run remains native observation at unchanged resolution/FOV,
temporarily AFW/DLSS off, with original CS/backend. It is not the final rendering
architecture or a benchmark. Wait for shader compilation, load the outdoor save,
look/move for 60 seconds, open journal or inventory for eight seconds, close it,
continue 15 seconds and exit. Expect normal native visuals, no phase changes or
blank partner. Tools do not launch Skyrim.

Remaining live work: qualify the executed CB fields, transfer/subresource regions,
camera histories, geometry shader contracts and UI boundaries against a registered
compact resource epoch; prepare complete compatible shader banks before changing
allocations. Preserve independent shadows/probes/volumes. The final architecture
is still one real eye through scene/post, then partner warp and native per-eye UI,
then direct finished-pair XR submission without post on the generated partner.
All seven readiness domains remain closed; ENB remains independently unqualified.

## V137: render-thread handoff repair, completed and restored

V136 recorded six complete loading frames: 718 commands, 52 shader records,
65 states and 121 resources. All recorded hook-health checks passed, and no bound
shader metadata was missing. `ISHDRTonemapBlendCinematic` and `ISCopy` boundaries
were observed. However, no gameplay/menu command frames were captured despite
the Input log confirming both phases. There was no completion summary; the last
health line was truncated at exit. Original Input/INI were restored. Preserve
`v136-native-execution/loading-only-analysis.json` and raw runtime evidence as
loading-only data, not a qualified gameplay graph or performance result.

The collector pinned itself to its first immediate-context calling thread and
silently rejected commands from every other thread. V137 retains the same public
immediate-context constraint while observing each original calling thread. Its
mutex serializes metadata queries; there is no background context sampler or
change to the engine's threading/protection mode. The last caller is only a hint
for geometry-entry discovery. Commands record their actual thread; health records
include phase, capture/calling threads, attempts, foreign contexts, thread changes
and sampled-frame counts, with bounded periodic flushes. Native phases are
published atomically by the UI event owner and do not depend on AFW bridge
resource readiness. Progress flushes are not rendering/readiness delay gates.

A regression replays the exact archived V136 header on hardware and WARP. Loading
runs on a worker, gameplay on the main thread, and menus on a later worker, with
joins ensuring one original context caller at a time. V136 loses every gameplay
and menu sample (13 rejected thread commands); the current collector records six
gameplay/four menu frames and completes automatically. Each current device keeps
3,536 handoff pixels plus the existing 663 draw/dispatch pixels unchanged, with
balanced forwarding and zero D3D warnings. Native phase classification and atomic
publication across threads are tested independently of AFW readiness. This proves
the collector defect/fix; V136 lacked thread-transition records to independently
prove which thread transition occurred inside that game run. Input Release builds.

Historical artifact: `tests/artifacts/v137-native-execution`. Use `--version 137`
for its preserved receipt. V137 completed and is restored (`deployment.json`
status `restored`).
Candidate Input SHA-256:
`08050d814c9f122e506db7527bb77bc26954e695b7a832cd56cdd69b6085f704`.
`staged-integrity.json` records the earlier original backups, active Vortex hardlink,
original CS/backend, schema-2 manifest and sole request marker. Do not call
`verify` while staged: it expects the original restored Input/INI baseline.
The schema-2 code manifest now reuses 9,335 exact native bytecodes; execution rows
use schema 3. Original CS/backend/150 shader sources remain unchanged. All seven
compact pipeline readiness gates remain closed, and no new GPU saving is measured.
Collection and restoration completed. The schema-3 raw execution and V138 offline
analysis preserve the stripped-reflection and extra-stage limitations described above.
Do not stage a second time over the existing receipt.

Headset run: wait for shader compilation; outdoor save for 35 seconds while
looking/moving; journal or inventory open for six seconds; close and continue ten
seconds; exit. This is native AFW/DLSS-off observation at unchanged resolution/FOV:
normal native visuals, no flashing, blank eye, or phase changes. Tools never launch
Skyrim. The target remains the complete compact scene/post graph, with real-eye
post followed by warp and native per-eye UI, without a full-stereo performance
handicap or frozen CS-fork dependency. ENB still needs independent qualification.

## V136: startup repair, run captured loading only (restored)

V135 reached its creation-time 8,192-program limit before attaching the render
context. The run saved 500 VS, 7,670 PS and 22 CS identities but zero commands,
states, resources or sampled frames. Its `shader_capacity` summary is a failed
startup-only census, not evidence of executed pass ownership or savings. Original
Input/INI contents were restored through the existing Vortex hardlink; original
CS/backend and all 150 source shaders remain unchanged. Failed data and the Input
log are preserved in `tests/artifacts/v135-native-execution`.

V136 separates creation identity from execution evidence. Creation hooks tag the
actual native code hash/stage and retain only a bounded 64 MiB / 8,192-entry LRU
window for new code. Unused permutations can evict each other without spending
the metadata/program budget or stopping capture. Reflection, binding metadata
and new unknown-DXBC writes occur only for shaders bound in sampled commands.
An immutable schema-2 manifest points to 9,322 already captured native bytecodes
(1,629 CS catalog codes plus 7,693 startup engine codes); no duplicate code bundle
is deployed. Archived bytes are size-bounded and SHA-256 checked against the
actual creation identity when used. Missing or changed code leaves an explicit
`metadataUnavailable` stage and summary counters, not substitute rendering or
an implied coverage/readiness grant. All seven pipeline domains remain closed.

Hardware and WARP tests each preserve 663 pixels and native CB ranges/mip output,
observe direct/indirect compute and additive raster, and retain balanced original
forwarding with zero D3D debug warnings. A window regression churns 8,193 distinct
keys past the old creation limit; each GPU fixture also observes 35 real shader
creations with a three-entry cache, records only the three bound programs, recovers
archived compute by exact hash, and saves only the two bound unknown VS/PS codes.
Changed archived code and unobserved creation remain explicit while native output
is preserved. Input Release builds successfully. These tests measure no GPU saving.

Historical artifact: `tests/artifacts/v136-native-execution`. Select its receipt
with `--version 136`; it is restored (`deployment.json` status `restored`).
Candidate Input SHA-256 is
`9df4899fbd04b1fc88a8cd51dd13f3494383717a3278a8a18925e5c9b9c3ee14`.
`staged-integrity.json` records the earlier deployment checks. The current run
and collection/restoration instructions are in the V137 section above.
Collection filters out runs that predate deployment and preserves partial/corrupt
logs as incomplete evidence. The driver stages native AFW/DLSS-off observation,
without resolution/FOV overrides, while retaining original CS and backend. Tools
do not launch Skyrim. After the run, collect then restore using the driver.

Headset run: wait for shader compilation, load the outdoor save and look/move
around for 35 seconds; open journal or inventory for six seconds; close it and
continue for ten seconds; exit. Expect normal native visuals, with no blank eye,
flashing or benchmark phase changes. This remains the executed-boundary capture
needed to route the complete compact scene/post graph, not a performance test or
the selected full-stereo compatibility architecture.

## V135: original execution-capture implementation (run exhausted at startup)

The next gate is the installed renderer's actual execution graph. V132 recorded
shader creation, which does not establish which shaders execute, their image
regions, pass order, or independent target ownership. V135 observes these through
Input's public D3D creation/draw/dispatch hooks with the ORIGINAL CS DLL. It does
not use CS private C++ structures, offsets, exports, or a rebuilt provider DLL.

`AFWNativeExecutionCapture.h` records native SHA-256 identities, reflected active
resource bindings and constant-buffer layouts, actual resource/view descriptors
(including mip/slice regions), viewport/scissor, direct dispatch groups, indirect
argument-buffer identity, native engine-frame IDs and menu/gameplay phase. State
and resource dictionaries bound output; shader creations not present in V132's
1,629-code manifest have their DXBC saved with a separate byte budget. Missed
creations remain explicitly unknown. Extra geometry/hull/domain shader stages
are marked unobserved. Constant-buffer binding ranges are captured; their GPU
contents are not copied/read back. This is sampled execution evidence, not proof
of all commands, transfers, temporal data, effects, ENB or whole-pipeline readiness.

Gameplay uses adjacent frame pairs at offsets 16/17, 256/257 and 1024/1025 from
phase entry; other phases use 16/17, 136/137 and 256/257. Independent phase quotas
prevent loading from exhausting gameplay/menu samples. The capture completes
automatically after six gameplay and four menu frames. Metadata is capped at
64 MiB and unknown DXBC at 64 MiB. Overflow, observer failure or an active native
render-reduction flag aborts evidence collection while original commands continue.
No image captures, shader replacement, GPU readback, new render targets, dispatch
changes or fixed-time readiness waits are introduced by this capture.

Hardware and WARP tests each preserve 663 native pixels across direct compute,
indirect compute and additive raster work. Additive work exposes duplicate issue;
callbacks remain balanced. Mip 1 of a 35x27 allocation records the actual 17x13
output; CB ranges remain offset 16/count 16. Unobserved shader creation is explicit,
and rejecting a non-native policy leaves original pixels intact. Both devices
have zero D3D debug warnings. Input Release builds successfully. No new overall
GPU savings or compact-runtime visual result is claimed; all seven readiness
domains remain closed.

Artifact: `OpenCompositeSkyrimVR/tests/artifacts/v135-native-execution`.
Verification: `verification.json`; staging/recovery receipt: `deployment.json`.
Driver: `tests/afw_native_execution.py` (`verify`, `deploy`, `collect`, `restore`).
The native census temporarily uses AFW off and DLSS off, with no resolution/FOV
override, and replaces Input only. Original CS, backend and all 150 installed
shader sources stay unchanged. Original INI/Input bytes are backed up first;
writing Input preserves its active Vortex hardlink. This native configuration is
an observation baseline, not the final single-eye architecture or a performance
comparison. Tools do not launch Skyrim.

Headset run: wait for existing shader compilation at the main menu, load the
outdoor save, spend 35 seconds looking/moving around the scene, open a journal or
inventory menu for six seconds, close it, continue for ten seconds, then exit.
Native rendering should look normal with no benchmark phase changes or blank eye.
After exit, collect metadata then restore using the driver. The resulting executed
shader/region list will identify adapters and unmapped engine post shaders needed
for the Input-owned compact path. Do not select a full-stereo compatibility buffer
as the final solution solely because native CS shaders assume packed coordinates.

## User direction and V134 result

The user requires maximum single-eye savings and compatibility with CS updates
and ENB as alternative post providers. Do not assume full-stereo allocation is
mandatory, or freeze a CS fork as the solution. The proposed packed image with
one valid half remains a compatibility hypothesis; it is not the selected final
architecture. Verify native assumptions and correct them where compact images
can retain the full eye grid, FOV, visual effects and physical camera identity.

`tests/AFWCSMonoCompatibilityTests.cpp` executes the actual captured installed
`DeferredCompositeCS.hlsl` DXBC, with the legacy AFW control inactive. Native
recompilation matches its exact captured SHA-256. It compares packed stereo,
unadapted one-eye and adapted one-eye outputs on hardware and WARP at 97x53,
53x97 and 128x64 per eye, for both physical cameras. Asymmetric camera motion
and analytic full-FOV checks expose incorrect UV and camera selection.

Unadapted one-eye input produces wrong sky motion vectors at all 36,948 tested
pixels per device. The two compact variants match native-reference color,
normal and sky motion for all those pixels with no D3D debug warnings. Compact
group counts are 91 vs 175, 91 vs 182 and 128 vs 256 for the three grids. No GPU
time was measured. This is proof that this pass can operate on compact images,
not proof of the whole renderer or of all its optional lighting branches.
Feature switches and reflectance are zero in this camera/extent probe.

Removing the global VR define changes the native constant-buffer ABI and is
rejected by the compatibility check. Keep the native VR ABI and both physical
camera records; change the image-coordinate domain and select the actual eye.

Inspected public CS C++ source recognizes some single-eye color submit textures,
but still offsets their depth into packed stereo storage. Its internal helpers
infer camera from UV >= 0.5 and expand packed UVs; state supplies packed screen
dimensions, and shadows/upscaling explicitly schedule both eyes. Thus accepting
a per-eye color submission is distinct from supporting a one-eye scene/post
graph. This C++ checkout differs from the installed DLL and is source evidence,
not proof of the installed submit behavior. The fetched public branch tip also
retains these HLSL half-image assumptions. ENB detection in the inspected source
disables CS hooks/features; ENB needs independent provider qualification.

V134 receipt, bounded source snapshots and build/device logs:
`OpenCompositeSkyrimVR/tests/artifacts/v134-cs-mono-compatibility/verification.json`.
No installed files changed; original CS/V93 backend/V88 Input/INI/150 shaders
retained, catalog config absent, no headset test staged. No game launch by tools.

The next integration should preserve compact scene/post allocation while giving
each provider an explicit image extent, physical eye and resource epoch. It must
carry those into CPU dimensions, shader variants, dispatch ownership and separate
physical-eye histories. One-eye images cannot silently participate in current
cross-eye sync/blend operations. Keep original engine shaders and independent
shadow/probe work in their own domains. Generate the partner only after final
real-eye post processing, then compose per-eye UI and submit the completed pair.
Verify ENB's actual boundaries independently before selecting any ENB adapter.
Packed compatibility buffers must not silently reinstate two-eye shader work.

## V132 run and restored baseline

V132 completed with flashing ghost copies of objects, apparently in opposite
directions in the two eyes. Input logged `compute_policy_lost` at 19:13:29.035
and stopped part of its legacy render controller. Backend EyeSkip and AFW
partner generation continued afterward. This is a plausible mechanism for an
incoherent image; the exact failed public compute entry/status and visual cause
were not recorded by V88 and are not proved.

The new compact pipeline was inactive: no compact allocation/API, camera
variant selection or compact compilation. Existing AFW/DLSS remained enabled
by the unchanged user INI. Logs show renderScale=0.580, packed MAIN 4228x2114
and DLSS output 3644x3644. This was not a native-resolution timing comparison
and supplies no new performance result.

After Skyrim exited, the original CS DLL was restored to both hardlinked
game/Vortex paths; the matching config was archived. Backend/Input/INI and all
150 installed shader files were verified unchanged. Original PDB matches the
restored DLL's CodeView GUID/age. No further headset test is staged or needed
for the offline work below. Tools have not launched the game.

V132 capture, backup, deployment/restoration receipts, frozen sources and logs:
`OpenCompositeSkyrimVR/tests/artifacts/v132-native-catalog/20261002-175833-526307`.
Archived config: `completed-run-config.json`. Game config
`Data/SKSE/Plugins/AFWCompactPreflight.json` is absent.

Restored original CS SHA-256:
`6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9`.
Rejected catalog candidate SHA-256 (not installed):
`46e941cba4022351ad8ea8d226e752beed95878afdb6fc8279dcb1a8306c9b4d`.
Active Vortex hardlink: `cs-1.7.3-PL3.165-AIO-VR_RC59/SKSE/Plugins/CommunityShaders.dll`;
CommunityShadersTest is not this installation. V93 backend/V88 Input retained.

## V133 offline qualification

Integrity passes: 3,650 shader records, 1,629 content-addressed DXBC files
(113,347,516 bytes), 147 image-space class/descriptor records, two resource
setup records, no overflow/rejection event, contiguous ordinals and matching
frozen/native code hashes. Origins: 29 compiled, 3,615 disk cache, six memory
cache. 85 classes were unmapped. These are creation metadata, not proof that
all those shaders executed or that the post chain is complete.

`AFWNativeCatalogReplay.h` and `OCUAFWNativeCatalogReplay` reproduce compiler
requests solely from frozen bytes and the captured compiler identity. They
preserve nullable macros, native flags, Windows include casing, both native
include policies and native material stripping. No D3D device, camera macro,
native ShaderCache mutation or compact allocation is involved.

All 3,642 distinct captured compiler recipes now reproduce exact native DXBC,
covering all 3,650 captured shader observations. The initial 94-request selection
included all 28 compute recipes, all 43 paths/stages and selected skinned/deferred/
motion/terrain combinations. Both compact physical-camera variants compile for
all 94 selected requests and pass bound-resource/active-CB layout checks: 188
variants, zero rejections. These compile/ABI results do not prove geometry,
dispatch, temporal history, pixel quality or full runtime execution coverage.
Changed compiler/source identities reject before compilation; a final
28-compute replay also passes. The actual compiler export is resolved:
`&D3DCompile` can identify an executable import thunk instead of the DLL.

Compute observer diagnostics retain the first failing slot, target, reason
and MinHook status. Conflict/forwarding/depth tests pass on hardware and WARP:
21,536 checks and 8,664 exact depth pixels per device, debug enabled. Changes
are not deployed and are not a demonstrated visual fix. V133 receipt/snapshots:
`OpenCompositeSkyrimVR/tests/artifacts/v133-native-replay/20261002-193813-594996`.
Latest expanded receipt is `catalog-replay-verification.json`. The full Input
Release build also passed and was not deployed. The exact CS source question is
diagnostic context, not a blocker; the user does not require a frozen CS build.

## Source version reconciliation

The earlier dirty `cs-pl-vr` checkout at `a627376f` builds CS 1.5.2. Its
components were never deployed; do NOT deploy that DLL over the installed
CS 1.7.2. Offline component evidence remains valid for those exact fixtures,
not as qualification of the installed 1.7.2 feature graph.

An isolated CLI Git worktree now contains the current catalog candidate:
`C:/Users/JLWel/Documents/GitHub/cs-afw-172`, branch
`codex/afw-native-catalog-172`, base `4ecec677` from `origin/cs-1.7-PL-VR`.
That base builds 1.7.2 and falls in the package's build window. After normalizing
checkout line endings, 140 installed shader files match its tree; the remaining
10 contain the existing AFW changes. Exact baseline DLL/source reproduction is
NOT reproduced. The original matching PDB proves 238 of 250 compared source
checksums match this base and 12 differ, including State, Hooks, Upscaling and
InSceneOverlay. Only Globals.cpp's differing checksum was found in available
local Git history; 11 were not. PDB/file/history receipts are in V132's artifact.
Do not treat a rebuilt catalog DLL as behavior-equivalent to the original.
No feature, Upscaling, InSceneOverlay or HLSL in this new worktree was changed
for the catalog.

Exact submodules are checked out, including CommonLib's nested OpenVR. Build
uses the existing local static dependency prefix; it does not update that old
prefix. The candidate and baseline have the same version/exports; extra BCrypt
and OpenMP imports exist on this host. This is not binary behavior identity.

Use `python -m cmake` (4.2.3; PATH CMake is too old). Current new-tree Release
build `build/AFW-Catalog` has `AFW_NATIVE_CATALOG_SUPPORT=ON`;
AUTO_PLUGIN_DEPLOYMENT, ZIP_TO_DIST, AIO_ZIP_TO_DIST and BUILD_SHADER_TESTS are
OFF. Native catalog support defaults OFF, using inert stubs without the shared
contract dependency. The current ON build passed; a new 1.7.2 OFF build has not
been run. Old 1.5.2 ON/OFF evidence must not be represented as that control.

## Actual 1.7.2 catalog instrumentation

`src/AFW/NativeCatalog.h`, `NativeCatalogCore.h` and `NativeCatalog.cpp` record
successful actual CS material VS/PS/CS and utility/feature shader creation:
path, entry/profile, all nullable macros, flags, native bytecode SHA/size and
reflection of resource slots/dimensions, CB sizes/variables, signatures and
compute group dimensions. DXBC is saved once per content hash. Worker-thread
duplicates and class records are bounded and synchronized.

Native cache hits retain their origin (`memory_cache`/`disk_cache`). Their
current requested invocation is metadata; it does NOT prove the original
compiler recipe. Only freshly compiled observations carry
`qualifiedCompilerRecipe=true`. Offline native source reproduction must close
that gap before selecting compact variants.

Image-space class/name/source/descriptor observations include unmapped classes
and actual engine macro metadata. These are not qualified compiler recipes or
a full native engine shader/command graph. No descriptor map was expanded or
uncommented. Shader wrappers, native cache and normal compiler include behavior
stay in their native domains. Recorder errors permanently stop capture rather
than repeatedly attempting initialization or changing native render flags.

Shared collector tests run on hardware and WARP: 5 recipe/origin records and
3 persisted/reflected bytecodes per device, 8 concurrent duplicate workers,
cache origin distinctions, class overflow and invalid bytecode/output controls,
unchanged native CS binding/output pixels, and no D3D debug warnings. Verification
also reruns the earlier producer's Windows case-insensitive frozen include test
against actual `ISVolumetricLightingGenerateCS` sources (2 camera variants;
zero warm compilation). That include regression remains an older-source
component result, separate from the 1.7.2 recorder.

Reproduce offline verification with `prepare_afw_native_catalog.py` while the
baseline is installed and the config is absent. Its explicit `--deploy` stage
requires Skyrim stopped, verified matching source/binary hashes and a baseline
backup. It changes only the CS DLL hardlink and the explicit config. After the
run, restore the saved baseline CS DLL and disable/archive this exact config
before subsequent non-catalog comparisons; preserve the run evidence first.
The explicit `--restore` stage now performs stopped/hash-checked restoration,
archives only the matching config and preserves run logs.

## Earlier compact component evidence (old 1.5.2 source)

The separate bank freezes native/overlay include bytes, keys persistent DXBC by
source/compiler/native-code/full recipe/camera identity, and selects immutable
physical-camera variants without changing global VR defines or native cache
keys. V2 shared interface supports explicit epoch/catalog/frame contracts.
Existing native cache creations can be retained before preparation. Duplicate
and conflicting captures are checked. No compilation occurs in qualified
compact fixture frames.

- V129 `v129-compact-bindings/20261002-164406-661668/verification.json`:
  actual late raster selection after target/state flush, 48 draws / 24 frames
  across hardware and WARP, two allocation epochs per device, invalid domains
  and catalog/frame rejection controls.
- V130 `v130-compact-terrain/20261002-165753-421568/verification.json`:
  actual terrain CPU depth merge, native UNORM inputs, full selected-eye grid,
  resource generation and restoration, early native recipe hydration. Broader
  regression includes shadows, feature fixtures and same-eye temporal ownership.
- V131 `v131-compact-compute/20261002-171812-632386/verification.json`:
  actual engine wrapper route after reviewed compute target flush. Hardware and
  WARP total 568 dispatches / 48 raster draws. Supplied native shader controls
  selection; previous bound CS cannot select the wrong shader. Cached compact
  objects normalize back to original native objects for independent domains.
  Tagged 2D UAVs are required; dispatch dimensions remain UNQUALIFIED by this
  route. Archived reviewed VR body is evidence, not live call-order proof.

Contact shadows already own selected-camera Bend dispatch, depth ratio,
foveation, bounds, derived provenance and local filtering in the old component.
Shared same-eye GI history is a standalone contract fixture, not the actual
1.7.2 GI ping-pong/scratch graph. Do not port old preexisting Upscaling/overlay
changes over the new renderer. The old workspace remains dirty and intact.

## Whole-pipeline work still required

1. Native creation width/layout and explicit allocation epoch must be qualified.
2. Complete native/replacement shader catalog and two camera variants, including
   original/unmapped image-space paths and cache-recipe reproduction.
3. Actual camera, viewport, geometry count/input layout and engine cached state.
4. Full 1.7.2 feature target, dispatch and direct D3D binding ownership.
5. GI/other temporal buffers, independent histories and cross-eye ownership.
6. Independent cube/MSAA/array/buffer/volume targets and correct per-eye UI.
7. Actual finished-pair XR acquire/wait/release and no later partner processing.

BeginTechnique material binds precede target/state flush. Compact selection must
preserve logical native wrappers and happen under explicit pass ownership/after
actual flush. Direct utility/feature bindings still need their own coverage.
Do not infer compact from image width, globally remove VR, halve every instance
count, or permit packed fallback after allocating compact images. No new render
or final AFW performance comparison exists yet. V124's approximately 33.3%
rendering-only command-interval reduction is neither GPU busy time nor a ceiling.
