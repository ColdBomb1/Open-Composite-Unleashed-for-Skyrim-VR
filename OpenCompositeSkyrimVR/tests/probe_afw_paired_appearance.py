"""Offline hypothesis probe, not a runtime algorithm or quality certification.

Compare recorded current-eye reconstruction with a depth/motion-validated
previous native target-eye sample. Native current target is used ONLY to score.
"""
import json
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent/'artifacts/v316-direct-render-benchmark/runtime/captures'


def probe(folder, step=2):
    r = json.loads((folder/'capture.json').read_text())
    fs = {f['name']: f for f in r['files']}
    def plane(name):
        f = fs[name]
        formats = {28: (np.uint8, 4), 44: (np.uint32, 1), 41: (np.float32, 1),
                   34: (np.float16, 2), 62: (np.uint8, 1)}
        dtype, channels = formats[f['format']]
        a = np.memmap(folder/f['file'], dtype=dtype, mode='r', shape=(f['height'], f['width'], channels))
        if f['format'] == 44:
            return (a[:, :, 0] & 0xffffff).astype(np.float64)/0xffffff
        return a[:, :, 0] if channels == 1 else a
    current = plane('warped_world')[::step, ::step]
    depth = plane('warped_depth')[::step, ::step].astype(np.float64)
    previous = plane('history_color');olddepth = plane('history_depth')
    motion = plane('history_motion');mask = plane('history_player')
    h, w = previous.shape[:2];yy, xx = np.mgrid[0:h:step, 0:w:step]
    uv = np.stack(((xx+.5)/w, (yy+.5)/h), axis=-1)
    matrix = lambda a: np.array(a, np.float64).reshape(4, 4).T
    old = r['historyCamera'];target = r['reconstruction']['camera']['cameras'][r['targetEye']]
    shift = np.eye(4);shift[:3, 3] = np.array(old['origin'])-target['origin']
    old_to_target = matrix(target['vp']) @ shift @ np.linalg.inv(matrix(old['vp']))
    inverse = np.linalg.inv(old_to_target)
    projection = matrix(target['vp']) @ np.linalg.inv(matrix(target['view']))
    infinity = projection[2, 2]/projection[3, 2]
    clip = np.concatenate((uv*[2, -2]+[-1, 1], np.where(depth == 1, infinity, depth)[..., None], np.ones((*depth.shape, 1))), axis=-1)
    oldclip = clip @ inverse.T
    olduv = oldclip[..., :2]/oldclip[..., 3:4]*[.5, -.5]+.5
    expected = np.where(depth == 1, 1., oldclip[..., 2]/oldclip[..., 3])
    pix = olduv*[w, h]-.5;base = np.floor(pix).astype(np.int32);frac = pix-base
    border = np.ceil(min(w, h)*.02)
    valid = (oldclip[..., 3] > 0) & (current[..., 3] == 255) & np.all((olduv*[w, h] >= border+1) & (olduv*[w, h] < np.array([w, h])-border-1), axis=-1)
    shift[:3, 3] = np.array(old['origin'])-old['previousOrigin']
    camera = matrix(old['previousVP']) @ shift @ np.linalg.inv(matrix(old['vp']))
    projold = matrix(old['vp']) @ np.linalg.inv(matrix(old['view']))
    oldinfinity = projold[2, 2]/projold[3, 2]
    rgb = np.zeros((*depth.shape, 3));zsum = np.zeros(depth.shape)
    water = np.zeros(depth.shape);waterplane = plane('history_water')
    reasons = dict(start=int(valid.sum()))
    for y in range(2):
        for x in range(2):
            q = np.clip(base+[x, y], [0, 0], [w-1, h-1]);qx, qy = q[..., 0], q[..., 1]
            z = olddepth[qy, qx];color = previous[qy, qx, :3]
            oldp = np.stack(((qx+.5)/w*2-1, 1-(qy+.5)/h*2, np.where(z == 1, oldinfinity, z), np.ones(z.shape)), axis=-1)
            prevclip = oldp @ camera.T
            # Shader stores camera motion as half, matching the live resource.
            cm = (prevclip[..., :2]/prevclip[..., 3:4]*[.5, -.5]+.5-(q+.5)/[w, h]).astype(np.float16).astype(np.float32)
            residual = (motion[qy, qx].astype(np.float32)-cm)*[w, h]
            movement = cm*[w, h]
            valid &= (mask[qy, qx] == 0) & (np.abs(z-expected) <= 2.3841858e-7+.005*np.maximum(1-expected, 0))
            valid &= np.isfinite(residual).all(axis=-1) & (np.sum(residual**2, axis=-1) <= np.maximum(.25, .0025*np.sum(movement**2, axis=-1)))
            weight = (frac[..., 0] if x else 1-frac[..., 0])*(frac[..., 1] if y else 1-frac[..., 1])
            rgb += color*weight[..., None];zsum += z*weight
            water += (waterplane[qy, qx, 2] > 0)*weight
    check = np.concatenate((olduv*[2, -2]+[-1, 1], np.where(depth == 1, oldinfinity, zsum)[..., None], np.ones((*depth.shape, 1))), axis=-1) @ old_to_target.T
    error = (check[..., :2]/check[..., 3:4]*[.5, -.5]+.5-uv)*[w, h]
    valid &= np.sum(error**2, axis=-1) <= .5625
    candidate = np.where(valid[..., None], rgb, current[..., :3])
    report = dict(frame=r['frame'], realEye=r['realEye'], accepted=int(valid.sum()), total=valid.size, reasons=reasons,
                  nativeTargetScoreOnly=True, runtimeProposal=False)
    if r['nativeReferenceValid']:
        reference = plane('native_world_atlas')[:, r['targetEye']*w:(r['targetEye']+1)*w][::step, ::step, :3]
        regions = dict(all=valid, dry=valid & (water < .01) & (depth < 1), water=valid & (water > .99), sky=valid & (depth == 1),
                       foreground=valid & (water < .01) & (yy > h*.65))
        for name, region in regions.items():
            if not region.any():continue
            a = current[..., :3].astype(np.float32)-reference;b = candidate-reference
            report[name] = dict(pixels=int(region.sum()), currentMAE=float(np.abs(a[region]).mean()),
                                temporalMAE=float(np.abs(b[region]).mean()), currentLuma=float((a[region] @ [.2126, .7152, .0722]).mean()),
                                temporalLuma=float((b[region] @ [.2126, .7152, .0722]).mean()))
        for name, array in [('probe-temporal.png', candidate), ('probe-difference.png', np.clip(np.abs(candidate-reference)*8, 0, 255)),
                            ('probe-accepted.png', np.repeat(valid[..., None], 3, axis=-1)*255)]:
            Image.fromarray(array.astype(np.uint8)).resize((900, 900)).save(folder/name)
    (folder/'appearance-probe.json').write_text(json.dumps(report, indent=2)+'\n')
    return report


if __name__ == '__main__':
    print(json.dumps([probe(p.parent) for p in sorted(ROOT.glob('*/capture.json'))], indent=2))
