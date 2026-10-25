"""Offline, past-only sky-disocclusion postprocess experiment, NOT deployed.

Uses current sky depth, previously occupied sky directions and a camera-motion
parallax gate. Protects forward-projected previous geometry. Does not clear or
access NGX history. Analytic coverage/reference data is used ONLY for scoring.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from scipy.ndimage import maximum_filter
from PIL import Image, ImageDraw
from check_temporal_image_alignment import sample
from prepare_temporal_motion_probe import load
from probe_causal_npc_recovery import regions
from probe_npc_motion_footprint import save


def matrix(m, name='currentVP'):
    return np.array(m[name]).reshape(4, 4).T


def apply(transform, u, v, z, infinite=False):
    p = np.stack([2*u-1, 1-2*v, np.broadcast_to(z, u.shape), np.ones(u.shape)])
    if infinite:
        # transform is (inverse current VP, previous VP), without origin shift.
        near = p.copy()
        near[2] = 0
        near = (transform[0]@near.reshape(4, -1)).reshape(near.shape)
        p = (transform[0]@p.reshape(4, -1)).reshape(p.shape)
        p = p*near[3]-near*p[3]
        p[3] = 0
        t = (transform[1]@p.reshape(4, -1)).reshape(p.shape)
    else:
        t = (transform@p.reshape(4, -1)).reshape(p.shape)
    good = (t[3] > 0)&np.all(np.isfinite(t), axis=0)
    w = np.where(good, t[3], 1)
    return t[0]/w*.5+.5, .5-t[1]/w*.5, good


class SkyRecovery:
    def __init__(self, region, lifetime=12, margin=4, protect=True, protection_frames=1, protection_padding=0):
        self.region = region
        self.lifetime, self.margin, self.protect = lifetime, margin, protect
        self.protection_frames = protection_frames
        self.protection_padding = protection_padding
        self.coverage_history = []
        self.previous = None

    def step(self, m, color, depth, output):
        if m['reset']:
            self.previous = None
            self.coverage_history.clear()
        rx, ry, width, height = self.region
        (ix, iy, iw, ih), (ox, oy, _, _) = regions(m)
        rw, rh = m['renderSize']; ow, oh = m['outputSize']
        jx, jy = m['rasterJitterPixels']
        Y, X = np.mgrid[ry:ry+height, rx:rx+width]
        u, v = (X+ox+.5)/ow+jx/rw, (Y+oy+.5)/oh+jy/rh
        px, py = u*rw-.5-ix, v*rh-.5-iy
        x, y = np.floor(px).astype(int), np.floor(py).astype(int)
        good = (x >= 0)&(y >= 0)&(x+1 < iw)&(y+1 < ih)
        x, y = np.clip(x, 0, iw-2), np.clip(y, 0, ih-2)
        colors = np.array([color[y+dy, x+dx, :3] for dy in [0, 1] for dx in [0, 1]])
        good &= np.all(np.array([depth[y+dy, x+dx] == 1 for dy in [0, 1] for dx in [0, 1]]), axis=0)
        # Exact rectangle of source texels consulted by the output radius-four
        # kernel, at the raster-jittered motion-texture coordinate.
        mx, my = np.floor(u*ow).astype(int), np.floor(v*oh).astype(int)
        x0 = ((2*np.clip(mx-4, 0, ow-1)+1)*rw)//(2*ow)-ix
        x1 = ((2*np.clip(mx+4, 0, ow-1)+1)*rw)//(2*ow)-ix
        y0 = ((2*np.clip(my-4, 0, oh-1)+1)*rh)//(2*oh)-iy
        y1 = ((2*np.clip(my+4, 0, oh-1)+1)*rh)//(2*oh)-iy
        good &= (x0 >= 0)&(y0 >= 0)&(x1 < iw)&(y1 < ih)
        x0, x1 = np.clip(x0, 0, iw-1), np.clip(x1, 0, iw-1)
        y0, y1 = np.clip(y0, 0, ih-1), np.clip(y1, 0, ih-1)
        integral = np.pad((depth < 1).astype('i4').cumsum(0).cumsum(1), ((1, 0), (1, 0)))
        good &= (integral[y1+1, x1+1]-integral[y0, x1+1]-integral[y1+1, x0]+integral[y0, x0]) == 0
        age = np.zeros(X.shape, dtype='u1')
        seed = np.zeros(X.shape, dtype=bool)
        protection = np.zeros(X.shape, dtype=bool)
        if self.previous is not None and not m['reset']:
            pm, pd, pa = self.previous
            (pix, piy, piw, pih), (pox, poy, _, _) = regions(pm)
            prw, prh = pm['renderSize']; pow, poh = pm['outputSize']
            pjx, pjy = pm['rasterJitterPixels']
            if (rw, rh, ow, oh) != (prw, prh, pow, poh):
                raise ValueError('Reset required for resolution changes')
            pu, pv, forward = apply((np.linalg.inv(matrix(m)), matrix(pm)), u, v, 1, True)
            ax = np.floor((pu-pjx/prw)*pow-pox-rx).astype(int)
            ay = np.floor((pv-pjy/prh)*poh-poy-ry).astype(int)
            valid = forward&(ax >= 0)&(ay >= 0)&(ax < width)&(ay < height)
            old_age = pa[np.clip(ay, 0, height-1), np.clip(ax, 0, width-1)]
            age = np.where(valid&(old_age > 0)&(old_age < self.lifetime), old_age+1, 0).astype('u1')
            shift = np.eye(4)
            shift[:3, 3] = np.array(pm['currentOrigin'])-m['currentOrigin']
            prev_to_current = matrix(m)@shift@np.linalg.inv(matrix(pm))
            bx, by = np.floor(pu*prw-.5-pix).astype(int), np.floor(pv*prh-.5-piy).astype(int)
            for dy in [0, 1]:
                for dx in [0, 1]:
                    tx, ty = bx+dx, by+dy
                    inside = forward&(tx >= 0)&(ty >= 0)&(tx < piw)&(ty < pih)
                    tx, ty = np.clip(tx, 0, piw-1), np.clip(ty, 0, pih-1)
                    tu, tv = (tx+pix+.5)/prw, (ty+piy+.5)/prh
                    zu = pd[ty, tx]
                    fu, fv, fg = apply(prev_to_current, tu, tv, zu)
                    su, sv, sg = apply((np.linalg.inv(matrix(pm)), matrix(m)), tu, tv, 1, True)
                    parallax = np.hypot((fu-su)*ow, (fv-sv)*oh)
                    seed |= inside&fg&sg&(zu > 0)&(zu < 1)&(parallax > 1)
            if self.protect:
                # Prior samples are forward projected independently of current
                # coverage; keep them even when the new raster misses a twig.
                # Padded splat prevents dropping protection just outside ROI.
                radius = int(np.ceil(max(ow/rw, oh/rh)))+self.protection_padding
                padded = np.zeros((height+2*radius, width+2*radius), dtype=bool)
                for hm, hu, hv, hz in self.coverage_history:
                    hshift = np.eye(4)
                    hshift[:3, 3] = np.array(hm['currentOrigin'])-m['currentOrigin']
                    fu, fv, valid = apply(matrix(m)@hshift@np.linalg.inv(matrix(hm)), hu, hv, hz)
                    fx = np.floor((fu-jx/rw)*ow-ox-rx).astype(int)
                    fy = np.floor((fv-jy/rh)*oh-oy-ry).astype(int)
                    valid &= (fx >= -radius)&(fy >= -radius)&(fx < width+radius)&(fy < height+radius)
                    padded[fy[valid]+radius, fx[valid]+radius] = True
                protection = maximum_filter(padded, size=2*radius+1, mode='constant')[radius:-radius, radius:-radius]
            age[seed] = 1
        # Keep the event briefly even while foreground passes through; it is
        # applied only where current AND projected-previous geometry allow.
        eligible = good&~protection&(age > 0)
        original = output[ry:ry+height, rx:rx+width, :3].astype('f4')
        low, high = colors.min(0).astype('f4')-self.margin, colors.max(0).astype('f4')+self.margin
        target = np.clip(original, low, high)
        strength = np.minimum(1., (self.lifetime+1-age.astype('f4'))/4)
        result = np.where(eligible[..., None], original+(target-original)*strength[..., None], original)
        self.previous = (m, np.array(depth), age)
        hy, hx = np.nonzero((depth > 0)&(depth < 1))
        self.coverage_history.append((m, (hx+ix+.5)/rw, (hy+iy+.5)/rh, np.array(depth[hy, hx])))
        self.coverage_history = self.coverage_history[-self.protection_frames:]
        return result, dict(age=age, seed=seed, eligible=eligible, protected=protection)


def synthetic_meta(frame, axis, static=False, camera_fraction=1):
    from probe_fast_branch_motion import W, H, OW, OH, halton, offset
    phase = int(8*(OW/W)**2+.5)
    def j(f): return np.array([halton(f%phase+1, 2), halton(f%phase+1, 3)])
    def p(f):
        n, z = 13, 350000
        v = np.zeros((4, 4))
        v[0, 0], v[1, 1] = 1, 1
        v[0, 2], v[1, 2] = 2*j(f)[0]/W, -2*j(f)[1]/H
        v[2, 2], v[2, 3], v[3, 2] = z/(z-n), -n*z/(z-n), 1
        return v.T.ravel().tolist()
    def origin(f):
        sx, sy = offset(0 if static else f, axis)*camera_fraction
        return [-sx*6000/OW, sy*6000/OH, 0]
    return dict(renderSize=[W, H], outputSize=[OW, OH], currentVP=p(frame), previousVP=p(frame-1),
        currentOrigin=origin(frame), previousOrigin=origin(frame-1), rasterJitterPixels=j(frame).tolist(),
        reset=frame == 0)


def synthetic(root, dest, protection_frames=1, camera_fraction=1, protection_padding=0):
    from probe_fast_branch_motion import W, H, OW, OH, N
    axis = json.loads((root/'provenance.json').read_text())['axis']
    dest.mkdir(parents=True, exist_ok=True)
    probe = SkyRecovery([0, 0, OW, OH], protection_frames=protection_frames, protection_padding=protection_padding)
    static = SkyRecovery([0, 0, OW, OH], protection_frames=protection_frames)
    ever = np.zeros((OH, OW), dtype=bool)
    totals, rows = {}, []
    for f in range(N):
        folder = root/f'frame-{f:03}'
        color, depth = load(folder/'color.afwtex'), load(folder/'depth.afwtex')[..., 0]
        out = load(root/f'k-sky4-crop-frame{f}-eye0.afwtex')
        # The same total surface displacement can comprise camera translation
        # plus rigid wind. Color, depth and total native MVs remain identical;
        # only their partition into camera and deformation changes. No oracle
        # coverage is passed to the recovery algorithm.
        result, masks = probe.step(synthetic_meta(f, axis, camera_fraction=camera_fraction), color, depth, out)
        # No translation => no event, even with changing input sampling/color.
        unchanged, sm = static.step(synthetic_meta(f, axis, True), color, depth, out)
        if np.any(sm['seed']) or np.any(unchanged != out[..., :3]):
            raise AssertionError('Pure jitter/static camera triggered correction')
        rgba = np.array(out); rgba[..., :3] = np.rint(np.clip(result, 0, 255)).astype('u1')
        save(dest/f'recovered-{f}.afwtex', rgba, 28)
        coverage = np.load(folder/'coverage.npy')
        ever |= coverage > 0
        if f < 24:
            continue
        truth = load(folder/'truth.afwtex')[..., 0].astype('f4')
        changed = rgba[..., 0] != out[..., 0]
        fg, bg = coverage > 0, coverage == 0
        values = dict(changedForeground=changed&fg, changedNeverCovered=changed&~ever,
                      changedTotal=changed, events=masks['seed'])
        row = dict(frame=f, **{k:int(v.sum()) for k,v in values.items()})
        for name, image in [('original', out[..., 0]), ('candidate', rgba[..., 0])]:
            error = image.astype('f4')-truth
            for metric, v in dict(foregroundMAE=np.abs(error)[fg], vacatedSkyResidue=np.maximum(-error, 0)[bg&ever],
                    neverCoveredError=np.abs(error)[~ever], changedForegroundError=np.abs(error)[changed&fg]).items():
                key = name+'_'+metric
                total, count = totals.get(key, (0., 0))
                totals[key] = total+float(v.sum()), count+v.size
        row['worsenedForeground'] = int((changed&fg&(np.abs(rgba[..., 0].astype('f4')-truth)>np.abs(out[..., 0].astype('f4')-truth))).sum())
        rows.append(row)
    summary = dict(axis=axis, protection_frames=protection_frames, protection_padding=protection_padding, camera_fraction=camera_fraction,
        metrics={k:s/n if n else None for k,(s,n) in totals.items()},
        counts={k:sum(r[k] for r in rows) for k in rows[0] if k != 'frame'}, rows=rows)
    (dest/'results.json').write_text(json.dumps(summary, indent=2))
    print(json.dumps({k:v for k,v in summary.items() if k != 'rows'}, indent=2), flush=True)


def live(root, dest, protection_frames=1):
    if root.name != 'NativeROI-20261025-101839-447177218':
        raise ValueError('Review region/trace selection for new captures')
    from trace_tree_jump_sky import POINTS
    traces = json.loads((dest.parent/'traces/sky-traces.json').read_text())
    dest.mkdir(parents=True, exist_ok=True)
    result_rows = []
    for eye, region in [(0, [700, 250, 650, 650]), (1, [800, 200, 540, 650])]:
        probe = SkyRecovery(region, protection_frames=protection_frames)
        rx, ry, width, height = region
        for f in range(64):
            folder = root/f'frame-{f:03}'
            m = json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
            color = load(folder/f'eye-{eye}-color.afwtex')
            depth = load(folder/f'eye-{eye}-depth.afwtex')[..., 0]
            out = load(folder/f'eye-{eye}-output.afwtex')
            result, masks = probe.step(m, color, depth, out)
            points = []
            for i, (_, e, _, _) in enumerate(POINTS):
                if eye != e:
                    continue
                row = traces[i]['rows'][f]
                x, y = np.array(row['outputPoint'])-[rx, ry]
                nx, ny = np.rint([x, y]).astype(int)
                points.append(dict(trace=i, before=row['outputMean'], input=row['inputMean'],
                    after=float(np.mean([sample(result[..., c], x, y) for c in range(3)])),
                    age=int(masks['age'][ny, nx]), eligible=bool(masks['eligible'][ny,nx]),
                    protected=bool(masks['protected'][ny,nx])))
            changed = np.any(np.rint(result) != out[ry:ry+height, rx:rx+width, :3], -1)
            result_rows.append(dict(frame=f, eye=eye, changed=int(changed.sum()), seed=int(masks['seed'].sum()), points=points))
            if f in [8, 12, 32]:
                montage = Image.new('RGB', (width*2, height+30), '#202020')
                draw = ImageDraw.Draw(montage)
                for col, (name, pixels) in enumerate([('Captured K', out[ry:ry+height,rx:rx+width,:3]), ('Offline sky experiment', np.rint(result).astype('u1'))]):
                    montage.paste(Image.fromarray(np.array(pixels)), (col*width, 30))
                    draw.text((col*width+5, 5), name, fill='white')
                montage.save(dest/f'frame-{f}-eye-{eye}.png')
            if f%16 == 0:
                print('Processed eye/frame', eye, f, flush=True)
    (dest/'results.json').write_text(json.dumps(result_rows, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode', choices=['synthetic', 'live'])
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    p.add_argument('--protection-frames', type=int, default=1)
    p.add_argument('--camera-fraction', type=float, default=1)
    p.add_argument('--protection-padding', type=int, default=0)
    a = p.parse_args()
    if a.protection_frames < 1:
        p.error('--protection-frames must be positive')
    if a.mode == 'synthetic':
        synthetic(a.source, a.destination, a.protection_frames, a.camera_fraction, a.protection_padding)
    else:
        if a.camera_fraction != 1:
            p.error('--camera-fraction is synthetic only')
        live(a.source, a.destination, a.protection_frames)
