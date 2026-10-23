"""CPU-only scoring: native partner textures never enter geometry reconstruction."""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from audit_afw_source_canvas_capture import texture


def report(inputs, replay, baseline, output, geometry_baseline=False):
    output.mkdir(parents=True, exist_ok=False)
    manifest = json.loads((inputs/'manifest.json').read_text())
    result = json.loads((replay/'result.json').read_text())
    assert result['finishedRealColorReconstruction'] and result['nativeTargetGPUInputs'] == 0
    rows = []
    for case in manifest['cases']:
        path = Path(case['referenceMetadata'])
        m = json.loads(path.read_text()); eye = case['eye']; sample = case['sample']
        x, y, w, h = m['crop']; roi = np.s_[y:y+h, x:x+w]
        native = texture(path.parent/'world.afw', (28,))[roi]
        mask = texture(path.parent/'player-mask.afw', (62,))[roi][:, :, 0] != 0
        nd = texture(path.parent/'depth.afw', (41,))[roi][:, :, 0]
        color = texture(replay/f'sample-{sample}/eye-{eye}-color.afw', (28,))[roi]
        depth = texture(replay/f'sample-{sample}/eye-{eye}-depth.afw', (41,))[roi][:, :, 0]
        old = (texture(baseline/f'sample-{sample}/eye-{eye}-color.afw', (28,))[roi] if geometry_baseline
               else texture(baseline/f'sample-{sample//4-1}-eye-{eye}/finished-color.afw', (28,)))
        known = color[:, :, 3] > 0
        def score(c):
            valid = c[:, :, 3] != 0
            error = np.abs(c[:, :, :3].astype('i2')-native[:, :, :3])
            return dict(unknownPixels=int((mask & ~valid).sum()),
                        unknownPercent=float(100*(mask & ~valid).sum()/mask.sum()),
                        knownRGBMAE=float(error[mask & valid].mean()) if (mask & valid).any() else None,
                        knownBadRGBPixels=int((mask & valid & (error.max(axis=2)>30)).sum()))
        row = dict(name=case['name'], playerPixels=int(mask.sum()), geometry=score(color), baseline=score(old),
                   currentPixels=int((mask & (color[:, :, 3] == 255)).sum()),
                   historyPixels=int((mask & (color[:, :, 3] == 128)).sum()),
                   shapeMissingPixels=int((mask & (depth >= 1)).sum()),
                   depthMismatchPixels=int((mask & (depth < 1) & (abs(depth-nd)>1e-5)).sum()))
        rows.append(row)
        yy, xx = np.where(mask); left=max(0,xx.min()-20);right=min(w,xx.max()+21)
        top=max(0,yy.min()-20);bottom=min(h,yy.max()+21); box=np.s_[top:bottom,left:right]
        def display(c):
            image = np.array(native[:, :, :3]); image[mask] = c[mask, :3]
            image[mask & (c[:, :, 3] == 0)] = [255, 0, 255]
            return image
        proof = display(color); prior = display(old)
        origins = np.array(native[:, :, :3]); origins[mask & known]=[50,220,70]
        origins[mask & (color[:, :, 3] == 128)]=[20,150,255]; origins[mask & ~known]=[255,0,255]
        panels = [Image.fromarray(a[box]) for a in (native[:, :, :3], prior, proof, origins)]
        for image in panels: image.thumbnail((620,700))
        sheet=Image.new('RGB',(sum(i.width for i in panels),max(i.height for i in panels)+30),'#202020')
        draw=ImageDraw.Draw(sheet); offset=0
        for image,label in zip(panels,('Native reference','Original deformation + finished color' if geometry_baseline else 'World image warp',
                                    'Geometry + finished color','Green: current; blue: history; magenta: unknown')):
            sheet.paste(image,(offset,30));draw.text((offset+4,6),label,fill='white');offset+=image.width
        sheet.save(output/f'{case["name"]}.png')
    total=sum(r['playerPixels'] for r in rows)
    summary=dict(playerPixels=total, geometryUnknown=sum(r['geometry']['unknownPixels'] for r in rows),
                 baselineUnknown=sum(r['baseline']['unknownPixels'] for r in rows),
                 current=sum(r['currentPixels'] for r in rows),history=sum(r['historyPixels'] for r in rows))
    (output/'report.json').write_text(json.dumps(dict(rows=rows,summary=summary,nativeTargetGPUInputs=0,
        baselineKind='original-deformation' if geometry_baseline else 'image-warp',
        qualityValidated=False,worldCompositeImplemented=False,performanceRepresentative=False),indent=2)+'\n')
    print(json.dumps(dict(summary=summary,rows=rows)))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('inputs','replay','baseline','output'):p.add_argument(name,type=Path)
    p.add_argument('--geometry-baseline',action='store_true')
    a=p.parse_args();report(a.inputs,a.replay,a.baseline,a.output,a.geometry_baseline)
