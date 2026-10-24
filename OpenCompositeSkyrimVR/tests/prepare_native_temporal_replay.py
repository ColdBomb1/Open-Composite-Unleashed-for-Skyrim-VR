"""Prepare exact-resolution/jitter jobs from a validated passive native capture.

The first SDK evaluation starts a fresh history. Its outputs are NOT claimed to
reproduce the capture's unknown initial SDK history. Never resize or invent data.
"""
import argparse
import hashlib
import json
from pathlib import Path
from validate_native_temporal_capture import validate, texture

def prepare(source,output):
    result=validate(source)
    lines=[]
    top=json.loads((source/'sequence_manifest.json').read_text())
    if top['provider']!='dlss':
        raise ValueError('Initial replay supports DLSS source captures only (FSR replay is a cross-provider experiment)')
    for frame,entry in enumerate(top['frames']):
        folder=source/entry['folder']
        for eye in range(2):
            p=json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
            if p['hasMask'] or p['highDynamicRange'] or p['depthInverted']:
                raise ValueError('This initial replay supports unmasked, standard-Z LDR captures only')
            if p['dlssPreset']!=0 or p['preExposure']!=1 or p['sharpness']!=0 or p['motionContainsJitter'] or p['featureFlags']!=66:
                raise ValueError('Initial replay requires captured Quality, exposure 1, sharpness 0, unjittered motion and flags 66')
            for name in ('color','output'):
                if texture(folder/f'eye-{eye}-{name}.afwtex')[1]!=28:
                    raise ValueError('Initial replay requires RGBA8_UNORM color/output')
            values=[frame,eye,*p['renderSize'],*p['outputSize'],p['nearZ'],p['farZ'],p['fovY'],
                p['deltaTimeMs'],*p['jitterPixels'],*p['motionScale'],int(p['reset']),int(p['motionContainsJitter'])]
            paths=[folder/f'eye-{eye}-{name}.afwtex' for name in ('color','depth','motion','raw_motion','output')]
            quoted=['"'+path.resolve().as_posix()+'"' for path in paths]
            lines.append(' '.join(map(str,values))+' '+' '.join(quoted))
    output.parent.mkdir(parents=True,exist_ok=True)
    output.write_text('\n'.join(lines)+'\n',encoding='utf-8')
    (output.with_suffix('.json')).write_text(json.dumps(dict(source=str(source.resolve()),
        manifestSha256=hashlib.sha256((source/'sequence_manifest.json').read_bytes()).hexdigest(),validation=result,
        initialHistory='fresh reset; original opaque initial history unavailable'),indent=2))
    print(f'Prepared {len(lines)} exact-resolution eye evaluations')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();prepare(a.source,a.output)
