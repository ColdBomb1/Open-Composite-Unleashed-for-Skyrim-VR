"""Inspect batched native material terms and their alignment with mesh boundaries.

Measured regions only. Geometry edge scores are diagnostic associations, not
proof that the engine mesh or any particular shader term is defective.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from analyze_afw_source_evidence import read_plane
from analyze_afw_remaining_error import box


def main(root):
    out=root.parent/'water-material-review';out.mkdir(exist_ok=True)
    reports=[]
    for path in sorted(root.glob('*/capture.json')):
        r=json.loads(path.read_text())
        if not r.get('materialEvidence'):continue
        p={f['name'][:-2]:read_plane(path.parent,f) for f in r['files']}
        ids=p['material-primitive-draw-depth-skylight'];wet=(p['water-mask'][...,2]>=1e-4)&(ids[...,1]>0)
        water=np.isfinite(ids).all(-1)&wet
        triangle=np.zeros(wet.shape,bool);draw_edge=triangle.copy()
        for axis in (0,1):
            neighbor=np.roll(ids,1,axis);valid=water&np.roll(water,1,axis)
            if axis==0:valid[0]=False
            else:valid[:,0]=False
            triangle|=valid&(ids[...,0]!=neighbor[...,0])&(ids[...,1]==neighbor[...,1])
            draw_edge|=valid&(ids[...,1]!=neighbor[...,1])
        arrays=[('Native water input',p['water-current'],True),('After water blend',p['water-blended'],True),('Final native eye',p['final'],False),
            ('Surface normal (XYZ remapped)',p['material-normal-fresnel'][...,:3]*.5+.5,False),
            ('Reflection color',p['material-reflection-fraction'],True),('Refraction color',p['material-refraction-fraction'],True),
            ('Diffuse / lighting color',p['material-diffuse-shadow'],True),('Above-water fog color',p['material-above-fog'],True),
            ('Underwater fog color',p['material-under-fog'],True)]
        # Diagnostic colors deterministically identify the original draw/triangle.
        key=(ids[...,0].astype(np.uint32)+ids[...,1].astype(np.uint32)*65537)*np.uint32(2654435761)
        colors=np.stack([(key>>s)&255 for s in (0,8,16)],-1)/255
        colors[~water]=0;arrays.append(('Primitive IDs (arbitrary colors)',colors,False))
        scalar=lambda a:np.repeat(a[...,None],3,-1)
        arrays.extend([('Fresnel weight',scalar(p['material-normal-fresnel'][...,3]),False),
            ('Surface shadow',scalar(p['material-diffuse-shadow'][...,3]),False)])
        h,w=wet.shape;sheet=Image.new('RGB',(w*3,(h+24)*4),'#181818');d=ImageDraw.Draw(sheet)
        row=dict(frame=r['frame'],phase=r['phase'],eye=r['eye'],waterPixels=int(water.sum()),
            triangleBoundaryPixels=int(triangle.sum()),drawBoundaryPixels=int(draw_edge.sum()),terms={})
        for i,(label,a,hdr) in enumerate(arrays):
            a=a[...,:3];rgb=np.power(np.clip(a*2,0,1),1/2.2) if hdr else np.clip(a,0,1)
            x,y=(i%3)*w,(i//3)*(h+24);d.text((x+4,y+4),label+(' (HDR display x2/gamma2.2)' if hdr else ''),fill='white')
            sheet.paste(Image.fromarray(np.uint8(rgb*255)),(x,y+24))
            if i<9:
                low=box(a.mean(-1),4);grad=np.hypot(*np.gradient(low))
                # Keep samples away from non-water silhouettes and crop edges.
                interior=(box(water.astype(float),6)>.999)&np.isfinite(grad)
                stats={}
                for name,mask in [('triangleBoundary',triangle&interior),('drawBoundary',draw_edge&interior),('interior',interior&~triangle&~draw_edge)]:
                    stats[name]=dict(pixels=int(mask.sum()),meanGradient=float(grad[mask].mean()) if mask.any() else None)
                row['terms'][label]=stats
        sheet.save(out/(path.parent.name+'.png'));reports.append(row)
    if len(reports)!=8:raise ValueError(f'Expected eight material frames, got {len(reports)}')
    result=dict(frames=reports,scope='Native material terms before water history and warp; no image fitting or correction.',
        limits=['Separate phase windows are different live times.','Boundary association alone does not establish causality.','No performance inference from diagnostic draws.'])
    (out/'analysis.json').write_text(json.dumps(result,indent=2)+'\n');print(out)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('root',type=Path);main(p.parse_args().root)
