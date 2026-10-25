"""Offline K/Balanced thin-geometry probe; generated data, not a Skyrim capture.

Test additional motion coverage ONLY where the tight output kernel sees sky.
Color/depth remain unchanged. Analytic motion is an explicitly labelled oracle.
Identical eyes exercise replay plumbing; this is not a stereo-quality test.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from probe_npc_motion_footprint import W, H, OW, OH, N, halton, rgba, save
from prepare_branch_motion_replay import dilate
from prepare_temporal_motion_probe import load

WIDTHS = [.4, .7, 1., 1.5, 2.5]
SPEED = .7


def geometry(x, y, frame):
    lx = x-frame*SPEED
    owner = np.zeros(np.broadcast_shapes(x.shape, y.shape), dtype='u1')
    for i, width in enumerate(WIDTHS):
        cy = 45+i*62
        # Branches have several slopes and connected supports, not isolated dots.
        fg = (lx > 100)&(lx < 510)&(np.abs(y-cy-.045*(lx-300)) < width/2)
        for anchor in [140, 220, 300, 380, 460]:
            dx = lx-anchor
            fg |= (dx >= 0)&(dx < 36)&(np.abs(y-(cy+.045*(anchor-300))+.6*dx) < width/2)
        fg |= (np.abs(lx-100) < 2)&(np.abs(y-cy) < 22)
        owner = np.where(fg, i+1, owner)
    color = np.where(owner != 0, 45., 200.)
    depth = np.where(owner != 0, 350000/(350000-13)-350000*13/((350000-13)*3000), 1.)
    return color, depth, owner


def sky_extend(depth, motion, radius):
    """Never replace a tight-kernel foreground winner, nor non-sky geometry."""
    tight = dilate(depth, motion, 1)
    # Eroded all-sky mask: no z<1 anywhere in the existing 3x3 kernel.
    all_sky = np.ones(depth.shape, dtype=bool)
    h, w = depth.shape
    for dy in range(-1, 2):
        for dx in range(-1, 2):
            y = np.clip(np.arange(h)+dy, 0, h-1)[:, None]
            x = np.clip(np.arange(w)+dx, 0, w-1)[None, :]
            all_sky &= depth[y, x] >= 1
    wide = dilate(depth, motion, radius)
    return np.where(all_sky[:, :, None], wide, tight)


def sky_extend_sparse(depth, motion, radius, tight):
    """Equivalent sky extension without scanning the large unchanged interior."""
    def expand(mask, r):
        h, w = mask.shape
        padded = np.pad(mask, ((0, 0), (r, r)), mode='edge')
        horizontal = np.zeros_like(mask)
        for offset in range(2*r+1):
            horizontal |= padded[:, offset:offset+w]
        padded = np.pad(horizontal, ((r, r), (0, 0)), mode='edge')
        result = np.zeros_like(mask)
        for offset in range(2*r+1):
            result |= padded[offset:offset+h]
        return result
    valid = depth < 1
    eligible = expand(valid, radius)&~expand(valid, 1)
    y, x = np.nonzero(eligible)
    best = np.ones(len(x), dtype='f4')
    selected = motion[y, x].copy()
    h, w = depth.shape
    for dy in range(-radius, radius+1):
        for dx in range(-radius, radius+1):
            yy, xx = np.clip(y+dy, 0, h-1), np.clip(x+dx, 0, w-1)
            z = depth[yy, xx]
            use = z < best
            best[use] = z[use]
            selected[use] = motion[yy[use], xx[use]]
    result = tight.copy()
    result[y, x] = selected
    return result


def prepare(root):
    root.mkdir(parents=True, exist_ok=True)
    modes = ['low5', 'tight', 'sky2', 'sky3', 'sky4', 'oracle']
    jobs = {k: ['OCU_NATIVE_REPLAY 2 1'] for k in modes}
    y, x = np.mgrid[:H, :W]
    Y, X = np.mgrid[:OH, :OW]
    ix = np.minimum(((2*X+1)*W)//(2*OW), W-1)
    iy = np.minimum(((2*Y+1)*H)//(2*OH), H-1)
    phase = int(8*(OW/W)**2+.5)
    for frame in range(N):
        folder = root/f'frame-{frame:03}'
        folder.mkdir(exist_ok=True)
        jx, jy = halton(frame%phase+1, 2), halton(frame%phase+1, 3)
        color, depth, owner = geometry((x+.5-jx)*OW/W, (y+.5-jy)*OH/H, frame)
        mv = np.zeros((H, W, 2), dtype='<f2')
        mv[:, :, 0] = np.where(owner != 0, -SPEED/OW, 0.)
        save(folder/'color.afwtex', rgba(color), 28)
        save(folder/'depth.afwtex', depth.astype('<f4'), 41)
        save(folder/'raw.afwtex', mv, 34)
        truth = np.zeros((OH, OW))
        for sy in range(4):
            for sx in range(4):
                truth += geometry(X+(sx+.5)/4, Y+(sy+.5)/4, frame)[0]/16
        save(folder/'truth.afwtex', rgba(truth), 28)
        highz, highmv = depth[iy, ix], mv[iy, ix]
        _, oz, oo = geometry(X+.5-jx*OW/W, Y+.5-jy*OH/H, frame)
        om = np.zeros((OH, OW, 2), dtype='<f2')
        om[:, :, 0] = np.where(oo != 0, -SPEED/OW, 0.)
        variants = dict(low5=dilate(depth, mv, 2), tight=dilate(highz, highmv, 1), oracle=dilate(oz, om, 1))
        variants.update({f'sky{r}': sky_extend(highz, highmv, r) for r in [2, 3, 4]})
        for mode, motion in variants.items():
            save(folder/f'{mode}.afwtex', motion.astype('<f2'), 34)
            for eye in [0, 1]:
                mw, mh = (W, H) if mode == 'low5' else (OW, OH)
                values = [frame, eye, W, H, OW, OH, 13, 350000, 1.7, 16, jx, jy, mw, mh, int(frame == 0), 0]
                paths = [folder/f'{k}.afwtex' for k in ['color', 'depth', mode, 'raw', 'truth']]
                jobs[mode].append(' '.join(map(str, values))+' '+' '.join('"'+p.resolve().as_posix()+'"' for p in paths))
    for mode, lines in jobs.items():
        (root/f'{mode}-jobs.txt').write_text('\n'.join(lines)+'\n')
    (root/'provenance.json').write_text(json.dumps(dict(description=__doc__, widths=WIDTHS,
        speedOutputPixelsPerFrame=SPEED, reference='4x4 analytic coverage', frames=N,
        skyExtension='Only pixels whose entire tight 3x3 output kernel is depth 1',
        oracle='Exact output-grid geometry; unavailable from Skyrim render buffers'), indent=2))


def analyze(root):
    modes = ['low5', 'tight', 'sky2', 'sky3', 'sky4', 'oracle']
    Y, X = np.mgrid[:OH, :OW]
    accum = {}
    contrast = {}
    for frame in range(24, N):
        truth = load(root/f'frame-{frame:03}/truth.afwtex')[:, :, 0].astype('f4')
        for mode in modes:
            output = load(root/f'k-{mode}-crop-frame{frame}-eye0.afwtex')[:, :, 0].astype('f4')
            for i, width in enumerate(WIDTHS):
                # Remove thick support; include sky surrounding thin twigs.
                region = (Y > 45+i*62-30)&(Y < 45+i*62+25)&(X > 120+frame*SPEED)&(X < 520+frame*SPEED)
                foreground = region&(truth < 199)
                sky = region&(truth == 200)
                visible = region&(truth <= 160)
                metrics = {'foregroundMAE': np.abs(output-truth)[foreground],
                           'lostCoverage': np.maximum(output-truth, 0)[foreground],
                           'skyDarkResidue': np.maximum(truth-output, 0)[sky],
                           'halfCoverageLostFraction': (output > 200-.5*(200-truth))[visible]}
                contrast.setdefault((mode, width), []).append(
                    float((200-output)[region].sum()/(200-truth)[region].sum()))
                for metric, values in metrics.items():
                    key = (mode, width, metric)
                    total, n = accum.get(key, (0., 0))
                    accum[key] = (total+float(values.sum()), n+values.size)
    rows = [dict(variant=k, width=w, metric=m, samples=n, mean=total/n)
            for (k, w, m), (total, n) in accum.items()]
    (root/'results.json').write_text(json.dumps(rows, indent=2))
    (root/'contrast-stability.json').write_text(json.dumps([
        dict(variant=k, width=w, meanContrastRatio=float(np.mean(values)),
             temporalStdDev=float(np.std(values)), perFrame=values)
        for (k, w), values in contrast.items()], indent=2))
    for mode in modes:
        print(mode, {m: round(sum(v[0] for k, v in accum.items() if k[0] == mode and k[2] == m)/
                             sum(v[1] for k, v in accum.items() if k[0] == mode and k[2] == m), 3)
                     for m in ['foregroundMAE', 'lostCoverage', 'skyDarkResidue', 'halfCoverageLostFraction']})
    sheet = Image.new('RGB', (640*4, 390*2), (25, 25, 25))
    draw = ImageDraw.Draw(sheet)
    paths = [('Analytic reference', root/'frame-047/truth.afwtex')]+[(m, root/f'k-{m}-crop-frame47-eye0.afwtex') for m in modes]
    for index, (label, path) in enumerate(paths):
        col, row = index%4, index//4
        sheet.paste(Image.fromarray(np.asarray(load(path)[:, :, :3])), (col*640, row*390+30))
        draw.text((col*640+5, row*390+8), label, fill='white')
    sheet.save(root/'comparison.png')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['prepare', 'analyze'])
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    globals()[args.mode](args.directory)
