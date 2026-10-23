"""Check V143 installed integrity and prepend a byte-preserving handoff."""
import json
from pathlib import Path
import re
from verify_afw_compact_boundaries import ROOT, GAME, INPUT, installed_sources, sha
from verify_afw_command_constants import validate_receipt
from afw_native_execution import INPUT_LINK, ORIGINAL_CS, stopped


def main():
    stopped()
    proof = validate_receipt()
    artifact = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v143-native-execution'
    receipt = json.loads((artifact/'deployment.json').read_text(encoding='utf-8'))
    assert receipt['status'] == 'deployed' and not receipt['gameLaunched']
    native = GAME/'Data/SKSE/Plugins/OpenCompositeInput.dll'
    assert sha(native) == sha(INPUT_LINK) == sha(INPUT/'build/vs/Release/OpenCompositeInput.dll') == receipt['candidateInputSHA256']
    assert (native.stat().st_dev, native.stat().st_ino) == (INPUT_LINK.stat().st_dev, INPUT_LINK.stat().st_ino)
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == ORIGINAL_CS
    verification = json.loads((artifact/'verification.json').read_text(encoding='utf-8'))
    assert sha(GAME/'openvr_api.dll') == next(f['sha256'] for f in verification['baseline'] if Path(f['path']).name == 'openvr_api.dll')
    original_ini = next(Path(f['backup']) for f in receipt['originals'] if Path(f['path']).name == 'opencomposite.ini')
    ini = original_ini.read_bytes()
    for key in (b'afwEnabled', b'dlssEnabled'):
        ini, count = re.subn(rb'(?m)^('+key+rb'\s*=\s*)true(?=\r?$)', rb'\1false', ini)
        assert count == 1
    assert (GAME/'opencomposite.ini').read_bytes() == ini
    assert {p.name for p in GAME.glob('*.request')} == {'NativePipelineCapture.request'}
    assert sha(GAME/'NativePipelineCapture.known.json') == sha(artifact/'known-programs.json')
    integrity = dict(passed=True, staged='V143', inputSHA256=sha(native), inputHardlinkPreserved=True,
        originalCS=True, backendUnchanged=True, originalResolutionAndFOVPreserved=True,
        onlyINIChanges=['afwEnabled=false', 'dlssEnabled=false'], shaderFilesUnchanged=len(installed_sources()),
        domains=proof, gameLaunched=False, wholePipelineReady=False, performanceMeasured=False)
    (artifact/'staged-integrity.json').write_text(json.dumps(integrity, indent=2)+'\n', encoding='utf-8')
    prefix = f"""# CURRENT AFW HANDOFF - 2026-10-04 - V143 staged

V141 collected/restored. Startup activation worked, but capture stopped at
state_capacity before the menu: 14,463 commands, 59,068 resource operations,
12,000 states; no missing layouts/geometry/globals or shader metadata. This is
a failed full census, not a benchmark. Exclude its 2,439 open-frame commands.

V142 uses only four fully closed world frames (998/999/1238/1239). Exact native
compiler/source/camera receipts qualify 6,124 stereo draws, 45 programs across
all seven scene families, 24 original IA layouts and 52 shader/layout pairs.
One previously observed VS was absent and remains outside this narrower proof.
AFWCompactSceneDraw.h joins the actual native shader identity, cached camera
bank and IA lease. It selects one physical eye, halves confirmed pair counts
and nonzero instance data frequencies, and restores native VS/IA afterward.
It remains disconnected from live compact allocation/presentation readiness.

Actual native/cached VS output comparisons pass hardware/WARP: 208 cases,
91,560 components each, 129 actual captured uploads. Vertex/instance data,
145 unobserved material/bone buffers and grass collision input are synthetic.
16 negative controls catch missing instance-frequency conversion (2,736
component differences); 1,040 invalid leases preserve native bindings. IA work
is half per camera. Hardware vertex-cache reuse is fixture-specific; there is
no new Skyrim GPU-busy or final AFW savings measurement. ENB remains unqualified.

V143 schema 6 moves exact CPU content/range/write provenance onto each command
while interning stable binding/IA/output state. All 14,463 prior commands
reconstruct exactly; their binding states drop from 12,000 to 8,258. Bounds stay
12000 states/128 MiB metadata/16 MiB unique CPU data. Hardware/WARP each preserve
12,001 unique uploads/writes using one state (<10 MiB metadata), plus original
startup/thread/menu/resource forwarding tests. Named instanced VS PerTechnique,
PerMaterial, BonesBuffer and PreviousBonesBuffer uploads are now observed;
unrelated same-slot layouts and GPU-written bytes stay explicitly unavailable.

Staged Input candidate: {receipt['candidateInputSHA256']}
Original CS/backend and 150 installed shaders unchanged; Vortex hardlink intact.
Resolution/FOV unchanged. AFW/DLSS temporarily off for native metadata capture.
Skyrim NOT launched. Driver defaults to 143; use --version 141 for its old receipt.
After next exit: collect then restore using tests/afw_native_execution.py.

Next test: wait for normal shader compilation, load the outdoor save, look/move
normally for 60 seconds (include a moving NPC if convenient), open journal or
inventory for eight seconds, close it, continue 15 seconds, then exit.
Native visuals, no phases/blank eye, expected. Purpose: complete world/menu
bindings and actual bone/material uploads needed for the single-eye scene path.
No detailed visual watching or timing comparison is required for this capture.

All seven whole-pipeline gates remain closed. Final target remains one alternating
physical eye through scene/post at full native per-eye resolution/FOV -> warp ->
per-eye UI -> finished pair directly to OpenXR, no generated-eye post-processing.
Evidence: tests/artifacts/v142-observed-instances/verification.json and
tests/artifacts/v143-command-constants/verification.json.
Deployment: tests/artifacts/v143-native-execution/.

Historical handoff follows; its old test instructions are superseded above.

""".encode('ascii')
    handoff = ROOT/'OpenCompositeSkyrimVR/doc/AFW-HANDOFF-20260910.md'
    old = handoff.read_bytes()
    if not old.startswith(b'# CURRENT AFW HANDOFF - 2026-10-04 - V143 staged\n'):
        handoff.write_bytes(prefix+old)
        assert handoff.read_bytes()[len(prefix):] == old
    print(json.dumps(integrity))


if __name__ == '__main__':
    main()
