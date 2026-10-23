"""Offline experiment: infer local 3-D motion from the current real eye.

Only two rendered source frames are consumed. There is no current native
partner image or temporal velocity extrapolation. This is not runtime code.
"""
import numpy as np
from scipy.spatial import cKDTree
from audit_afw_source_canvas_capture import texture


def vp(meta):
    return np.array(meta['rendererVP']).reshape(4, 4, order='F')


def origin(meta):
    return np.array(meta['rendererPosAdjust'])


def transform(a, b):
    shift = np.eye(4)
    shift[:3, 3] = origin(a) - origin(b)
    return vp(b) @ shift @ np.linalg.inv(vp(a))


def project(points, matrix):
    out = points @ matrix.T
    return out / out[:, 3:4]


def predict(item, real_dir, real_z, real_c, real_mask, hist_z, hist_c,
            hist_mask, xx, yy):
    current = item['sourceMetadata']
    history = item['historyMetadata']
    # The current real eye's previous CAMERA is available even though its
    # previous image wasn't rendered. This file is metadata only.
    import json
    previous = json.loads((real_dir.parent / f"frame-{4+item['sourceEye']}" / 'metadata.json').read_text())
    assert previous['frame'] == history['frame'] == current['frame']-1
    assert previous['eye'] == current['eye'] != history['eye']
    motion = texture(real_dir / 'motion.afw', (34,)).astype('f4')
    h, w = real_z.shape
    gy, gx = np.where(real_mask & np.isfinite(real_z) & (real_z < 1))
    stride = (gx % 4 == 0) & (gy % 4 == 0)
    gx, gy = gx[stride], gy[stride]
    uv = np.column_stack(((gx+.5)/w, (gy+.5)/h))
    current_clip = np.column_stack((uv[:,0]*2-1, 1-uv[:,1]*2,
                                    real_z[gy,gx], np.ones(len(gx))))
    previous_ray = project(current_clip, transform(current, previous))
    backward_uv = uv + motion[gy,gx]
    previous_ray[:,:2] = backward_uv*[2,-2]+[-1,1]
    valid = np.isfinite(backward_uv).all(1) & (backward_uv>=.02).all(1) & (backward_uv<.98).all(1)
    for step in range(4):
        hc = project(previous_ray, transform(previous, history))
        hu = hc[:,:2]*[.5,-.5]+.5
        valid &= np.isfinite(hc).all(1) & (hu>=.02).all(1) & (hu<.98).all(1)
        hx = np.clip((hu[:,0]*w).astype('i8'),0,w-1)
        hy = np.clip((hu[:,1]*h).astype('i8'),0,h-1)
        hc[:,:2] = np.column_stack(((hx+.5)/w*2-1,1-(hy+.5)/h*2))
        hc[:,2] = hist_z[hy,hx]
        valid &= hist_mask[hy,hx] & np.isfinite(hc[:,2]) & (hc[:,2]<1)
        restored = project(hc, transform(history, previous))
        previous_ray[:,2] = restored[:,2]
    error = (restored[:,:2]*[.5,-.5]+.5-backward_uv)*[w,h]
    valid &= np.linalg.norm(error,axis=1)<=1.5
    valid &= np.max(np.abs(real_c[gy,gx,:3].astype('i2')-hist_c[hy,hx,:3]),axis=1)<=32
    # Use the actual sampled historical pixel center, not the unmatched ray.
    before = project(hc, np.linalg.inv(vp(history)))[:,:3]
    now = project(current_clip, np.linalg.inv(vp(current)))[:,:3]
    now += origin(current)-origin(history)
    before, now = before[valid], now[valid]
    history_uv = np.column_stack(((xx+.5)/w,(yy+.5)/h))
    history_clip = np.column_stack((history_uv[:,0]*2-1,1-history_uv[:,1]*2,
                                   hist_z[yy,xx],np.ones(len(xx))))
    history_position = project(history_clip,np.linalg.inv(vp(history)))
    future = history_position.copy()
    support = np.zeros(len(xx),dtype=bool)
    fit_error = np.full(len(xx),np.inf)
    if len(before)<32:
        return future, support, dict(correspondences=len(before))
    tree = cKDTree(before)
    # Local rigid fits permit different motion for hand, fingers and weapon.
    # The radius and residual use game units; they are experimental, explicit
    # limits, not thresholds selected from native-target error.
    for begin in range(0,len(xx),4096):
        end=min(begin+4096,len(xx))
        query = history_position[begin:end,:3]
        distances, ix = tree.query(query,k=32,workers=1)
        a,b = before[ix],now[ix]
        weights = np.exp(-np.square(distances/.5))
        weights[distances>1.5]=0
        weights /= np.maximum(weights.sum(1,keepdims=True),1e-12)
        ac=(a*weights[:,:,None]).sum(1);bc=(b*weights[:,:,None]).sum(1)
        az,bz=a-ac[:,None,:],b-bc[:,None,:]
        u,s,vt=np.linalg.svd(np.einsum('bki,bkj,bk->bij',az,bz,weights))
        sign=np.ones((len(query),3));sign[:,2]=np.linalg.det(u @ vt)
        rot=(u*sign[:,None,:]) @ vt
        fitted=np.einsum('bki,bij->bkj',az,rot)+bc[:,None,:]
        residual=np.sqrt((np.square(fitted-b).sum(2)*weights).sum(1))
        future[begin:end,:3]=np.einsum('bi,bij->bj',query-ac,rot)+bc
        support[begin:end]=(distances[:,7]<1.0)&(s[:,1]>1e-5)&(residual<.08)
        fit_error[begin:end]=residual
    return future,support,dict(correspondences=len(before),supported=int(support.sum()),
        fitResidualPercentiles=np.percentile(fit_error[support],[50,95,100]).tolist() if support.any() else [])
