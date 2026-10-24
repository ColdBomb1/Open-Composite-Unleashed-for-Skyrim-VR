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

def validate(root,allow_roi=False):
    root=Path(root).resolve()
    top=json.loads((root/'sequence_manifest.json').read_text())
    roi=top.get('type')=='ocu-native-temporal-roi'
    require((top.get('type')=='ocu-native-temporal' or (roi and allow_roi)) and top.get('formatVersion')==1,
            'wrong capture type/version (ROI requires explicit --allow-roi and cannot be used for full-frame SDK replay)')
    if roi: require(top.get('fullFrameReplaySupported') is False,'ROI must prohibit full-frame replay')
    require(top.get('complete') is True and not top.get('error'),'capture incomplete')
    require(top.get('afwEnabled') is False and top.get('initialOpaqueHistoryCaptured') is False,'unsupported history claims')
    require(top['provider'] in ('dlss','fsr'),'unknown provider')
    frames=top['frames'];require(8<=len(frames)<=64 and len(frames)==top['plannedFrames'],'truncated burst')
    previous=None;dimensions=None;resets=0;regions={}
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
            output_motion=p.get('motionAtOutputResolution',False)
            require(type(output_motion) is bool,'invalid motion resolution mode')
            require(p.get('motionSize',size)==(output if output_motion else size),'motionSize disagrees with mode')
            if top['provider']=='dlss':
                require(bool(p['featureFlags'] & 2) != output_motion,'DLSS motion resolution flag disagrees with metadata')
            else:require(not output_motion,'Output motion experiment is DLSS-only')
            input_payload=size;output_payload=output
            if roi:
                r=p['captureRegions']['input'];o=p['captureRegions']['output']
                for region,full in [(r,size),(o,output)]:
                    require(len(region)==4 and all(type(v) is int and v>=0 for v in region),'bad crop coordinates')
                    x,y,w,h=region
                    require(w>0 and h>0 and x+w<=full[0] and y+h<=full[1],'crop outside full eye')
                x,y,w,h=r;rw,rh=size;ow,oh=output
                left=x*ow//rw;top_y=y*oh//rh
                expected=[left,top_y,((x+w)*ow+rw-1)//rw-left,((y+h)*oh+rh-1)//rh-top_y]
                require(o==expected,'output crop mapping differs from input region')
                if eye not in regions:regions[eye]=[r,o]
                require(regions[eye]==[r,o],'crop changed during sequence')
                input_payload=r[2:];output_payload=o[2:]
            else:require('captureRegions' not in p,'full-frame capture unexpectedly contains ROI metadata')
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
                expected_payload=output_payload if name=='output' or (name=='motion' and output_motion) else input_payload
                require(actual==expected_payload and fmt in allowed,f'{name} dimensions/format')
            mask=folder/f'eye-{eye}-mask.afwtex'
            require(mask.exists()==p['hasMask'],'mask presence mismatch')
            if mask.exists():
                actual,fmt=texture(mask);require(actual==input_payload and fmt==61,'mask dimensions/format')
    return dict(provider=top['provider'],stereoFrames=len(frames),eyeEvaluations=2*len(frames),
        renderSize=dimensions[0],outputSize=dimensions[1],historyResets=resets,regionCapture=roi,captureRegions=regions,
        note='Complete payloads and structural contracts verified; not a perceptual score or opaque-history reconstruction.')

if __name__=='__main__':
    import argparse
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source');parser.add_argument('--allow-roi',action='store_true')
    args=parser.parse_args()
    try: print(json.dumps(validate(args.source,allow_roi=args.allow_roi),indent=2))
    except (OSError,ValueError,KeyError,IndexError,TypeError,struct.error) as exc:
        print(f'INVALID CAPTURE: {exc}',file=sys.stderr);sys.exit(1)
