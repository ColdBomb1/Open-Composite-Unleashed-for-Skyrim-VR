"""Archive V114's matching color stages and compare encoded eye pixels."""
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw

tests = Path(__file__).resolve().parent
artifact = tests / 'artifacts/v114-xr-color-capture'
receipt = json.loads((artifact/'deployment.json').read_text(encoding='utf-8-sig'))
logs = Path('C:/Users/JLWel/Documents/My Games/Skyrim VR/SKSE')
backend = (logs/'OCUnleashedSKSE.log').read_text(errors='replace')
match = re.search(r'AFW SubmittedStages V114 ARMED phase=0 firstSeq=\d+ root=(.*?) stages=', backend)
if not match:
    raise SystemExit('No V114 capture receipt')
capture = Path(match[1])
if capture.parent != Path(receipt['game'])/'AFWCaptures' or not capture.name.startswith('SubmittedStagesV114-'):
    raise SystemExit('Unexpected capture root')
now = datetime.now().astimezone()
out = Path(sys.argv[1]).resolve() if len(sys.argv) == 2 else artifact / now.strftime('run-%Y%m%d-%H%M%S')
if out.parent != artifact or not out.name.startswith('run-'):
    raise SystemExit('Unexpected archive target')
out.mkdir(exist_ok=len(sys.argv)==2)
manifest = []
def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()
def archive(source, relative, link=False):
    target = out/relative
    target.parent.mkdir(parents=True, exist_ok=True)
    if target.exists():
        if digest(target) != digest(source):
            raise SystemExit('Existing archive differs: ' + str(target))
    elif link:
        os.link(source, target)
    else:
        shutil.copy2(source, target)
    manifest.append(dict(source=str(source), path=str(relative), bytes=target.stat().st_size,
                         sha256=digest(target), hardLinked=link))
for name in ('OCUnleashedSKSE.log', 'OpenCompositeInput.log', 'CommunityShaders.log'):
    archive(logs/name, Path('logs')/name)
archive(artifact/'deployment.json', Path('deployment.json'))
for file in sorted(capture.rglob('*')):
    if file.is_file():
        archive(file, Path('raw')/capture.name/file.relative_to(capture), link=True)
installed = []
for entry in receipt['files']:
    actual = digest(Path(entry['path']))
    installed.append(dict(path=entry['path'], sha256=actual, expected=entry['deployedSha256'],
                          matches=actual == entry['deployedSha256']))
if not all(e['matches'] for e in installed):
    raise SystemExit('Installed files differ; archive retained: ' + str(out))

def load(path):
    with path.open('rb') as stream:
        magic, version, header, width, height, fmt, bpp, pitch = struct.unpack('<8s7I', stream.read(36))
        if magic.rstrip(b'\0') != b'AFWTEX1' or header != 36 or bpp != 4 or fmt not in (28,29):
            raise ValueError('Unexpected color header: ' + str(path))
        rows = np.frombuffer(stream.read(), dtype=np.uint8).reshape(height,pitch)
    return rows[:,:width*4].reshape(height,width,4)

sheet = Image.new('RGB', (3*600, 8*485), '#252525')
draw = ImageDraw.Draw(sheet)
images, comparisons = [], []
for phase_index, phase in enumerate(('before-menu','after-menu')):
    for eye_index in range(4):
        arrays = {}
        metadata = {}
        for stage_index, stage in enumerate(('before-ui','game-final','xr-copy')):
            root = capture/phase/stage
            arrays[stage] = image = load(root/f'color-{eye_index}.afw')
            metadata[stage] = meta = json.loads((root/f'color-{eye_index}.json').read_text())
            rgb = image[:,:,:3]
            images.append(dict(phase=phase, index=eye_index, **meta,
                               meanRGB=rgb.mean(axis=(0,1)).tolist(),
                               minimum=int(rgb.min()), maximum=int(rgb.max()),
                               nearWhitePixels=int(np.all(rgb >= 240,axis=2).sum()),
                               nearBlackPixels=int(np.all(rgb <= 5,axis=2).sum())))
            thumb = Image.fromarray(rgb).resize((600,448))
            x,y = stage_index*600,(phase_index*4+eye_index)*485
            sheet.paste(thumb,(x,y+37))
            draw.text((x+8,y+8), f'{phase} {stage} seq={meta["sequence"]} eye={meta["eye"]} real={meta["realEye"]}', fill='white')
        first = metadata['before-ui']
        if any(meta['sequence'] != first['sequence'] or meta['eye'] != first['eye'] or
               meta['sourceEye'] != first['sourceEye'] for meta in metadata.values()):
            raise SystemExit('Stage identities do not match')
        for a,b in (('before-ui','game-final'), ('game-final','xr-copy')):
            delta = np.abs(arrays[a].astype(np.int16)-arrays[b].astype(np.int16))
            comparisons.append(dict(phase=phase,index=eye_index,sequence=first['sequence'],eye=first['eye'],
                                    stages=[a,b],dimensionsMatch=arrays[a].shape==arrays[b].shape,
                                    differentPixels=int(np.any(delta>0,axis=2).sum()),
                                    maximumComponentDifference=int(delta.max()),meanComponentDifference=float(delta.mean())))
sheet.save(out/'color-stages-contact-sheet.jpg',quality=90)
stats = dict(images=images, comparisons=comparisons,
             allGameFinalXRCopiesByteIdentical=all(c['differentPixels']==0 for c in comparisons if c['stages'][1]=='xr-copy'),
             performanceRepresentative=False)
(out/'color-analysis.json').write_text(json.dumps(stats,indent=2))
complete = re.search(r'AFW FinishedEye V114 COMPLETE frames=(\d+) eyes=(\d+)/(\d+).*?resets=(\d+).*?postResetFrames=(\d+)',backend)
pipeline = re.search(r'AFW FinishedPipeline V114 COMPLETE frames=(\d+) eyes=(\d+)/(\d+).*?restored=1 failures=0',backend)
stopped = len(re.findall(r'AFW FinishedEye V114 STOPPED ', backend))
result = dict(version='V114', result='COMPLETE' if complete and pipeline and not stopped else 'INCOMPLETE',
              frames=int(complete[1]) if complete else 0,
              eyes=[int(complete[2]),int(complete[3])] if complete else [],
              resets=int(complete[4]) if complete else 0,
              postResetFrames=int(complete[5]) if complete else 0,
              capturedEyeFrames=len(images), matchedThreeStagePairs=len(comparisons)//2,
              stopReceipts=stopped, menuResetVerified=bool(complete and int(complete[4])==1),
              allGameFinalXRCopiesByteIdentical=stats['allGameFinalXRCopiesByteIdentical'],
              displayedQualityPassed=False, performanceRepresentative=False,
              userObservation='White flashing lasted until menu opening/closing; about one second after closing it stopped and looked normal.')
(out/'run-result.json').write_text(json.dumps(result,indent=2))
(out/'archive-manifest.json').write_text(json.dumps(dict(archivedAt=now.isoformat(),installed=installed,files=manifest),indent=2))
print(json.dumps(dict(output=str(out), result=result,
                      images=[{k:i[k] for k in ('phase','stage','index','realEye','meanRGB','nearWhitePixels')} for i in images],
                      comparisons=comparisons)))
