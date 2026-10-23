# V33: ship precompiled core warp shaders

The user asked whether startup warm-up is shader compilation and whether shaders
can be precompiled/reused until they change. The visible native-runtime delay is
primarily explicit qualification policy: `NativeRuntimeLifecycle` waits 10 seconds
before hook priming, then 8 seconds before retention/activation. Renderer-domain
changes can restart it. The gate avoids binding gameplay observers to loading/menu
thread/resource state. Timers are conservative sequencing, not proof of readiness
and not an intrinsic shader requirement. Replacing them with explicit readiness
conditions remains separate work; do not simply remove them.

The V32 live logs confirm the distinction: core shader initialization completed at
04:07:29.761; warm-up began at 04:07:39.782. Priming started at 04:07:49.778, then
qualification restarted at 04:07:49.910. The next priming interval began at
04:07:59.909 and activation at 04:08:07.910. The 18-second wait was not a compiler
working continuously for 18 seconds. No isolated compilation-duration benchmark
was collected.

## Implementation

Windows builds now run `scripts/precompile_afw.py` before DrvOpenXR. It extracts
the existing embedded sources and compiles seven release entry points: main warp,
native hands, stereo depth/color, body depth/color, and capture atlas. The exact
existing `cs_5_0`, row-major, strictness and optimization-level-3 contract is retained.
Bytecode is packaged in the DLL via a generated header. End users need no first-run
precompile operation or writable shader-cache directory for these seven shaders.
The driver still creates device shader objects at runtime; instantaneous startup
is not promised.

The build cache compares exact source, entry, profile, flags and compiler DLL
SHA256. Each cached bytecode blob has a verified content hash and format/size
sanity check; damaged or missing cache entries recompile. Output headers are only
rewritten when contents change. An unrelated C++ edit does not recompile HLSL.
Changes to one embedded source recompile only its entry points. The generator uses
System32 D3DCompiler 47 and Python 3.8+ on the build machine. Debug builds retain
the previous debug runtime-compilation path. This does not precompile unrelated
OC/Input/UI/upscaler helper shaders or Community Shaders' own shader collection.

No HLSL rendering algorithm, readiness timer, Input binary, INI or CS setting
changed. V32's NPC correction and V30's UI producer/composition are retained.

## Verification and deployment

`AFWPrecompiledTests.cpp` verifies all seven packaged blobs are byte-for-byte
identical to compiling the preserved V32 shader source under the previous release
flags (283,248 bytes total). All seven create successfully on hardware and WARP
with the D3D debug layer and no warnings. This validates the actual shipped
bytecode, not merely an independent source recompile.

Build-cache tests cover initial compilation, reuse without header timestamp
changes, unrelated C++ edits, changed shader source, corrupted bytecode/metadata,
compiler changes and flag changes. The real incremental OC build reports
`compiled=0, reused=7`, with no ASWProvider recompilation. Initial and incremental
curated Release builds passed. Broad/curated provider and generator match.
Logs and receipts: `tests/artifacts/v33-precompiled/`.

V33 is installed in game and Vortex, SHA256
`09EFA72673F8251FF32834F3BE94E1F542AECC04B79DE9F7DFA2E3991C780D34`.
The deployment receipt records its V32 backup and unchanged input/settings hashes.
No new capture is armed or extra NPC regression run requested. The next normal
startup should log `loaded 7 build-precompiled shaders`; live startup remains
unverified. The 10+8-second qualification timers still apply.
