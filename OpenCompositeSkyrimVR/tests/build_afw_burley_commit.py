"""Offline-only sparse Burley output/commit experiment. Never edits installed files."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil

COMMIT = r'''
Texture2D<float4> Filtered : register(t0);
Texture2D<float4> Mask : register(t1);
RWTexture2D<float4> Main : register(u0);
[numthreads(32,8,1)] void main(uint3 p : SV_DispatchThreadID) {
    uint w,h; Main.GetDimensions(w,h);
    if(p.x>=w || p.y>=h)return;
    if(saturate(Mask[p.xy].x)>0.0)Main[p.xy]=Filtered[p.xy];
}
'''

def prepare(installed, output):
    output.mkdir(parents=True, exist_ok=False)
    for part in ('Common', 'SubsurfaceScattering'):
        shutil.copytree(installed/part, output/'shaders'/part)
    source=(installed/'SubsurfaceScattering/SeparableSSSCS.hlsl').read_text(encoding='utf-8-sig')
    marker='#if defined(VR) && defined(BURLEY)\ncbuffer AFWBurleyEyeV1'
    assert source.count(marker)==1
    base=source.split(marker)[0]
    passthrough='\t\tSSSRW[DTid.xy] = ColorTexture[DTid.xy];'
    assert base.count(passthrough)==1
    (output/'native.hlsl').write_text(source,encoding='utf-8')
    base=base.replace(passthrough,'\t\treturn; // Unchanged pixels stay in MAIN; private temp has no other reader.')
    for x,y in ((8,8),(32,8)):
        (output/f'sparse{x}.hlsl').write_text(base+f'\n[numthreads({x},{y},1)] void main(uint3 p:SV_DispatchThreadID){{AFWBurleyPixel(p);}}\n',encoding='utf-8')
    (output/'commit.hlsl').write_text(COMMIT,encoding='utf-8')
    files=[dict(file=str(p.relative_to(output)),sha256=hashlib.sha256(p.read_bytes()).hexdigest()) for p in sorted(output.rglob('*')) if p.is_file()]
    (output/'source-manifest.json').write_text(json.dumps(files,indent=2)+'\n')
    print(output)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('installed',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();prepare(a.installed,a.output)
