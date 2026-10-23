"""Record V140 installed integrity and prepend the byte-preserved handoff."""
import hashlib
import json
from pathlib import Path
import re
from verify_afw_compact_boundaries import ROOT, GAME, INPUT, installed_sources, sha
from verify_afw_world_camera_domains import validate_receipt
from afw_native_execution import INPUT_LINK, ORIGINAL_CS, stopped


def main():
    stopped()
    proof = validate_receipt()
    artifact = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v140-native-execution'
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
    sources = installed_sources()
    integrity = dict(staged='V140', passed=True, shaderFilesUnchanged=len(sources), originalCS=True,
        backendUnchanged=True, inputHardlinkPreserved=True, inputSHA256=sha(input_path),
        onlyINIChanges=['afwEnabled=false', 'dlssEnabled=false'], originalResolutionAndFOVPreserved=True,
        domains=proof, gameLaunched=False, wholePipelineReady=False, performanceMeasured=False)
    (artifact/'staged-integrity.json').write_text(json.dumps(integrity, indent=2)+'\n', encoding='utf-8')
    handoff = ROOT/'OpenCompositeSkyrimVR/doc/AFW-HANDOFF-20260910.md'
    prefix = f"""# CURRENT AFW HANDOFF - 2026-10-04 - V140 staged

V139 was collected and restored. It captured 30,928 commands, 121,803 resource
operations and all 91,555 named globals, with zero lost CPU uploads/code metadata.
There are 46 native stereo vertex programs across 15,127 world/menu draws. Current
and previous physical-eye matrices differ; SharedData still names a 7294x3647
stereo image. Preserve both camera entries/VR ABI, adapt local image dimensions.

V140 implements a prepared stereo-instance IA lease: halve confirmed pair count
and nonzero even data step rates, preserve StartInstanceLocation/geometry buffers,
restore native layout. Unknown/odd/independent/extra-stage work stays unqualified.
Hardware/WARP each compare 452,568 pixels and 96 objects with half IA work per
camera. Merely halving counts without fixing data frequencies fails 708 pixels.
All 46 actual native recipes reproduce exactly; 92 compact camera variants compile
with active CB ABI preserved and pass hardware/WARP bank/cache loading. The cache
covers native code, source/compiler contents, complete ordered macros and eye.
Both devices pass 92 cache round trips and 184 camera/independent selections.

The adapters/bank are NOT active in Skyrim and no performance gain is claimed.
The unchanged V139 seven-program native post adapter remains qualified offline.
All seven whole-pipeline readiness domains remain closed; ENB is unqualified.
The remaining integration must retain full native per-eye grid/FOV and deliver:
one alternating-eye scene+post result -> warp -> per-eye UI -> finished pair to XR.

V140 schema-5 capture now observes public input-layout creation descriptors,
bound IA buffers/strides/offsets/indices and named VS PerGeometry uploads on direct
instanced draws. Missing layout creation is explicit. No image/vertex GPU readback,
provider fork, private provider ABI, resolution override or live render rewrite.
The existing metadata/DXBC/CPU budgets are unchanged. Geometry/IA observation and
execution/thread-handoff GPU fixtures pass on hardware/WARP with no warnings.

Current installed Input candidate: {receipt['candidateInputSHA256']}
Original CS/backend and all 150 installed shader files remain unchanged; Input's
Vortex hardlink is preserved. Only temporary native observation AFW/DLSS settings
are off. Original Input/INI contents are in the V140 deployment receipt.
Skyrim was NOT launched. Driver defaults to 140; use explicit --version for old
captures. Do not call verification while staged. After the user exits, collect
then restore with tests/afw_native_execution.py before further baseline checks.

Next headset test: wait for normal shader compilation, load the outdoor save,
look/move normally for 60 seconds, open journal/inventory for eight seconds,
close it, continue 15 seconds and exit. Expect native visuals, no phase change or
blank eye. This combined run qualifies actual layout frequencies/per-draw cameras;
it is not a performance comparison and need not be perfectly stationary.

Evidence: tests/artifacts/v140-world-camera-domains/verification.json
Deployment: tests/artifacts/v140-native-execution/deployment.json
Integrity: tests/artifacts/v140-native-execution/staged-integrity.json
Details: doc/AFW-compact-live-producers-20261002.md

Historical handoff follows; its old run instructions are superseded above.

""".encode('ascii')
    old = handoff.read_bytes()
    if not old.startswith(b'# CURRENT AFW HANDOFF - 2026-10-04 - V140 staged\n'):
        handoff.write_bytes(prefix+old)
        assert handoff.read_bytes()[len(prefix):] == old  # Preserve invalid-UTF8 historical bytes too.
    print(json.dumps(integrity))


if __name__ == '__main__':
    main()
