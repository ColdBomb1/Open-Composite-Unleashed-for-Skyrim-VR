"""Prepare an exact-pixel Burley tile experiment from the installed shader."""
from pathlib import Path
import argparse,hashlib,json,shutil

CLASSIFY=r'''
AppendStructuredBuffer<uint2> AFWBurleyTiles : register(u1);
groupshared uint AFWHasSkin;
[numthreads(16,16,1)]
void AFWClassify(uint3 pixel:SV_DispatchThreadID,uint3 local:SV_GroupThreadID,uint3 group:SV_GroupID)
{
    if(all(local.xy==0))AFWHasSkin=0;
    GroupMemoryBarrierWithGroupSync();
    if(all(pixel.xy<uint2(SharedData::BufferDim.xy))){
        if(saturate(MaskTexture[pixel.xy].x)>0.0)InterlockedOr(AFWHasSkin,1);
        else SSSRW[pixel.xy]=ColorTexture[pixel.xy];
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(local.xy==0)&&AFWHasSkin!=0)AFWBurleyTiles.Append(group.xy*16);
}
'''
SPARSE=r'''
StructuredBuffer<uint2> AFWBurleyTiles : register(t15);
[numthreads(16,16,1)]
void AFWSparse(uint3 local:SV_GroupThreadID,uint3 group:SV_GroupID)
{
    AFWBurleyPixel(uint3(AFWBurleyTiles[group.x]+local.xy,0));
}
'''
RETILED='\n[numthreads(32,8,1)] void AFWRetiled(uint3 pixel:SV_DispatchThreadID){AFWBurleyPixel(pixel);}\n'

def prepare(installed,output):
    output.mkdir(parents=True,exist_ok=False)
    # Capture the exact include tree used by this experiment; never mutate it.
    for part in ('Common','SubsurfaceScattering'):
        shutil.copytree(installed/part,output/'shaders'/part)
    source=(installed/'SubsurfaceScattering/SeparableSSSCS.hlsl').read_text(encoding='utf-8-sig')
    marker='#if defined(VR) && defined(BURLEY)\ncbuffer AFWBurleyEyeV1'
    assert source.count(marker)==1
    native=output/'native.hlsl';native.write_text(source,encoding='utf-8')
    base=source.split(marker)[0]
    old='\t\tSSSRW[DTid.xy] = ColorTexture[DTid.xy];'
    assert base.count(old)==1
    (output/'classify.hlsl').write_text(base+CLASSIFY,encoding='utf-8')
    (output/'sparse.hlsl').write_text(base.replace(old,'\t\treturn; // Classified non-skin pixels were copied by AFWClassify.')+SPARSE,encoding='utf-8')
    (output/'retiled.hlsl').write_text(base+RETILED,encoding='utf-8')
    files=[dict(file=str(p.relative_to(output)),sha256=hashlib.sha256(p.read_bytes()).hexdigest()) for p in sorted(output.rglob('*')) if p.is_file()]
    (output/'source-manifest.json').write_text(json.dumps(files,indent=2)+'\n')
    print(output)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('installed',type=Path);p.add_argument('output',type=Path);a=p.parse_args();prepare(a.installed,a.output)
