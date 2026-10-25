"""Validate production wide-sky motion against independent SDK reference runs.

Only synthetic scenes have an analytic quality reference. Game replay crops
compare appearance, not fidelity; all SDK evaluations consume full-frame input.
"""
import argparse
import json
import shlex
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load
from probe_fast_branch_motion import offset, OW, OH, N


def prepare_wind(source, destination):
    lines = (source/'complete-jobs.txt').read_text().splitlines()
    result = [lines[0]]
    for line in lines[1:]:
        row = shlex.split(line)
        row[12:14] = row[2:4]
        row[18] = row[19]
        result.append(' '.join(row[:16])+' '+' '.join('"'+s+'"' for s in row[16:]))
    destination.write_text('\n'.join(result)+'\n')


def analyze(build, root):
    equivalence, scores = [], []
    Y, X = np.mgrid[:OH, :OW]
    for axis in ['vertical', 'horizontal']:
        source = build/'fast-branch-20261025'/axis
        for radius in [4, 8, 12]:
            unequal, totals = [], {}
            ever = np.zeros(X.shape, dtype=bool)
            for frame in range(N):
                coverage = np.load(source/f'frame-{frame:03}/coverage.npy')
                ever |= coverage > 0
                truth = load(source/f'frame-{frame:03}/truth.afwtex')[..., 0].astype('f4')
                for eye in [0, 1]:
                    actual = root/f'{axis}-r{radius}-crop-frame{frame}-eye{eye}.afwtex'
                    expected = source/f'k-sky{radius}-crop-frame{frame}-eye{eye}.afwtex'
                    if actual.read_bytes() != expected.read_bytes():
                        unequal.append([frame, eye])
                if frame < 24:
                    continue
                image = load(root/f'{axis}-r{radius}-crop-frame{frame}-eye0.afwtex')[..., 0].astype('f4')
                shift = offset(frame, axis)
                region = (X>120+shift[0])&(X<520+shift[0])&(Y>=2)&(Y<OH-2)
                fg, bg = region&(coverage>0), region&(coverage==0)
                error = image-truth
                for metric, values in dict(foregroundMAE=np.abs(error)[fg], lostCoverage=np.maximum(error, 0)[fg],
                        vacatedSkyResidue=np.maximum(-error, 0)[bg&ever], neverCoveredSkyError=np.abs(error)[bg&~ever]).items():
                    s,n = totals.get(metric, (0.,0))
                    totals[metric] = s+float(values.sum()), n+values.size
            equivalence.append(dict(axis=axis, radius=radius, compared=2*N, differing=unequal))
            scores.append(dict(axis=axis, radius=radius, metrics={k:s/n for k,(s,n) in totals.items()}))
    npc = []
    for frame in range(N):
        for eye in [0,1]:
            left = root/f'npc-r4-crop-frame{frame}-eye{eye}.afwtex'
            right = root/f'npc-r12-crop-frame{frame}-eye{eye}.afwtex'
            if left.read_bytes() != right.read_bytes():
                npc.append([frame, eye])
    report = dict(equivalence=equivalence, scores=scores, npcCompared=2*N, npcDiffering=npc,
        limitation='Identical synthetic eyes test isolation/plumbing; not a stereo perceptual score.')
    if all((root/f'wind-r{r}-crop-frame47-eye0.afwtex').exists() for r in [4,12]):
        wind_scores = []
        from probe_tree_wind_history import wind, SPEED, WIDTHS
        for r in [4,12]:
            totals = {}
            for f in range(24,N):
                truth = load(build/'tree-wind-history-20261025'/f'frame-{f:03}/truth.afwtex')[...,0].astype('f4')
                out = load(root/f'wind-r{r}-crop-frame{f}-eye0.afwtex')[...,0].astype('f4')
                region = np.zeros(X.shape,dtype=bool)
                for i in range(len(WIDTHS)):
                    region |= (Y>45+i*62-30)&(Y<45+i*62+25)&(X>120+f*SPEED+wind(f))&(X<520+f*SPEED+wind(f))
                fg,bg=region&(truth<199),region&(truth==200)
                for k,v in dict(foregroundMAE=np.abs(out-truth)[fg],lostCoverage=np.maximum(out-truth,0)[fg],skyResidue=np.maximum(truth-out,0)[bg]).items():
                    s,n=totals.get(k,(0.,0)); totals[k]=s+float(v.sum()),n+v.size
            wind_scores.append(dict(radius=r,metrics={k:s/n for k,(s,n) in totals.items()}))
        report['windScores']=wind_scores
    (root/'validation.json').write_text(json.dumps(report,indent=2))
    print(json.dumps(report,indent=2))
    if npc or any(r['differing'] for r in equivalence):
        raise AssertionError('Production output did not match independent reference')
    for eye in [0,1]:
        sheet=Image.new('RGB',(1200,1545),'#202020'); draw=ImageDraw.Draw(sheet)
        for row,f in enumerate([8,14,21]):
            for col,r in enumerate([4,8,12]):
                pixels=load(root/f'tree-r{r}-crop-frame{f}-eye{eye}.afwtex')[:500,200:600,:3]
                sheet.paste(Image.fromarray(np.array(pixels)),(col*400,row*515+15))
                draw.text((col*400+4,row*515+2),f'Radius {r}, frame {f}, eye {eye}',fill='white')
        sheet.save(root/f'tree-comparison-eye{eye}.png')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=['prepare-wind','analyze'])
    p.add_argument('source',type=Path);p.add_argument('destination',type=Path)
    a=p.parse_args()
    (prepare_wind if a.mode=='prepare-wind' else analyze)(a.source,a.destination)
