# V98 R3 source capture results and R4 menu follow-up

Update after the 19:58 R4 run: both original Journal producer samples and all
24 additional source frames were saved. The Journal geometry has now passed
offline independent-eye replay. See `AFW-v99-isolated-ui-replay-20260928.md`
for results, limitations and restored installed state. The R4-pending text
below records the earlier deployment checkpoint.

R3's 19:15 run successfully recorded all three source bursts: 24 eye frames,
comprising two four-frame gameplay sequences and one four-frame Journal
sequence. The thread handoff from loading to gameplay is now recorded and
accepted. No current native partner image is needed by the offline warp below.
This is still diagnostic preparation for the one-eye pipeline, not a promoted
runtime or performance measurement.

## Captured composition boundaries

Raw source data:
`C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures/SourceInputsV98-85004-1244267875/`.
Audits, preserved logs and derived replays:
`tests/artifacts/v98-source-inputs/run-20260928-1915/`.

All 24 source frames pass `audit_afw_source_canvas_capture.py`. The separate
world and UI planes explain the submitted RGB as `UI.rgb + world.rgb * UI.a`
with zero mismatching pixels and maximum error 0.498047 on the 0-255 scale.
This verifies the finished-world/final-UI composition boundary in the recorded
gameplay and Journal frames; it does not provide original menu geometry.

Each expanded eye source is 3830x2758; the native display crop is 2554x2554.
Source area is 1.61939 times one native display eye. That overscan cost must be
included in eventual native/current/new GPU comparisons; source-only rendering
at this allocation is not half the native stereo pixel work. These captures
also incur staging, mask collection and disk activity and cannot measure the
shipping performance gain.

All gameplay frames contain qualified observed-player-LIGHTING masks, with
1,019,879 to 1,192,732 marked source pixels per eye frame. Journal explicitly
lacks that semantic mask; no mask is fabricated. Color, depth, raw motion,
camera matrices and resource/eye/frame identities pass their existing checks.
The contact sheet was inspected: hands/weapon, NPCs and projected Journal are
present in the expected bursts.

## Offline separated-world replay

Extended the existing source replay adapter and GPU tool to consume the
captured pre-UI world color and historical player masks. Four cases use the
last gameplay pair in each of the two bursts, in both reconstruction directions.
The GPU receives current real source color/depth and previous target-eye
color/depth/motion/mask, plus camera transforms. Native current partner color,
depth and player mask remain in a separate CPU scoring folder. Menu replay is
excluded because its original geometry is still missing.

Camera transforms retain the V96/V97 conventions, including explicit 70 game
units per metre. That value is caller-supplied, not a captured effective setting.
Historical color is the separated world plane, so projected UI is not warped
using unrelated world depth. Existing current-real visibility checks and source
edge guards remain enabled. No shader algorithm or live rendering policy changes.

Release replay passes 1,286,376 checks on hardware and 1,286,376 on WARP with
D3D debug validation. Hardware/WARP coverage differs at 92 of 26,091,664 output
pixels. A control withholding only the historical player mask passes 1,286,372
checks and is byte-identical to the masked hardware replay in all 20 output
files (color, depth, current/history projection and camera motion). Therefore
these particular samples demonstrate no additional quality gain from semantic
history exclusion. They establish the data path and preserve existing results;
they do not show that semantic ownership is unnecessary in other motion cases.

CPU reference scoring:

| Region | Pixels | Unknown | Depth mismatches among known pixels |
| --- | ---: | ---: | ---: |
| Entire output | 26,091,664 | 480,570 | 424,331 |
| Observed player LIGHTING | 2,915,458 | 57,483 | 122,179 |
| Outside that player mask | 23,176,206 | 423,087 | 302,152 |

Unknown coverage ranges from 1.06% to 3.02% per case. Inspection of the first
comparison shows holes at hand silhouettes and foliage. Depth agreement alone
does not establish correct color. This output is not suitable for runtime
promotion. No current native partner depth or per-eye postprocessing was added
to conceal the remaining reconstruction limits.

Evidence: `source-audit/`, `world-inputs/`, `world-control-inputs/`,
`world-hardware/`, `world-warp/`, `world-control-hardware/`, `world-report/`,
`world-mask-comparison.json`, `world-mask-byte-comparison.json` and build/test logs.
An initial build command targeted the wrong build tree and failed before
compilation; the successful build uses Input's CMake target.

## Menu producer capture and installed R4

`UIProducerV98-85004-1244267875` stopped with
`ui_shader_or_layout_not_observed`. Its partial receipt recorded the vertex
shader (5644 bytes) and pixel shader (22248 bytes), then failed on input layout
metadata. It wrote no usable menu producer bundle. The old receipt cannot
distinguish quota exhaustion from a missed layout-creation entry; neither cause
is asserted as established.

R4 addresses both weaknesses in the observer: repeated interned-object metadata
is charged only once; layout descriptors have a separate bounded 8 MiB reserve
from the 128 MiB shader pool; and layout creation observes up to eight distinct
public device entries instead of assuming the first device's entry covers all
later devices. Original creation calls execute once and rendering is unchanged.
Attach and missing-metadata receipts report creation counts, quota use, rejects
and hook failures. Missing required metadata still prevents certification.

Release Input builds. Menu/producer tests pass 82,087 checks on hardware and
82,087 on WARP. Tests now call the actual hooked CreateInputLayout API, verify
metadata exists before any manual description, check duplicate accounting, and
create a late layout after exhausting the shader quota. Existing startup,
thread-handoff, frozen-input and pixel-composition tests remain passing. The
saved synthetic producer bundle passes the independent auditor with no input
omissions and maximum blend error 0.137253/255. Live R4 capture remains unverified.

R4 Input was installed in game and Vortex at 19:29:03:
`f7459f646cf83f8431c535e2ca9c2d0b84c86d4aeeb97ef5b3e6d9923a58e2ca`.
Authoritative receipt: `tests/artifacts/v98-source-inputs/deployment-r4.json`.
Backend and INI retain their R2 hashes. The UI producer request is rearmed.
Accepted V93/V88/pre-test-INI backups are unchanged, and the restore script now
prefers the R4 receipt. The pre-test INI includes the older DLSS setting.

Only a short menu follow-up is needed: load the outdoor save, allow about five
seconds for gameplay, open Journal for 25 seconds with gentle head movement,
close it, wait ten seconds and quit. There is no phase change or blank eye.
The completed 24-frame source dataset remains authoritative even if this shorter
run does not finish another source recorder. Audit UIProducerV98 first afterward.
Do not repeat the full outdoor recording merely because the new source recorder
is incomplete. Once original menu geometry is captured, continue source-only
per-eye menu reconstruction and remaining hand/disocclusion work before enabling
engine mono rendering and measuring native/current/new settled timings.
