"""Inspect v9 recording contracts without altering the capture or runtime.
Only one sampled frame at a time; no ImageMagick or threaded image processing.
Usage: python -B afw_temporal_contract_audit.py <capture> <output-directory>
"""
import json
from pathlib import Path
import sys
import numpy as np
from PIL import Image
from afw_validate_temporal_capture import validate, header

DTYPES = {10: ('<f2', 4), 28: ('u1', 4), 29: ('u1', 4), 34: ('<f2', 2),
          41: ('<f4', 1), 42: ('<u4', 1), 61: ('u1', 1), 62: ('u1', 1)}

def texture(folder, name):
    path = folder / (name + '.afwtex')
    w, h, fmt = header(path)
    dtype, channels = DTYPES[fmt]
    return np.memmap(path, dtype=dtype, mode='r', offset=36, shape=(h,w,channels))

def stats(a):
    a = np.asarray(a).reshape(-1)
    finite = a[np.isfinite(a)]
    return dict(samples=int(a.size), nonfinite=int(a.size-finite.size),
                quantiles=np.percentile(finite, [0, 1, 50, 99, 100]).tolist()) if finite.size else dict(samples=int(a.size))

def mask_scene_coverage(folder):
    """Full-resolution semantic check, with bounded temporary row blocks."""
    mask = texture(folder, 'native_target_first_person_mask')[..., 0]
    depth = texture(folder, 'native_target_depth')[..., 0]
    if mask.shape != depth.shape:
        raise ValueError('Native mask/depth dimensions differ')
    mismatches = occupied = 0
    for row in range(0, mask.shape[0], 128):
        body = mask[row:row+128] != 0
        scene = depth[row:row+128] < .999999
        mismatches += int(np.count_nonzero(body != scene))
        occupied += int(np.count_nonzero(body))
    return dict(pixels=int(mask.size), maskPixels=occupied,
                sceneCoverageMismatches=mismatches,
                matchesSceneCoverageExactly=mismatches == 0)

def projection(camera):
    # Renderer matrices are stored in row-vector layout. Reject non-perspective
    # projections rather than guessing near/far from arbitrary matrix elements.
    view = np.array(camera['view'], dtype=np.float64).reshape(4,4)
    vp = np.array(camera['currentVP'], dtype=np.float64).reshape(4,4)
    p = np.linalg.solve(view, vp)
    if abs(p[2,3]-1)>1e-5 or abs(p[3,3])>1e-5:
        raise ValueError('Unsupported renderer projection')
    allowed = np.zeros((4,4), bool)
    for i,j in ((0,0),(1,1),(2,0),(2,1),(2,2),(2,3),(3,2)): allowed[i,j]=True
    if np.max(np.abs(p[~allowed]))>1e-5: raise ValueError('Unexpected projection coupling')
    a, b = p[2,2], p[3,2]
    return dict(matrix=p.tolist(), near=float(-b/a), far=float(-b/(a-1)),
                depthDirection='standard' if a>1 and b<0 else 'unclassified')

def camera_field_error(folder, prefix, camera, step=8):
    depth = texture(folder, prefix+'_depth')[::step,::step,0].astype(np.float64)
    observed = texture(folder, prefix+'_camera_motion_vectors')[::step,::step].astype(np.float64)
    h,w,_ = texture(folder, prefix+'_depth').shape
    yy,xx=np.mgrid[0:h:step,0:w:step]
    uv=np.stack(((xx+.5)/w,(yy+.5)/h),-1)
    clip=np.concatenate((np.stack((uv[...,0]*2-1,1-uv[...,1]*2),-1),
                         depth[...,None],np.ones(depth.shape+(1,))),-1)
    # HLSL column_major from the same contiguous 16 recorded floats.
    mapped=clip@np.array(camera['cameraClipToClip']).reshape(4,4)
    pred=np.stack((mapped[...,0]/mapped[...,3]*.5+.5,
                   .5-mapped[...,1]/mapped[...,3]*.5),-1)-uv
    pred[depth<.0001]=0
    return stats(np.linalg.norm((pred-observed)*[w,h],axis=-1))

def inspect(root, out):
    result=dict(structure=validate(root), samplingStride=8, frames=[])
    times=[]
    for entry in json.loads((root/'sequence_manifest.json').read_text())['frames']:
        folder=root/entry['folder']
        m=json.loads((folder/'manifest.json').read_text())
        eye=m['outputEye']; source,target,other=m['rendererCameras']
        delta=np.array(target['actorPosition'])-source['actorPosition']
        delta_xy=float(np.linalg.norm(delta[:2]))
        injected_xy=float(np.linalg.norm(target['originDelta'][:2]))
        wc=np.fromfile(folder/'warp_constants.bin',dtype='<f4')
        dt=(m['nativeTargetDisplayTime']-m['sourceDisplayTime'])/1e6
        times.append(m['nativeTargetDisplayTime'])
        native=texture(folder,'native_target_color')[::8,::8,:3].astype(np.float32)
        warp=texture(folder,'warped_output')[::8,::8,:3].astype(np.float32)
        own=texture(folder,'stereo_ownership')[::8,::8,0]
        depth=texture(folder,'native_target_depth')[::8,::8,0]
        wd=texture(folder,'warped_output_depth')[::8,::8,0]
        fp=texture(folder,'native_target_first_person_mask')[::8,::8,0]!=0
        item=dict(frame=entry['folder'], phase=m['phase'], eye=eye, frameDtMs=dt,
                  actorDelta=delta.tolist(), actorDeltaXY=delta_xy,
                  injectedOrigin=target['originDelta'], bodyMotionActive=m['bodyMotionActive'],
                  locomotionDelta=m['locomotionDeltaGameUnits'],
                  droppedHorizontalTranslation=delta_xy>=15 and injected_xy==0,
                  projection=projection(target), warpNearFar=wc[18:20].tolist(),
                  cameraFieldErrorPixels=camera_field_error(folder,'native_target',target),
                  sampledColorMAE=float(np.abs(native-warp).mean()),
                  sampledNativeDepth=stats(depth), sampledWarpDepthError=stats(np.abs(wd-depth)),
                  nativeBodyFraction=float(fp.mean()),
                  fullResolutionMaskCheck=mask_scene_coverage(folder),
                  bodyMaskAgreesWithAnySceneDepthFraction=float((fp == (depth < .999999)).mean()),
                  bodyMaskUpperHalfFraction=float(fp[:fp.shape[0]//2].mean()),
                  currentWorldWinnerFraction=float(((own&2)!=0).mean()),
                  currentBodyWinnerFraction=float(((own&8)!=0).mean()), upscaler=[])
        # All previews preserve pixel values; these are decoded recorded images,
        # not generated content or improved output.
        if entry['folder'] in ('frame-000','frame-004','frame-006'):
            mask=texture(folder,'native_target_first_person_mask')[...,0]
            Image.fromarray((np.asarray(mask)!=0).astype(np.uint8)*255).save(
                out/(entry['folder']+'-native-body-mask.png'),compress_level=1)
            for name in ('native_target_color','warped_output',f'upscale_eye{eye}_output'):
                a=texture(folder,name)
                if a.dtype != np.uint8: raise ValueError('Preview needs explicit HDR conversion')
                Image.fromarray(np.asarray(a[...,:3])).save(out/(entry['folder']+'-'+name+'.png'),compress_level=1)
        for e,up in enumerate(m['upscalerDispatches']):
            prefix=f'upscale_eye{e}_'
            input_depth=texture(folder,prefix+'depth')[::8,::8,0]
            expected_depth=wd if e==eye else texture(folder,'current_other_eye_depth')[::8,::8,0]
            input_color=texture(folder,prefix+'color')[::8,::8,:3]
            expected_color=warp if e==eye else texture(folder,'current_other_eye_color')[::8,::8,:3]
            item['upscaler'].append(dict(eye=e,warped=e==eye,flags=up['featureFlags'],
                reset=up['reset'],deltaTimeMs=up['deltaTimeMs'],jitter=up['jitterPixels'],
                matchesSourceJitter=up['jitterPixels']==m['sourceJitterPixels'],
                matchesTargetJitter=up['jitterPixels']==m['nativeTargetJitterPixels'],
                depthStats=stats(input_depth),
                depthMatchesExpectedSamples=bool(np.array_equal(input_depth,expected_depth)),
                colorMatchesExpectedSamples=bool(np.array_equal(input_color,expected_color))))
        result['frames'].append(item)
    result['totalIntervalMs']=(times[-1]-times[0])/1e6
    result['frameIntervalMs']=stats(np.diff(np.array(times,dtype=np.int64))/1e6)
    result['horizontalTranslationDroppedFrames']=[f['frame'] for f in result['frames'] if f['droppedHorizontalTranslation']]
    result['limitations']=[
        'Recording materially slows gameplay. Do not optimize normal-rate quality using aggregate errors from this stress case.',
        'Native target is withheld from reconstruction. Camera fields are implementation outputs, not independent ground-truth motion.',
        'Except for the explicitly full-resolution mask check, texture comparisons use samples, not all pixels.',
        'Opaque initial DLSS history unavailable; recorded outputs cannot be exactly re-evaluated from this burst alone.']
    (out/'contract-audit.json').write_text(json.dumps(result,indent=2))
    print(json.dumps({k:v for k,v in result.items() if k!='frames'},indent=2))

if __name__=='__main__':
    root=Path(sys.argv[1]).resolve(); out=Path(sys.argv[2]).resolve()
    if out==root or root in out.parents: raise ValueError('Keep derived artifacts outside original capture')
    out.mkdir(parents=True,exist_ok=True)
    inspect(root,out)
