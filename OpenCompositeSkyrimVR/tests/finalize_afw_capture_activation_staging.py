"""Record V141 installed integrity and preserve the historical handoff bytes."""
import hashlib
import json
from pathlib import Path
import re
from verify_afw_compact_boundaries import ROOT, GAME, INPUT, installed_sources, sha
from verify_afw_capture_activation import validate_receipt
from afw_native_execution import INPUT_LINK, ORIGINAL_CS, stopped


def main():
    stopped()
    proof = validate_receipt()
    artifact = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v141-native-execution'
    receipt = json.loads((artifact/'deployment.json').read_text(encoding='utf-8'))
    assert receipt['status'] == 'deployed' and not receipt['gameLaunched']
    input_path = GAME/'Data/SKSE/Plugins/OpenCompositeInput.dll'
    assert sha(input_path) == sha(INPUT_LINK) == sha(INPUT/'build/vs/Release/OpenCompositeInput.dll') == receipt['candidateInputSHA256']
    assert (input_path.stat().st_dev, input_path.stat().st_ino) == (INPUT_LINK.stat().st_dev, INPUT_LINK.stat().st_ino)
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == ORIGINAL_CS
    previous = json.loads((artifact/'verification.json').read_text(encoding='utf-8'))
    for item in previous['baseline']:
        if Path(item['path']).name not in ('OpenCompositeInput.dll', 'opencomposite.ini'):
            assert sha(Path(item['path'])) == item['sha256']
    original = next(p for p in receipt['originals'] if Path(p['path']).name == 'opencomposite.ini')
    ini = Path(original['backup']).read_bytes()
    assert hashlib.sha256(ini).hexdigest() == original['sha256']
    for key in (b'afwEnabled', b'dlssEnabled'):
        ini, count = re.subn(rb'(?m)^('+key+rb'\s*=\s*)true(?=\r?$)', rb'\1false', ini)
        assert count == 1
    assert (GAME/'opencomposite.ini').read_bytes() == ini
    assert {p.name for p in GAME.glob('*.request')} == {'NativePipelineCapture.request'}
    assert sha(GAME/'NativePipelineCapture.known.json') == sha(artifact/'known-programs.json')
    integrity = dict(staged='V141', passed=True, shaderFilesUnchanged=len(installed_sources()), originalCS=True,
        backendUnchanged=True, inputHardlinkPreserved=True, inputSHA256=sha(input_path),
        onlyINIChanges=['afwEnabled=false', 'dlssEnabled=false'], originalResolutionAndFOVPreserved=True,
        domains=proof, gameLaunched=False, wholePipelineReady=False, performanceMeasured=False)
    (artifact/'staged-integrity.json').write_text(json.dumps(integrity, indent=2)+'\n', encoding='utf-8')
    handoff = ROOT/'OpenCompositeSkyrimVR/doc/AFW-HANDOFF-20260910.md'
    prefix = f"""# CURRENT AFW HANDOFF - 2026-10-04 - V141 staged

V140 was collected and restored, but captured ZERO commands. Its startup health
check saw no context owner/named boundaries before the observer set was ready:
observer_coverage_failure, compute=false, computeReason=none, namedBoundaries=0.
The later installation log had context=false but compute/draw/resources=true.
This run is failed evidence, not actual layout qualification or a benchmark.

V141 fixes the lifecycle race: Initialize retains creation code/initial CPU
uploads while pending. Attach retains the immediate context but cannot activate
issued-work observation. Start publishes Active only after complete hook health
succeeds. Draw callbacks during installation cannot refresh health, sample frames
or spend command budgets. Failed installations still stop; no timer/retry grant.
Health records distinguish context, compute subscriber and named-boundary status.

Hardware and WARP reproduce an early native draw before activation (221 unchanged
pixels), then preserve four commands/663 pixels and thread-handoff sampling (six
world/four menu frames, 3536 unchanged pixels). Initial CPU uploads survive pending
startup; three missing-context/compute/resource failures are rejected. Public
resource/IA/geometry regressions preserve 1989 pixels per device with no warnings.
V140's immutable camera/instance/post fixtures remain evidence for their unchanged
adapters; 92 camera variants are cached, but not connected to the live renderer.

Current Input candidate: {receipt['candidateInputSHA256']}
Original CS/backend and all 150 shader files remain unchanged; Input's Vortex
hardlink is preserved. Resolution/FOV are unchanged. AFW/DLSS temporarily off for
passive native observation. Skyrim was NOT launched. Driver now defaults to 141.
After the user exits: collect then restore with tests/afw_native_execution.py;
use explicit --version for historical receipts. Do not verify baseline while staged.

Next test: wait for normal shader compilation, load the outdoor save, look/move
normally for 60 seconds, open journal/inventory for eight seconds, close it,
continue 15 seconds and exit. Native visuals/no phases/no blank eye are expected.
This combined capture supplies actual IA frequencies/per-draw matrices required
to connect the single-eye scene path; it does not measure performance.

All seven whole-pipeline gates remain closed; ENB is unqualified. Final target:
one alternating physical eye through scene/post at unchanged native per-eye grid
and FOV -> warp -> per-eye UI -> finished pair directly to XR, no generated-eye post.

Evidence: tests/artifacts/v141-capture-activation/verification.json
Deployment/integrity: tests/artifacts/v141-native-execution/
Details: doc/AFW-compact-live-producers-20261002.md

Historical handoff follows; its old run instructions are superseded above.

""".encode('ascii')
    old = handoff.read_bytes()
    if not old.startswith(b'# CURRENT AFW HANDOFF - 2026-10-04 - V141 staged\n'):
        handoff.write_bytes(prefix+old)
        assert handoff.read_bytes()[len(prefix):] == old
    print(json.dumps(integrity))


if __name__ == '__main__':
    main()
