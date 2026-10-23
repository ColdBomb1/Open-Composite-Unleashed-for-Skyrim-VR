"""Offline audit: recover a camera projection from recorded camera MVs + depth.

This does NOT use native-target data. Fit on one deterministic grid, evaluate
on a disjoint grid. It diagnoses whether the retained camera field contains
enough information to recover the otherwise unrecorded locomotion transform.
It is not a proposed runtime replacement for saving the actual renderer matrix.
"""
import json
import sys
from pathlib import Path
import numpy as np
from afw_quality_metrics import load


def fit_capture(capture):
    c = np.fromfile(capture / 'warp_constants.bin', dtype='<f4').astype(np.float64)
    if len(c) not in (124, 128):
        raise ValueError('Camera audit requires 496 or 512-byte stereo capture constants')
    depth = load(capture / 'current_other_eye_depth.afwtex')[..., 0]
    mv = load(capture / 'current_other_eye_camera_motion_vectors.afwtex').astype(np.float32)
    h, w, _ = mv.shape
    fov = c[116:120]
    near, far = c[18:20]

    def grid(offset):
        yy, xx = np.mgrid[offset:h:19, offset:w:19]
        uv = np.stack(((xx+.5)/w, (yy+.5)/h), -1)
        raw = depth[np.minimum((uv[..., 1]*depth.shape[0]).astype(int),depth.shape[0]-1),
                    np.minimum((uv[..., 0]*depth.shape[1]).astype(int),depth.shape[1]-1)]
        field = mv[yy, xx]
        prev = uv + field
        valid = (raw>.87)&(raw<.9999)&np.isfinite(field).all(-1)&(np.abs(field)<.2).all(-1)
        uv, prev, raw = uv[valid], prev[valid], raw[valid]
        if c[121]>.5:
            uv[:,1]=1-uv[:,1];prev[:,1]=1-prev[:,1]
        d=near*far/(far-raw.astype(np.float64)*(far-near))
        xyz=np.stack(((fov[0]+uv[:,0]*(fov[1]-fov[0]))*d,
                      (fov[2]+uv[:,1]*(fov[3]-fov[2]))*d,d),-1)
        rays=np.stack((fov[0]+prev[:,0]*(fov[1]-fov[0]),
                       fov[2]+prev[:,1]*(fov[3]-fov[2])),-1)
        return xyz,rays

    xyz, target = grid(3)
    xyz_test, target_test = grid(12)
    if len(xyz) < 64 or len(xyz_test) < 64:
        raise ValueError('Insufficient valid depth/camera samples for an independent fit')
    scale=np.median(xyz[:,2])
    x=np.column_stack((xyz/scale,np.ones(len(xyz))))
    heldout=np.column_stack((xyz_test/scale,np.ones(len(xyz_test))))
    use=np.ones(len(x),bool)
    for _ in range(3):
        active=x[use];r=target[use]
        if len(active) < 64:
            raise ValueError('Too few inliers remain in the camera fit')
        a=np.zeros((len(active)*2,12))
        a[::2,:4]=active;a[1::2,4:8]=active
        a[::2,8:]=-r[:,0,None]*active;a[1::2,8:]=-r[:,1,None]*active
        _,singular,vh=np.linalg.svd(a,full_matrices=False)
        p=vh[-1].reshape(3,4)
        proj=x@p.T
        error=np.linalg.norm(proj[:,:2]/proj[:,2,None]-target,axis=1)
        cutoff=max(float(np.median(error))*5,1e-5)
        use=error<cutoff
    if np.linalg.det(p[:,:3])<0:p=-p
    size=np.linalg.svd(p[:,:3],compute_uv=False).mean()
    p/=size;p[:,3]*=scale
    u,s,vh=np.linalg.svd(p[:,:3])
    rigid=p.copy();rigid[:,:3]=u@vh
    def score(matrix):
        pred=np.column_stack((xyz_test,np.ones(len(xyz_test))))@matrix.T
        error=(pred[:,:2]/pred[:,2,None]-target_test)*np.array((w/(fov[1]-fov[0]),h/(fov[3]-fov[2])))
        e=np.linalg.norm(error,axis=1)
        return dict(median_pixels=float(np.median(e)),p95_pixels=float(np.percentile(e,95)),p99_pixels=float(np.percentile(e,99)))
    # Normalized XYZ scaling belongs only to translation, not the rotation block.
    return dict(fit_samples=int(use.sum()),heldout_samples=len(heldout),
                rotation_singular_values=s.tolist(),translation_game_depth_units=p[:,3].tolist(),
                projection_matrix=p.tolist(),rigid_matrix=rigid.tolist(),
                heldout_projective=score(p),heldout_rigid=score(rigid))


if __name__=='__main__':
    print(json.dumps(fit_capture(Path(sys.argv[1])),indent=2))
