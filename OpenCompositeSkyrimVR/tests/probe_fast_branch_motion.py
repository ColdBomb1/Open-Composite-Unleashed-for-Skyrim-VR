"""Offline K test of fast camera translation/reversal around fine branches.

All branch geometry shares a plane. The moving camera produces exact uniform
surface motion; the infinite sky is stationary. No wind or actor motion. This
is a controlled synthetic counterexample search, not a live-game quality score.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from probe_npc_motion_footprint import W, H, OW, OH, N, halton, rgba, save
from probe_thin_sky_motion import geometry, WIDTHS
from prepare_temporal_motion_probe import load

MODES = ['sky4', 'sky8', 'sky12', 'swept4', 'oracle4']


def offset(frame, axis):
    value = 22*np.sin(2*np.pi*frame/20)
    return np.array([value, 0] if axis == 'horizontal' else [0, value])


def expand(mask, radius):
    h, w = mask.shape
    padded = np.pad(mask, ((0, 0), (radius, radius)), mode='edge')
    row = np.zeros_like(mask)
    for i in range(2*radius+1):
        row |= padded[:, i:i+w]
    padded = np.pad(row, ((radius, radius), (0, 0)), mode='edge')
    result = np.zeros_like(mask)
    for i in range(2*radius+1):
        result |= padded[i:i+h]
    return result


def scene(x, y, shift):
    color, depth, owner = geometry(x-shift[0], y-shift[1], 0)
    # A faint stationary background pattern reveals damage from invented sky
    # motion. It is analytical texture, not a realistic cloud renderer.
    sky = 198+5*np.sin(x*.035)*np.cos(y*.029)
    return np.where(owner != 0, color, sky), depth, owner


def prepare(root, axis):
    root.mkdir(parents=True, exist_ok=True)
    jobs = {k: ['OCU_NATIVE_REPLAY 2 1'] for k in MODES}
    y, x = np.mgrid[:H, :W]
    Y, X = np.mgrid[:OH, :OW]
    ix = np.minimum(((2*X+1)*W)//(2*OW), W-1)
    iy = np.minimum(((2*Y+1)*H)//(2*OH), H-1)
    phase = int(8*(OW/W)**2+.5)
    for f in range(N):
        folder = root/f'frame-{f:03}'
        folder.mkdir(exist_ok=True)
        shift, previous = offset(f, axis), offset(f-1, axis)
        delta = previous-shift
        jx, jy = halton(f%phase+1, 2), halton(f%phase+1, 3)
        color, depth, owner = scene((x+.5-jx)*OW/W, (y+.5-jy)*OH/H, shift)
        save(folder/'color.afwtex', rgba(color), 28)
        save(folder/'depth.afwtex', depth.astype('<f4'), 41)
        mv = np.where((owner != 0)[..., None], delta/[OW, OH], 0).astype('<f2')
        save(folder/'raw.afwtex', mv, 34)
        truth = np.zeros((OH, OW))
        coverage = np.zeros_like(truth)
        for sy in range(4):
            for sx in range(4):
                c, _, o = scene(X+(sx+.5)/4, Y+(sy+.5)/4, shift)
                truth += c/16
                coverage += (o != 0)/16
        save(folder/'truth.afwtex', rgba(truth), 28)
        np.save(folder/'coverage.npy', coverage.astype('f4'))
        fg = owner[iy, ix] != 0
        masks = {f'sky{r}': expand(fg, r) for r in [4, 8, 12]}
        # Sweep the radius-four support toward the previous projected location.
        # This is intentionally tested as a hypothesis, not assumed correct.
        swept = masks['sky4'].copy()
        for t in np.linspace(0, 1, int(np.ceil(np.max(np.abs(delta))))+1):
            dx, dy = np.rint(delta*t).astype(int)
            sx, sy = X-dx, Y-dy
            inside = (sx >= 0)&(sx < OW)&(sy >= 0)&(sy < OH)
            swept |= inside&masks['sky4'][np.clip(sy, 0, OH-1), np.clip(sx, 0, OW-1)]
        masks['swept4'] = swept
        _, _, oracle = scene(X+.5-jx*OW/W, Y+.5-jy*OH/H, shift)
        masks['oracle4'] = expand(oracle != 0, 4)
        for mode, support in masks.items():
            motion = np.where(support[..., None], delta/[OW, OH], 0).astype('<f2')
            save(folder/f'{mode}.afwtex', motion, 34)
            for eye in [0, 1]:
                values = [f, eye, W, H, OW, OH, 13, 350000, 1.7, 16, jx, jy, OW, OH, int(f == 0), 0]
                paths = [folder/f'{k}.afwtex' for k in ['color', 'depth', mode, 'raw', 'truth']]
                jobs[mode].append(' '.join(map(str, values))+' '+' '.join('"'+p.resolve().as_posix()+'"' for p in paths))
    for mode, lines in jobs.items():
        (root/f'{mode}-jobs.txt').write_text('\n'.join(lines)+'\n')
    (root/'provenance.json').write_text(json.dumps(dict(description=__doc__, axis=axis,
        amplitude=22, period=20, frames=N, widths=WIDTHS, modes=MODES), indent=2))


def analyze(root):
    axis = json.loads((root/'provenance.json').read_text())['axis']
    Y, X = np.mgrid[:OH, :OW]
    rows = []
    ever = np.zeros((OH, OW), dtype=bool)
    modes = MODES+(['symmetric4'] if (root/'k-symmetric4-crop-frame47-eye0.afwtex').exists() else [])
    total = {k: {} for k in modes}
    for f in range(N):
        coverage = np.load(root/f'frame-{f:03}/coverage.npy')
        ever |= coverage > 0
        if f < 24:
            continue
        shift = offset(f, axis)
        truth = load(root/f'frame-{f:03}/truth.afwtex')[..., 0].astype('f4')
        region = (X > 120+shift[0])&(X < 520+shift[0])&(Y >= 2)&(Y < OH-2)
        fg, bg = region&(coverage > 0), region&(coverage == 0)
        for k in modes:
            out = load(root/f'k-{k}-crop-frame{f}-eye0.afwtex')[..., 0].astype('f4')
            error = out-truth
            metrics = dict(foregroundMAE=np.abs(error)[fg], lostCoverage=np.maximum(error, 0)[fg],
                skyDarkResidue=np.maximum(-error, 0)[bg], vacatedSkyResidue=np.maximum(-error, 0)[bg&ever],
                strongSkyResidue=(error < -10)[bg], neverCoveredSkyError=np.abs(error)[bg&~ever])
            for name, values in metrics.items():
                s, n = total[k].get(name, (0., 0))
                total[k][name] = s+float(values.sum()), n+values.size
    for k in modes:
        rows.append(dict(mode=k, metrics={name: s/n if n else None for name, (s, n) in total[k].items()}))
    (root/'results.json').write_text(json.dumps(rows, indent=2))
    print(json.dumps(rows, indent=2))
    montage = Image.new('RGB', (OW*3, (OH+24)*2), '#181818')
    draw = ImageDraw.Draw(montage)
    pictures = [('Reference', root/'frame-040/truth.afwtex')]+[(k, root/f'k-{k}-crop-frame40-eye0.afwtex') for k in MODES]
    for i, (name, file) in enumerate(pictures):
        px, py = (i%3)*OW, (i//3)*(OH+24)
        montage.paste(Image.fromarray(np.array(load(file)[..., :3])), (px, py+24))
        draw.text((px+5, py+5), name, fill='white')
    montage.save(root/'comparison.png')


def symmetric(root):
    import shlex
    axis = json.loads((root/'provenance.json').read_text())['axis']
    lines = (root/'sky4-jobs.txt').read_text().splitlines()
    jobs = [lines[0]]
    Y, X = np.mgrid[:OH, :OW]
    for f in range(N):
        folder = root/f'frame-{f:03}'
        base = np.any(load(folder/'sky4.afwtex') != 0, -1)
        delta = offset(f-1, axis)-offset(f, axis)
        result = base.copy()
        for t in np.linspace(-1, 1, 2*int(np.ceil(np.max(np.abs(delta))))+1):
            dx, dy = np.rint(delta*t).astype(int)
            sx, sy = X-dx, Y-dy
            valid = (sx >= 0)&(sx < OW)&(sy >= 0)&(sy < OH)
            result |= valid&base[np.clip(sy, 0, OH-1), np.clip(sx, 0, OW-1)]
        path = folder/'symmetric4.afwtex'
        save(path, np.where(result[..., None], delta/[OW, OH], 0).astype('<f2'), 34)
        for e in [0, 1]:
            row = shlex.split(lines[1+2*f+e])
            row[18] = path.resolve().as_posix()
            jobs.append(' '.join(row[:16])+' '+' '.join('"'+p+'"' for p in row[16:]))
    (root/'symmetric4-jobs.txt').write_text('\n'.join(jobs)+'\n')


def production(root):
    import shlex
    lines = (root/'sky4-jobs.txt').read_text().splitlines()
    jobs = [lines[0]]
    for line in lines[1:]:
        row = shlex.split(line)
        row[12:14] = row[2:4]
        row[18] = row[19]
        jobs.append(' '.join(row[:16])+' '+' '.join('"'+p+'"' for p in row[16:]))
    (root/'production-jobs.txt').write_text('\n'.join(jobs)+'\n')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode', choices=['prepare', 'analyze', 'symmetric', 'production'])
    p.add_argument('directory', type=Path)
    p.add_argument('--axis', choices=['horizontal', 'vertical'], default='vertical')
    args = p.parse_args()
    if args.mode == 'prepare':
        prepare(args.directory, args.axis)
    elif args.mode == 'symmetric':
        symmetric(args.directory)
    elif args.mode == 'production':
        production(args.directory)
    else:
        analyze(args.directory)
