"""Prepare exact-resolution/jitter jobs from a validated passive native capture.

The first SDK evaluation starts a fresh history. Its outputs are NOT claimed to
reproduce the capture's unknown initial SDK history. Never resize or invent data.
"""
import argparse
import hashlib
import json
from pathlib import Path
from validate_native_temporal_capture import validate, texture

def prepare(source,output,allow_legacy=False):
    result=validate(source)
    lines=[]
    top=json.loads((source/'sequence_manifest.json').read_text())
    if top['provider']!='dlss':
        raise ValueError('Initial replay supports DLSS source captures only (FSR replay is a cross-provider experiment)')
    preset=None;output_motion=None
    for frame,entry in enumerate(top['frames']):
        folder=source/entry['folder']
        for eye in range(2):
            p=json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
            mode=p.get('motionAtOutputResolution',False)
            if output_motion is None:output_motion=mode
            if output_motion!=mode:raise ValueError('Motion resolution changed during burst')
            if mode and (p['dlssModel']!=11 or p['dlssPreset']!=1):
                raise ValueError('Output-motion replay currently requires K/Balanced direct-highmv')
            if p.get('legacyDlssInputs',False) and not allow_legacy:
                raise ValueError('Legacy diagnostic uses different motion/jitter conventions; do not interpret it as corrected native inputs')
            if p['hasMask'] or p['highDynamicRange'] or p['depthInverted']:
                raise ValueError('This initial replay supports unmasked, standard-Z LDR captures only')
            if type(p['dlssPreset']) is not int or not 0<=p['dlssPreset']<=5:
                raise ValueError('Unsupported captured DLSS quality preset')
            if preset is None: preset=p['dlssPreset']
            if p['dlssPreset']!=preset:
                raise ValueError('Captured DLSS quality preset changed during burst')
            if p['preExposure']!=1 or p['sharpness']!=0 or p['motionContainsJitter'] or p['featureFlags']!=(64 if mode else 66):
                raise ValueError('Replay requires exposure 1, sharpness 0, unjittered motion and matching flags')
            for name in ('color','output'):
                if texture(folder/f'eye-{eye}-{name}.afwtex')[1]!=28:
                    raise ValueError('Initial replay requires RGBA8_UNORM color/output')
            values=[frame,eye,*p['renderSize'],*p['outputSize'],p['nearZ'],p['farZ'],p['fovY'],
                p['deltaTimeMs'],*p['jitterPixels'],*p['motionScale'],int(p['reset']),int(p['motionContainsJitter'])]
            paths=[folder/f'eye-{eye}-{name}.afwtex' for name in ('color','depth','motion','raw_motion','output')]
            quoted=['"'+path.resolve().as_posix()+'"' for path in paths]
            lines.append(' '.join(map(str,values))+' '+' '.join(quoted))
    output.parent.mkdir(parents=True,exist_ok=True)
    output.write_text(f'OCU_NATIVE_REPLAY 2 {preset}\n'+'\n'.join(lines)+'\n',encoding='utf-8')
    (output.with_suffix('.json')).write_text(json.dumps(dict(source=str(source.resolve()),
        manifestSha256=hashlib.sha256((source/'sequence_manifest.json').read_bytes()).hexdigest(),validation=result,dlssPreset=preset,
        legacyInputsExplicitlyAllowed=allow_legacy,
        requiredReplayVariant='direct-highmv' if output_motion else 'normal',
        initialHistory='fresh reset; original opaque initial history unavailable'),indent=2))
    print(f'Prepared {len(lines)} exact-resolution eye evaluations; variant={"direct-highmv" if output_motion else "normal"}')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path)
    p.add_argument('--allow-legacy-inputs',action='store_true',help='Replay captured SDK parameters as-is; does not correct legacy conventions')
    a=p.parse_args();prepare(a.source,a.output,a.allow_legacy_inputs)
