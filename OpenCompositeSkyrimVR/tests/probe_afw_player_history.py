"""Offline source-only player-history feasibility probe, not a runtime policy.

Candidate construction reads current REAL-eye and previous partner inputs only.
The native target is opened afterward for scoring. Point splats intentionally
leave holes; they do not stand in for a filtered production reconstruction.
"""
import argparse
import json
import struct
from pathlib import Path
import numpy as np
from PIL import Image
from audit_afw_source_canvas_capture import texture
from prepare_afw_source_canvas_replay import write_texture


def probe(inputs, baseline, output, depth_motion=False, current_motion=False, surface_output=False):
    output.mkdir(parents=True, exist_ok=False)
    manifest = json.loads((inputs/'manifest.json').read_text())
    rows = []
    for item in manifest['cases']:
        name = item['name']; gpu = inputs/'gpu-inputs'/name
        ps = struct.unpack('<24fII6f8I', (gpu/'source-canvas-params.bin').read_bytes())
        ph = struct.unpack('<24fII6f8I', (gpu/'source-inputs-history-params.bin').read_bytes())
        w, h = item['targetSize']; sw, sh = item['sourceSize']
        hist_z = texture(gpu/'history-depth.afw', (41,))[:,:,0]
        hist_c = texture(gpu/'history-color.afw', (28,))
        mask = texture(gpu/'history-player-mask.afw', (62,))[:,:,0] != 0
        real_z = texture(gpu/'source-depth.afw', (41,))[:,:,0]
        real_c = texture(gpu/'source-color.afw', (28,))
        # Actual current REAL source provenance, never a current target mask.
        real_mask_path = Path(item['inputs']['color']['path']).with_name('player-mask.afw')
        real_mask = texture(real_mask_path, (62,))[:,:,0] != 0
        mv = texture(gpu/'history-motion.afw', (34,)).astype('f4')
        cm = texture(baseline/name/'source-camera-motion.afw', (34,)).astype('f4')
        hist = item['historyMetadata']; prior = item['previousHistoryMetadata']; target = item['targetMetadata']
        ratio = (target['displayTime']-hist['displayTime'])/(hist['displayTime']-prior['displayTime'])
        yy, xx = np.where(mask)
        uv = np.column_stack(((xx+.5)/sw, (yy+.5)/sh))
        velocity = (mv[yy,xx]-cm[yy,xx])*ratio
        good = np.isfinite(velocity).all(1) & (np.linalg.norm(velocity*[sw,sh],axis=1) <= 64)
        good &= (xx >= ph[34]) & (xx < sw-ph[34]) & (yy >= ph[34]) & (yy < sh-ph[34])
        # A ratio above two is explicitly untrusted in this first probe.
        if not current_motion:
            good &= ratio <= 2
        z = hist_z[yy,xx]
        prior_motion_supported = None
        fit = None
        if current_motion:
            from afw_player_motion_correspondence import predict, vp, origin
            future, supported, fit = predict(item, real_mask_path.parent, real_z, real_c, real_mask,
                                             hist_z, hist_c, mask, xx, yy)
            # Actual current-to-previous motion replaces temporal extrapolation.
            good = supported & (xx >= ph[34]) & (xx < sw-ph[34]) & (yy >= ph[34]) & (yy < sh-ph[34])
            future[:,:3] += origin(hist)-origin(target)
            clip = future @ vp(target).T
            x,y,tw,th = target['crop'];crop = np.eye(4)
            crop[0,0]=sw/tw;crop[1,1]=sh/th;crop[0,3]=(sw-2*x-tw)/tw;crop[1,3]=(2*y+th-sh)/th
            clip = clip @ crop.T
        elif depth_motion:
            # K-2's opposite REAL eye, not its absent target eye. Only camera
            # constants are read from previousHistoryMetadata for that target.
            old_real_dir = Path(item['inputs']['color']['path']).parent.parent/f"frame-{2+item['sourceEye']}"
            old_real_meta = json.loads((old_real_dir/'metadata.json').read_text())
            assert old_real_meta['eye'] == item['sourceEye'] and old_real_meta['frame'] == prior['frame']
            old_depth = texture(old_real_dir/'depth.afw',(41,))[:,:,0]
            old_mask = texture(old_real_dir/'player-mask.afw',(62,))[:,:,0] != 0
            old_color = texture(old_real_dir/'world.afw',(28,))
            vp = lambda m: np.array(m['rendererVP']).reshape(4,4,order='F')
            origin = lambda m: np.array(m['rendererPosAdjust'])
            def transform(a,b):
                shift = np.eye(4);shift[:3,3] = origin(a)-origin(b)
                return vp(b) @ shift @ np.linalg.inv(vp(a))
            hclip = np.column_stack((uv[:,0]*2-1,1-uv[:,1]*2,z,np.ones(len(z))))
            older_ray = hclip @ transform(hist,prior).T
            older_ray /= older_ray[:,3:4]
            backward_uv = uv+mv[yy,xx]
            older_ray[:,:2] = backward_uv*[2,-2]+[-1,1]
            old_ok = (backward_uv>=.02).all(1)&(backward_uv<.98).all(1)
            to_real,from_real = transform(prior,old_real_meta),transform(old_real_meta,prior)
            for step in range(4):
                r = older_ray @ to_real.T;r /= r[:,3:4]
                lookup = r[:,:2]*[.5,-.5]+.5
                old_ok &= np.isfinite(r).all(1)&(lookup>=.02).all(1)&(lookup<.98).all(1)
                px = np.clip((lookup[:,0]*sw).astype('i8'),0,sw-1)
                py = np.clip((lookup[:,1]*sh).astype('i8'),0,sh-1)
                # Keep pixel-center geometry; don't assign an arbitrary sample's
                # depth to a different ray and then claim exact correspondence.
                r[:,:2] = np.column_stack(((px+.5)/sw*2-1,1-(py+.5)/sh*2))
                r[:,2] = old_depth[py,px]
                old_ok &= old_mask[py,px]&np.isfinite(r[:,2])&(r[:,2]<1)
                restored = r @ from_real.T;restored /= restored[:,3:4]
                older_ray[:,2] = restored[:,2]
            error = (restored[:,:2]*[.5,-.5]+.5-backward_uv)*[sw,sh]
            old_ok &= np.linalg.norm(error,axis=1)<=1.5
            old_ok &= np.max(np.abs(hist_c[yy,xx,:3].astype('i2')-old_color[py,px,:3]),axis=1)<=32
            hist_position = hclip @ np.linalg.inv(vp(hist)).T;hist_position/=hist_position[:,3:4]
            prior_position = older_ray @ np.linalg.inv(vp(prior)).T;prior_position/=prior_position[:,3:4]
            prior_position[:,:3] += origin(prior)-origin(hist)
            future = hist_position.copy();future[:,:3] += (hist_position[:,:3]-prior_position[:,:3])*ratio
            future[:,:3] += origin(hist)-origin(target)
            clip = future @ vp(target).T
            x,y,tw,th = target['crop'];crop = np.eye(4)
            crop[0,0]=sw/tw;crop[1,1]=sh/th;crop[0,3]=(sw-2*x-tw)/tw;crop[1,3]=(2*y+th-sh)/th
            clip = clip @ crop.T
            good &= old_ok;prior_motion_supported=int(old_ok.sum())
        else:
            uv -= velocity
            clip = np.column_stack((uv[:,0]*2-1, 1-uv[:,1]*2, z, np.ones(len(z)))) @ np.array(ph[:16]).reshape(4,4).T
        projected = clip[:,:3]/clip[:,3:4]
        out_uv = projected[:,:2]*[.5,-.5]+.5
        good &= (clip[:,3]>0) & (out_uv>=0).all(1) & (out_uv<1).all(1) & (projected[:,2]>=0) & (projected[:,2]<1)
        near, far = ps[26:28]
        distance = near*far/(far-projected[:,2]*(far-near))
        fov = np.array(ps[20:24])
        tangents = fov[[0,2]]+out_uv*(fov[[1,3]]-fov[[0,2]])
        real = np.column_stack((tangents*distance[:,None], -distance, np.ones(len(z)))) @ np.linalg.inv(np.array(ps[:16]).reshape(4,4)).T
        rfov = np.array(ps[16:20]); real_uv = (real[:,:2]/-real[:,2:3]-rfov[[0,2]])/(rfov[[1,3]]-rfov[[0,2]])
        expected = (far-near*far/-real[:,2])/(far-near)
        good &= np.isfinite(real_uv).all(1) & (real_uv>=.02).all(1) & (real_uv<.98).all(1) & (real[:,2]<0)
        rx = np.clip((real_uv[:,0]*sw).astype('i8'),0,sw-1); ry = np.clip((real_uv[:,1]*sh).astype('i8'),0,sh-1)
        observed = real_z[ry,rx]
        # Must be the current player's surface; an occluding wall, absent hand,
        # invalid depth, or off-canvas location is never support.
        good &= real_mask[ry,rx] & np.isfinite(observed)
        tolerance = 2*np.finfo('f4').eps + .08*np.maximum(1-expected,0)
        good &= (observed <= expected+tolerance*.125) & (observed >= expected-tolerance)
        rgb = hist_c[yy,xx,:3]
        if not current_motion:
            good &= np.max(np.abs(rgb.astype('i2')-real_c[ry,rx,:3]),axis=1) <= 32
        # A hidden face can have different lighting from the nearer visible
        # face. Current-motion fits already validate colors at their actual
        # temporal correspondences, not at this occluding surface.
        if surface_output:
            surface = np.zeros((sh,sw,4),dtype='f4')
            surface[yy[good],xx[good]] = clip[good]
            folder=output/name;folder.mkdir()
            write_texture(folder/'projected-player.afw',surface,2)
            (folder/'source-inputs-history-params.bin').write_bytes((gpu/'source-inputs-history-params.bin').read_bytes())
            import os
            for label in ('color','depth','player-mask'):
                os.link(gpu/f'history-{label}.afw',folder/f'history-{label}.afw')
        ox = np.clip((out_uv[:,0]*w).astype('i8'),0,w-1); oy = np.clip((out_uv[:,1]*h).astype('i8'),0,h-1)
        indices = np.flatnonzero(good)
        # Deterministic z-buffer point splat of qualified history.
        ordered = indices[np.argsort(projected[indices,2], kind='stable')]
        _, first = np.unique(oy[ordered]*w+ox[ordered], return_index=True)
        chosen = ordered[first]
        base_c = texture(baseline/name/'finished-color.afw',(28,))
        base_z = texture(baseline/name/'finished-depth.afw',(41,))[:,:,0]
        cx, cy = ox[chosen], oy[chosen]; cz = projected[chosen,2]
        # Overlay only a closer player surface, never replace a nearer current
        # surface or an existing coincident hand texel.
        take = (base_c[cy,cx,3]==0) | (cz < base_z[cy,cx]-(2*np.finfo('f4').eps+.15*(1-cz)))
        chosen = chosen[take]; cx,cy,cz = ox[chosen],oy[chosen],projected[chosen,2]
        # Everything above is source-only. Reference data first appears here.
        ref = inputs/'cpu-reference'/name
        target_z = texture(ref/'target-depth.afw',(41,))[:,:,0]
        target_c = texture(ref/'target-color.afw',(28,))
        target_mask = texture(ref/'target-player-mask.afw',(62,))[:,:,0] != 0
        tz = target_z[cy,cx]; tol = 2*np.finfo('f4').eps+.01*np.maximum(far/(far-near)-tz,0)
        old_bad = (base_c[cy,cx,3]==0) | (np.abs(base_z[cy,cx]-tz)>tol)
        new_bad = np.abs(cz-tz)>tol
        old_rgb = np.abs(base_c[cy,cx,:3].astype('i2')-target_c[cy,cx,:3]).mean() if len(cx) else 0
        new_rgb = np.abs(rgb[chosen].astype('i2')-target_c[cy,cx,:3]).mean() if len(cx) else 0
        row = dict(name=name, ratio=ratio, depthMotion=depth_motion, currentMotion=current_motion, localFit=fit, priorMotionSupported=prior_motion_supported, predictedSamples=int(good.sum()), replacedPixels=len(cx),
                   targetPlayerPixels=int(target_mask[cy,cx].sum()), wrongDepthBefore=int(old_bad.sum()), wrongDepthAfter=int(new_bad.sum()),
                   newlyWrongDepth=int((~old_bad & new_bad).sum()), correctedDepth=int((old_bad & ~new_bad).sum()),
                   oldRGBError=float(old_rgb), newRGBError=float(new_rgb))
        rows.append(row);print(json.dumps(row),flush=True)
        out = np.array(base_c[:,:,:3]);out[base_c[:,:,3]==0]=[255,0,255];out[cy,cx]=rgb[chosen]
        view=Image.fromarray(out);view.thumbnail((900,900));view.save(output/(name+'.png'))
        np.savez_compressed(output/(name+'.npz'),x=cx,y=cy,z=cz,rgb=rgb[chosen])
    (output/'report.json').write_text(json.dumps(dict(cases=rows,runtimeEligible=False,pointSplatDiagnostic=True,performanceRepresentative=False),indent=2)+'\n')


if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['inputs','baseline','output']:p.add_argument(name,type=Path)
    p.add_argument('--depth-motion',action='store_true')
    p.add_argument('--current-motion',action='store_true')
    p.add_argument('--surface-output',action='store_true')
    a=p.parse_args();assert not (a.depth_motion and a.current_motion)
    probe(a.inputs,a.baseline,a.output,a.depth_motion,a.current_motion,a.surface_output)
