# Early single-eye world rendering investigation

The user explicitly redirected optimization toward making the engine attempt
only one world eye, before stereo submission, rather than concentrating on late
draw/scissor adjustments. Preserve V35 behavior while investigating this earlier
boundary. Measure total GPU cost and remaining geometry/pixel work; reductions
in submitted draw counts alone are not a performance result.

## Local source leads (not yet validated engine contracts)

In sibling `cs-pl-vr`:

- `extern/CommonLibSSE-NG/include/RE/R/Renderer.h` exposes `GetDrawStereo()` at
  VR RVA 0x3181708. The comment calls it a geometry-shader-instancing control.
  Do not assume it controls every two-instance vertex draw or constitutes a
  complete engine mono-render switch.
- `RendererShadowState.h` has per-eye camera data at VR +0x3e0 and a separate
  member named `drawStereo` at +0x880. The header calls it float, but the loaded
  engine reads/writes this address as a BYTE (see below). Do not use the header
  type to mutate this state. It is not the same storage as the global bool.
- `Common/VR.hlsli` b13 contains `StereoEnabled`, eye offset and clip edges.
  `GetEyeIndexVS()` returns `StereoEnabled * (instanceID & 1)`. Turning off
  StereoEnabled selects eye zero and changes clip-space placement as well as
  clipping. Correct alternating-eye world rendering needs a verified camera,
  viewport/target and shader-state contract, not a lone flag toggle.
- `Deferred.cpp` has existing `Main_RenderWorld`, opaque world batch-start,
  and first-person boundaries. `FrameAnnotations.cpp` names separate Depth,
  World, First Person and Water Effects passes. These are candidates for a
  scoped engine-state change and measurement, not yet proof all writers fit.

Read sibling AGENTS.md and its required upscaling investigation memory. No
sibling source, CS shaders, game binary or installed Input/OC was changed.

## Loaded-code audit prerequisite

An initial on-disk disassembly search produced no direct references to the
candidate bool. The executable .text bytes are not a trustworthy basis for this
search (protected on-disk image); zero hits do not refute runtime use. The result
in `tests/artifacts/engine-eye-investigation/stereo-flag-xrefs.json` is NOT proof
that the candidate control is unused.

Prepared `tests/afw_engine_stereo_audit.py`: opens a running Skyrim process with
read/query rights, reads executable sections and the candidate bool, locates
RIP-relative references to the candidate flag and documented VRValues buffer,
and disassembles containing functions using PE exception bounds. No writes,
thread suspension, debugger attach or renderer-state mutation. Capstone was
installed only in `tests/artifacts/engine-eye-investigation/python-tools`.
The script's CLI was checked; initially Skyrim was not running.
Requested that the user launch normally and leave it at the main menu.

User subsequently launched to main menu. Read-only audit could not start:
PID 87364 permits QUERY_LIMITED_INFORMATION but rejects VM_READ plus QUERY_INFORMATION
with Win32 error 5 (Access denied). Token queries confirm Skyrim is elevated and
the audit process is not. No loaded code was read, no renderer state changed,
and no privilege escalation attempted. The subsequent unelevated run succeeded
as described below. Do not assume the initial on-disk zero references are valid.

## Successful loaded-code capture and engine draw contract

The user relaunched and reported main menu again. Read-only capture succeeded
against PID 61512. `tests/artifacts/engine-eye-investigation/main-menu/` contains
the executable-section snapshots and disassembly. Main-menu residence is no
longer necessary for this static investigation. No renderer state was changed.

- Executable SHA256: `6961efb4f4775a307b0fc9a3d637542c1e090be207d3b09467eab216b7f87971`.
- `.text` capture SHA256: `1263b629319d5dab56ed0c763084e1baf94ea206e0226f764f47e899a81229f1`.
- Candidate byte was `01`. Audit including the cached byte found 60 direct
  RIP-relative references to the stereo flag, VRValues pointer, and cached byte.
- PE unwind entries can split a function into multiple ranges. In particular,
  `dc2ea5` is an internal range of the function beginning at `dc2e70`; do not
  install a function-entry hook at an unwind fragment.
- Existing CS call-site hooks appear in the captured code. Out-of-module call
  targets displayed using an RVA origin can look negative. Preserve existing
  hook chains; those targets are not corrupt native calls.

The switch controls engine draw expansion, not only geometry-shader selection:

| Evidence (SkyrimVR 1.4.15 RVAs) | Observed behavior |
| --- | --- |
| `134851c` -> `134852d` | Loads renderer object address `3181700` into RCX, calls `dbdd00`. |
| `dbdd20`, `dbddc7`, `dbddd8` | Saves that object in RBP, tests BYTE `[RBP+8]`, branches to mono draw when zero. Thus the tested address is `3181708`. |
| `dbdde5` / `dbde0c` | Stereo branch sets instance count 2; mono branch calls context vtable `+0x60` (`DrawIndexed`). |
| `dbde50`, `dbdefb`, `dbdf19`, `dbdf27`, `dbdf40` | Second helper has the same object+8 switch; stereo `DrawIndexedInstanced` at `+0xa0`, mono `DrawIndexed` at `+0x60`. |
| `dbdf90`, `dbe068` through `dbe09b` | Object-instanced helper retains RCX in R14, tests `[R14+8]`, doubles the supplied count for stereo and keeps the original count for mono. |
| `dc3260` through `dc3284` | Compares global stereo byte with cached BYTE at `3181630`, updates cached state. |
| `dc32d6` through `dc330f` | Converts stereo byte to float and uploads it at b13 offset 4 (`StereoEnabled`); same state-flush function selects GS state. |

This establishes an earlier engine-owned way to avoid the extra eye instance
in these draw helpers, including object instancing. It does NOT establish that
the entire second-eye frame, visibility traversal, shadow work, depth work,
compute passes, or postprocessing disappears. No new GPU performance result
was collected, and the proportion of live world work covered remains unmeasured.

## World boundary and right-eye constraints

`Main_RenderWorld` at `1323b10` clears the stereo byte at `1323cb8`, then sets
it to 1 at `1323e15` before calling `12ff0e0`. Merely setting mono on entry to
the outer world function cannot control the later world draws.

The known opaque batch boundary is the call at `130942e` (address-library
99938 / `13093a0` + `0x8e`). It is already wrapped by CS's
`Main_RenderWorld_Start`. Other calls in this parent dispatch other groups;
the first opaque batch is not the whole world. A scoped experiment must be
inside the engine's stereo reset and account for CS's deferred setup/composite,
retained Utility depth, current hands, and the exact per-eye UI producer.

The existing mono shader contract cannot simply be used for both AFW phases:

- Local `Common/VR.hlsli` `GetEyeIndexVS` multiplies instance parity by
  `StereoEnabled`. `GetEyeIndexPS` also multiplies the screen-derived eye by
  `StereoEnabled`. With mono both choose eye 0, including on a right viewport.
- `GetVRVSOutput` changes clip-space X from packed stereo placement to full
  mono placement and disables stereo clip/cull edges. Camera selection and
  viewport placement must agree with these semantics.
- `State::SetCameraData` (`dcf4f0`) uses flags bit 0 as the camera-cache jitter
  key, then calls `dd16d0`. That routine copies cached eye matrices and current/
  previous position adjustments into renderer state and calls the per-frame
  camera upload (`dbce30`). Flags bit 0 is not an eye selector.
- A separate DWORD at `3186c68` selects the default camera slot for several CPU
  readers: explicit index 0/default is remapped to that slot, explicit positive
  index remains positive. `dd16d0` also uses it for its destination slot, so
  changing it before camera setup could overwrite the right-eye state.
  The direct-reference scan found its zero initialization at `5b8c8f`; this
  is not proof there are no indirect writers.
- Therefore neither flipping the stereo byte alone nor changing that camera
  DWORD alone is a verified alternating-eye contract. Copying only a view
  matrix would also omit per-geometry offsets and temporal camera data.

Saved follow-up evidence: `camera-world-detail.txt`,
`camera-index-references.json`, `camera-index-functions.txt`, and
`engine-world-and-draw-callers.txt`. The offline camera-index scan used
Capstone `skipdata=True`; an earlier scan without it stopped early and its
empty output was discarded, not treated as evidence.

## Implementation and measurement boundary

The next implementation should coordinate the engine switch with an explicit
selected-eye shader contract, preferably at the existing world-batch/CS shader
boundary. Preserve both native camera slots; VS and PS must agree on physical
eye, packed target coordinates and screen-space resource reads. Enable only
when every shader/geometry route in the selected scope supports that contract.
Restore ordinary stereo before retained depth, hands, UI and other excluded
work. Test both source-eye phases and restoration through loading/reloading.

Before claiming benefit, collect matched baseline stereo, current V35 AFW and
candidate samples: total app GPU time, world-scope GPU duration, IA vertices/
primitives and VS/GS/PS invocation counts, and AFW reconstruction/retention/
copy costs. Use asynchronous timestamp/disjoint and pipeline-statistics queries
in a bounded measurement mode; no per-draw blocking readback. Report retained
depth/compute/postprocessing costs separately and keep instrumentation out of
normal performance runs. The user's 10.9 -> 10.4 ms comparison remains the
only reported matched-view net GPU comparison, not a result for this candidate.

Installed OC V33 / Input V35 and INI/CS settings remain unchanged. No new
renderer experiment has been built or deployed by this read-only investigation.

Next: verify loaded-code reader/writer functions and camera/state propagation,
then choose the earliest world-specific boundary supported by that evidence.
An experimental change must restore state for current depth, hands and UI and
validate both source-eye phases. Compare baseline, current AFW and the candidate
at the same view, using GPU duration plus invocation/work counters and visual
checks. Do not label late scissoring as eliminating an entire eye pipeline.
