"""CPU audit of captured native ISWaterBlend inputs, independent of AFW warp.

Replays the native or two-frame history equation inside the captured footprint.
It does not synthesize missing history outside the crop or fit to output color.
GPU instruction precision and HDR packing can introduce small rounding errors.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from analyze_afw_source_evidence import read_plane


def uploaded(record,slot,offset,count):
    entry=next(x for x in record['pixelConstants'] if x['slot']==slot)
    if not entry['observed']:raise ValueError(f'Unobserved constant buffer {slot}')
    start=entry['firstConstant']*16+offset
    return np.frombuffer(bytes(entry['bytes'][start:start+count*4]),'<f4').copy()


def log_to_linear(color):
    return np.exp2((color-np.float32(444/1023))*14)*np.float32(.18)


def sample_crop(image,uv,info,linear):
    pixel=uv*np.array([info['sourceWidth'],info['sourceHeight']])-np.array([info['x'],info['y']])-.5
    base=np.floor(pixel).astype(int);f=pixel-base;h,w=image.shape[:2]
    if not linear:
        q=np.floor(pixel+.5).astype(int);valid=np.all((q>=0)&(q<[w,h]),-1)
        q=np.clip(q,[0,0],[w-1,h-1]);return image[q[...,1],q[...,0]],valid
    valid=np.all((base>=0)&(base+1<[w,h]),-1);out=np.zeros((*uv.shape[:-1],4),np.float32)
    for dy in (0,1):
        for dx in (0,1):
            q=np.clip(base+[dx,dy],[0,0],[w-1,h-1]);weight=(f[...,0] if dx else 1-f[...,0])*(f[...,1] if dy else 1-f[...,1])
            out+=image[q[...,1],q[...,0]]*weight[...,None]
    return out,valid


def evaluate(folder,record):
    fs={f['name']:f for f in record['files']};p={n:read_plane(folder,f) for n,f in fs.items()}
    if record.get('layout')!='offcenter_water':raise ValueError('Full surface/opaque depth capture required')
    get=lambda name:p[name+'-0'];info=fs['water-current-0'];h,w=info['height'],info['width'];eye=record['eye']
    dimensions=np.array([info['sourceWidth']/2,info['sourceHeight']],np.float32)
    yy,xx=np.mgrid[:h,:w];atlas=(np.stack([xx+info['x']+.5,yy+info['y']+.5],-1)/[info['sourceWidth'],info['sourceHeight']]).astype(np.float32)
    uv=atlas*np.array([2,1],np.float32)-[eye,0];motion=get('motion')[...,:2]
    # Both native helpers use unscaled UVs in this full-resolution path.
    dr=uploaded(record,12,1360,8)
    if dr.size!=8 or not np.allclose(dr,1,atol=1e-6,rtol=0):raise ValueError('Dynamic resolution replay unsupported')
    history_uv=uv+motion;allowed=np.ones((h,w),bool);override=record.get('historyOverride')
    if override:
        z=get('surface-depth')[...,0]
        clip=np.concatenate([uv*[2,-2]+[-1,1],z[...,None],np.ones((h,w,1))],-1).astype(np.float32)
        old=clip@np.array(override['currentToHistory'],np.float32).reshape(4,4).T
        prev=clip@np.array(override['currentToNativePrevious'],np.float32).reshape(4,4).T
        with np.errstate(invalid='ignore',divide='ignore'):
            history_uv=old[...,:2]/old[...,3:]*[.5,-.5]+.5
            previous_uv=prev[...,:2]/prev[...,3:]*[.5,-.5]+.5
        residual=(previous_uv-uv-motion)*dimensions;camera=(previous_uv-uv)*dimensions
        allowed=(override['age']==2)&np.isfinite(old).all(-1)&np.isfinite(prev).all(-1)&(old[...,3]>0)&(prev[...,3]>0)&(z>0)&(z<1)
        allowed&=np.sum(residual**2,-1)<=np.maximum(1,.0025*np.sum(camera**2,-1))
        margin=.5/dimensions;allowed&=np.all((history_uv>=margin)&(history_uv<=1-margin),-1)
    sampled_uv=(history_uv+[eye,0])*[.5,1]
    sampler=next(s for s in record['samplers'] if s['slot']==1)
    if not sampler['bound'] or sampler['filter'] not in (0,0x14,0x15):raise ValueError('Unsupported history sampler')
    old,supported=sample_crop(get('history-input'),np.nan_to_num(sampled_uv),fs['history-input-0'],sampler['filter']!=0)
    # Rejected history is known zero even when the lookup leaves the crop.
    supported|=~allowed;old=np.where(allowed[...,None],old,0)
    history_rgb=log_to_linear(old[...,:3])-log_to_linear(np.float32(0))
    near,far,menu,distance=uploaded(record,2,0,4)
    depth=get('depth')[...,0];water=get('water-mask')[...,2];current=get('water-current')[...,:3]
    factor=np.full((h,w),.95,np.float32)
    if menu==0:
        z=(-near+2*near*far/(-(depth*2-1)*(far-near)+(far+near)))/(far-near)
        factor=distance*np.clip(250*z,.1,.95)*(water*-.85+.95)
    if override:factor=factor*factor
    valid=(uv[...,1]+motion[...,1]<=1)&(old[...,3]>0)&np.isfinite(old).all(-1)&np.isfinite(history_rgb).all(-1)
    factor=np.where(valid,factor*old[...,3],0)
    history_rgb/=np.maximum(old[...,3:],1e-6)
    predicted=current+(history_rgb-current)*factor[...,None]
    mask=supported&(water>=1e-4)&np.isfinite(predicted).all(-1)
    actual=get('water-blended')[...,:3]
    error=np.abs(actual-predicted);relative=error/np.maximum(np.abs(actual),.001)
    # R/G have six mantissa bits, B five: permit one HDR storage ULP.
    ulp=np.exp2(np.floor(np.log2(np.maximum(np.abs(actual),2**-14))))/[64,64,32]
    quantized=np.all(error<=ulp+2e-6,-1)
    result=dict(frame=record['frame'],eye=eye,phase=record['phase'],pixels=int(mask.sum()),
        historyFootprintSupported=int(supported.sum()),historyAcceptedPixels=int((mask&(factor>0)).sum()),
        meanAbsoluteHDR=float(error[mask].mean()) if mask.any() else None,
        relativeP99=float(np.percentile(relative[mask],99)) if mask.any() else None,
        withinOneOutputULPFraction=float(quantized[mask].mean()) if mask.any() else None)
    return result


def main(root):
    rows=[]
    for path in sorted(root.glob('*/capture.json'),key=lambda p:int(p.parent.name.split('-')[1])):
        r=json.loads(path.read_text());rows.append(evaluate(path.parent,r))
    result=dict(frames=rows,scope='Native water blend only; inputs drive prediction, captured output is scoring only.',
        limitation='CPU floating-point replay; crop-external samples excluded. No whole-frame or game performance claim.')
    (root/'native-blend-replay.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,indent=2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('folder',type=Path);args=p.parse_args();main(args.folder)
