"""Read-only validation of passive DLSS/FSR stereo captures (not AFW captures)."""
import json
import math
from pathlib import Path
import struct
import sys

FORMATS={10:8,28:4,29:4,34:4,41:4,61:1}

def require(condition,message):
    if not condition: raise ValueError(message)

def texture(path):
    with path.open('rb') as f: raw=f.read(36)
    require(len(raw)==36,f'{path}: short header')
    magic,version,size,w,h,fmt,bpp,pitch=struct.unpack('<8s7I',raw)
    require((magic,version,size)==(b'AFWTEX1\0',1,36),f'{path}: bad header')
    require(w>0 and h>0 and fmt in FORMATS and FORMATS[fmt]==bpp,f'{path}: bad format')
    require(pitch==w*bpp and path.stat().st_size==36+pitch*h,f'{path}: truncated payload')
    return [w,h],fmt

def validate(root):
    root=Path(root).resolve()
    top=json.loads((root/'sequence_manifest.json').read_text())
    require(top.get('type')=='ocu-native-temporal' and top.get('formatVersion')==1,'wrong capture type/version')
    require(top.get('complete') is True and not top.get('error'),'capture incomplete')
    require(top.get('afwEnabled') is False and top.get('initialOpaqueHistoryCaptured') is False,'unsupported history claims')
    require(top['provider'] in ('dlss','fsr'),'unknown provider')
    frames=top['frames'];require(8<=len(frames)<=64 and len(frames)==top['plannedFrames'],'truncated burst')
    previous=None;dimensions=None;resets=0
    for index,frame in enumerate(frames):
        folder=(root/frame['folder']).resolve()
        require(folder.parent==root and folder.name==f'frame-{index:03}','invalid frame path/order')
        gen=frame['generation']
        require(previous is None or gen==previous+1,'nonconsecutive generation')
        previous=gen;require(frame['eyeBits']==3,'missing stereo eye')
        for eye in range(2):
            m=json.loads((folder/f'eye-{eye}.json').read_text())
            require(m['generation']==gen and m['eye']==eye,'eye/frame mismatch')
            p=m['dispatch'];size=p['renderSize'];output=p['outputSize']
            if dimensions is None: dimensions=[size,output]
            require([size,output]==dimensions,'resolution changed during burst')
            for key,count in [('jitterPixels',2),('motionScale',2),('view',16),('currentVP',16),('previousVP',16),('currentOrigin',3),('previousOrigin',3)]:
                values=p[key]
                require(len(values)==count and all(isinstance(v,(int,float)) and math.isfinite(v) for v in values),f'bad {key}')
            require(0<p['nearZ']<p['farZ'] and 0<p['fovY']<math.pi,'invalid camera')
            require(0<p['deltaTimeMs']<1000 and p['preExposure']>0,'invalid timing/exposure')
            require(type(p['reset']) is bool and type(p['motionContainsJitter']) is bool,'invalid dispatch flags')
            resets+=int(p['reset'])
            for name,allowed in [('color',(10,28,29)),('depth',(41,)),('motion',(34,)),('raw_motion',(34,)),('output',(10,28,29))]:
                actual,fmt=texture(folder/f'eye-{eye}-{name}.afwtex')
                require(actual==(output if name=='output' else size) and fmt in allowed,f'{name} dimensions/format')
            mask=folder/f'eye-{eye}-mask.afwtex'
            require(mask.exists()==p['hasMask'],'mask presence mismatch')
            if mask.exists():
                actual,fmt=texture(mask);require(actual==size and fmt==61,'mask dimensions/format')
    return dict(provider=top['provider'],stereoFrames=len(frames),eyeEvaluations=2*len(frames),
        renderSize=dimensions[0],outputSize=dimensions[1],historyResets=resets,
        note='Complete payloads and structural contracts verified; not a perceptual score or opaque-history reconstruction.')

if __name__=='__main__':
    try: print(json.dumps(validate(sys.argv[1]),indent=2))
    except (OSError,ValueError,KeyError,IndexError,TypeError,struct.error) as exc:
        print(f'INVALID CAPTURE: {exc}',file=sys.stderr);sys.exit(1)
