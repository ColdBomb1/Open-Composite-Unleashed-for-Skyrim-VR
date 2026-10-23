"""Freeze a completed run and verify it against a deployed experiment receipt."""
import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import shutil

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def capture(deployment, label):
    tests=Path(__file__).resolve().parent
    receipt=json.loads((deployment/'deployment.json').read_text(encoding='utf-8-sig'))
    now=datetime.now().astimezone()
    output=tests/'artifacts'/f"{receipt['version'].lower()}-live-{label}-{now:%Y%m%d-%H%M%S}"
    output.mkdir()
    legacy_manifest=deployment/'evidence-manifest.json'
    if legacy_manifest.exists():
        evidence=json.loads(legacy_manifest.read_text())
    else:
        manifest=json.loads((deployment/'manifest.json').read_text())
        evidence=[dict(path=str(deployment/item['path']),sha256=item['sha256']) for item in manifest['files']]
    for item in evidence:
        if sha(Path(item['path']))!=item['sha256']:
            raise RuntimeError('Deployment evidence changed: '+item['path'])
    installed=[]
    for item in receipt['after']+receipt['unchanged']:
        digest=sha(Path(item['path']))
        installed.append(dict(path=item['path'],sha256=digest,expected=item['sha256'],matches=digest==item['sha256'].lower()))
    files=[]
    logroot=Path('C:/Users/JLWel/Documents/My Games/Skyrim VR/SKSE')
    settings=Path('C:/SteamLibrary2/steamapps/common/SkyrimVR/Data/SKSE/Plugins/CommunityShaders/SettingsUser.json')
    for source in [logroot/name for name in ('OpenCompositeInput.log','OCUnleashedSKSE.log','CommunityShaders.log')]+[settings]:
        target=output/source.name
        shutil.copy2(source,target)
        files.append(dict(source=str(source),file=target.name,bytes=target.stat().st_size,sha256=sha(target),sourceLastWrite=datetime.fromtimestamp(source.stat().st_mtime).astimezone().isoformat()))
    shutil.copy2(deployment/'deployment.json',output/'deployment-before.json')
    sources=output/'sources';sources.mkdir()
    for source in tests.glob('*.py'):
        shutil.copy2(source,sources/source.name)
    result=dict(captured=now.isoformat(),deployment=receipt['version'],deploymentEvidenceFilesVerified=len(evidence),installed=installed,files=files,settingsMatches=sha(settings)==receipt['settingsSha256'].lower())
    (output/'capture-manifest.json').write_text(json.dumps(result,indent=2)+'\n')
    if not all(x['matches'] for x in installed) or not result['settingsMatches']:
        raise RuntimeError('Installed files/settings differ; capture retained at '+str(output))
    print(json.dumps(dict(output=str(output),installedHashesVerified=len(installed),deploymentEvidenceFilesVerified=len(evidence),settingsMatches=True)))
    return output

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('deployment',type=Path);p.add_argument('label')
    a=p.parse_args();capture(a.deployment,a.label)
