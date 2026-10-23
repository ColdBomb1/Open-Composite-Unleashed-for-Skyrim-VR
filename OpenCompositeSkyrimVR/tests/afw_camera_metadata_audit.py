"""Audit target-eye camera correspondence using ONLY opposite-eye fit inputs.

Native target MV is a withheld oracle, never used to fit the transformation.
The fixed headset eye-extrinsic assumption is reported, not a runtime change.
"""
import json
import sys
from pathlib import Path
import numpy as np
from afw_quality_metrics import load
from afw_camera_field_fit import fit_capture


def recover_target_camera(capture):
    c=np.fromfile(capture/'warp_constants.bin',dtype='<f4').astype(np.float64)
    fit=fit_capture(capture)
    camera=np.eye(4);camera[:3]=fit['projection_matrix']
    flip=np.diag([1,1,-1,1])
    stereo=flip@c[100:116].reshape(4,4)@flip
    stereo[:3,3]/=c[28]
    target_camera=stereo@camera@np.linalg.inv(stereo)
    return c,fit,target_camera


def audit(capture, baseline, corrected):
    c,fit,target_camera=recover_target_camera(capture)
    ref=load(capture/'native_target_camera_motion_vectors.afwtex').astype(np.float32)
    base=load(baseline/'motion.afwtex').astype(np.float32)
    candidate=load(corrected/'motion.afwtex').astype(np.float32)
    own=load(baseline/'ownership.afwtex')[...,0]
    raw=load(corrected/'depth.afwtex')[...,0]
    base_depth=load(baseline/'depth.afwtex')[...,0]
    near,far=c[18:20]
    height,width,_=ref.shape
    l,r,u,d=c[20:24];pl,pr,pu,pd=c[24:28]
    # The fixed upper region is a background check, not an inferred object mask.
    # In particular, camera-only correctness is not full animated-object motion.
    regions={name:dict(baseline=[],reconstructed=[],base_depth=[],candidate_motion=[],gpu_vs_cpu=[],gpu_vs_cpu_half=[]) for name in
             ('world_interior','upper_world_y_lt_0_30')}
    for y in range(0,height,128):
        yend=min(y+128,height)
        yy,xx=np.mgrid[y:yend,:width]
        uvx=(xx+.5)/width;uvy=(yy+.5)/height
        def predict(depth):
            z=near*far/(far-depth.astype(np.float64)*(far-near))
            x=(l+(r-l)*uvx)*z;vy=(u+(d-u)*uvy)*z
            def row(i):
                m=target_camera[i];return m[0]*x+m[1]*vy+m[2]*z+m[3]
            pz=row(2)
            previous_x=(row(0)/pz-pl)/(pr-pl)
            previous_y=(row(1)/pz-pu)/(pd-pu)
            return np.stack((previous_x-uvx,previous_y-uvy),-1)
        prediction=predict(raw[y:yend])
        # These captures have canonical, non-flipped target textures. Refuse
        # to guess additional conventions for a future capture.
        if c[35]>.5 or c[37]>.5:raise ValueError('Flipped target not supported by this audit')
        delta=(prediction-ref[y:yend])*[width,height]
        base_depth_delta=(predict(base_depth[y:yend])-ref[y:yend])*[width,height]
        old_delta=(base[y:yend]-ref[y:yend])*[width,height]
        candidate_delta=(candidate[y:yend]-ref[y:yend])*[width,height]
        gpu_delta=(candidate[y:yend]-prediction)*[width,height]
        # RG16F storage is part of the runtime contract, not arithmetic error.
        gpu_half_delta=(candidate[y:yend]-prediction.astype(np.float16).astype(np.float32))*[width,height]
        valid=((own[y:yend]&2)!=0)&((own[y:yend]&8)==0)&(raw[y:yend]<.9999)
        valid&=(uvx>.02)&(uvx<.98)&(uvy>.02)&(uvy<.98)&np.isfinite(delta).all(-1)
        valid&=np.isfinite(base_depth_delta).all(-1)&np.isfinite(old_delta).all(-1)
        for name, mask in (('world_interior',valid),('upper_world_y_lt_0_30',valid&(uvy<.30))):
            regions[name]['reconstructed'].append(np.linalg.norm(delta,axis=-1)[mask])
            regions[name]['base_depth'].append(np.linalg.norm(base_depth_delta,axis=-1)[mask])
            regions[name]['baseline'].append(np.linalg.norm(old_delta,axis=-1)[mask])
            regions[name]['candidate_motion'].append(np.linalg.norm(candidate_delta,axis=-1)[mask])
            regions[name]['gpu_vs_cpu'].append(np.linalg.norm(gpu_delta,axis=-1)[mask])
            regions[name]['gpu_vs_cpu_half'].append(np.linalg.norm(gpu_half_delta,axis=-1)[mask])
    def summary(values):
        a=np.concatenate(values)
        if not len(a):return dict(count=0)
        return dict(count=len(a),mean_pixels=float(a.mean()),median_pixels=float(np.median(a)),
                    p95_pixels=float(np.percentile(a,95)),p99_pixels=float(np.percentile(a,99)))
    return dict(assumption='Current and previous headset eye extrinsics are identical',
                scope='Camera-only correspondence audit; not full object motion or a temporal-upscaler quality test',
                field_fit_heldout=fit['heldout_projective'],target_camera=target_camera.tolist(),
                regions={name:{method:summary(values) for method,values in methods.items()}
                         for name,methods in regions.items()})


if __name__=='__main__':
    if len(sys.argv)==4 and sys.argv[2]=='--export-target-camera':
        # A derived test artifact. Export before loading any native target oracle.
        c,fit,matrix=recover_target_camera(Path(sys.argv[1]))
        if c[35]>.5 or c[37]>.5:raise ValueError('Flipped target not supported')
        destination=Path(sys.argv[3])
        destination.parent.mkdir(parents=True,exist_ok=True)
        matrix.astype('<f4').tofile(destination)
        print(json.dumps(dict(path=str(destination),heldout=fit['heldout_projective']),indent=2))
    else:
        print(json.dumps(audit(*map(Path,sys.argv[1:4])),indent=2))
