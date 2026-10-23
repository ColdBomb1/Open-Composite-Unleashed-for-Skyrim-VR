"""Preserve the reported V93 DLSS run without changing its configuration."""
import hashlib
import json
from pathlib import Path
import shutil
from afw_runtime_profile_report import report

tests = Path(__file__).resolve().parent
out = tests / 'artifacts/v93-dlss-path-audit-20260928'
out.mkdir(exist_ok=False)
logs = Path('C:/Users/JLWel/Documents/My Games/Skyrim VR/SKSE')
game = Path('C:/SteamLibrary2/steamapps/common/SkyrimVR')
sources = [logs/'OpenCompositeInput.log', logs/'OCUnleashedSKSE.log',
           game/'opencomposite.ini', game/'Data/SKSE/Plugins/AFWEngineEye.ini',
           game/'Data/SKSE/Plugins/CommunityShaders/SettingsUser.json']
records = []
for source in sources:
    target = out / source.name
    shutil.copy2(source, target)
    records.append(dict(source=str(source), file=target.name,
                        sha256=hashlib.sha256(target.read_bytes()).hexdigest()))
receipt = json.loads((tests/'artifacts/v93-peripheral-color/deployment.json').read_text(encoding='utf-8-sig'))
installed = []
for path in (game/'openvr_api.dll', game/'Data/SKSE/Plugins/OpenCompositeInput.dll'):
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    expected = receipt['sha256'] if path.name == 'openvr_api.dll' else next(x['sha256'] for x in receipt['unchanged'] if x['path'] == str(path))
    installed.append(dict(path=str(path), sha256=digest, expected=expected, matches=digest==expected))
backend = (out/'OCUnleashedSKSE.log').read_text(encoding='utf-8-sig',errors='replace')
input_log = (out/'OpenCompositeInput.log').read_text(encoding='utf-8-sig',errors='replace')
profile = report(input_log, backend)
(out/'runtime-profile.json').write_text(json.dumps(profile,indent=2)+'\n')
needles = ('AFW NativeRuntime v26:', 'ASW INIT_DIAG:', 'DLSS warp upscale callback registered',
           'AFW WorldCache V92', 'AFW RepairQueue V90', 'AFW ViewQuality V93',
           'AFW native world V75', 'AFW NativeHands v11: COMPOSITED',
           'AFW DLSS: reusing authoritative', 'DLSS: Feature created',
           'AFW EngineEye unexpected failure', 'AFW DeferredEye policy lost')
evidence = {}
for needle in needles:
    lines = [line for line in (backend+'\n'+input_log).splitlines() if needle in line]
    evidence[needle] = dict(count=len(lines), first=lines[:2], last=lines[-1:])
(out/'path-evidence.json').write_text(json.dumps(evidence,indent=2)+'\n')
(out/'manifest.json').write_text(json.dumps(dict(files=records, installed=installed,
    acceptedUserFeedback='V93 without DLSS fixed peripheral seams.',
    newUserFeedback='DLSS plus AFW returns seams and unexpected performance.',
    runtimeProfileValid=profile['validProfile'], configurationChangedByAgent=False,
    newDeployment=False),indent=2)+'\n')
print(json.dumps(dict(output=str(out), installed=installed, profile=profile),indent=2))
