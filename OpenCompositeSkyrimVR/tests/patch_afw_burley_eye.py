"""Build the Burley-only eye overlay from installed sources, with an eye-boundary fix."""
import argparse
import hashlib
import json
from pathlib import Path

ENTRY = '[numthreads(8, 8, 1)] void main(uint3 DTid : SV_DispatchThreadID) {'
CLAMP = 'uint2 samplePixcoord = uint2(clampedUV * SharedData::BufferDim.xy);'
CLAMP_FIXED = CLAMP + '''
#if defined(VR)
        // ClampToEyeUV has inclusive UV endpoints. Integer texture loads need
        // an inclusive LAST PIXEL, not the first pixel of the neighboring eye.
        uint2 afwSize = uint2(SharedData::BufferDim.xy);
        if (afwSize.x >= 2u && afwSize.y > 0u) {
            uint halfWidth = afwSize.x / 2u;
            samplePixcoord = clamp(samplePixcoord, uint2(eyeIndex ? halfWidth : 0u, 0u),
                uint2(eyeIndex ? afwSize.x - 1u : halfWidth - 1u, afwSize.y - 1u));
        }
#endif'''
WRAPPER = '''
#if defined(VR) && defined(BURLEY)
cbuffer AFWBurleyEyeV1 : register(b7)
{
    uint4 AFWBurleyControl; // magic/version/eye/enabled
    uint4 AFWBurleyExtent;  // width/height/original groups X/Y
}
[numthreads(8, 8, 1)] void main(uint3 DTid : SV_DispatchThreadID)
{
    if (AFWBurleyControl.x == 0x41465742u && AFWBurleyControl.y == 1u &&
        AFWBurleyControl.z < 2u && AFWBurleyControl.w == 1u) {
        if (all(SharedData::BufferDim.xy == float2(AFWBurleyExtent.xy)) &&
            all(FrameBuffer::DynamicResolutionParams2.xy == float2(1, 1))) {
            uint eyeWidth = AFWBurleyExtent.x / 2u;
            if (DTid.x >= eyeWidth || DTid.y >= AFWBurleyExtent.y) return;
            uint3 selected = DTid;
            selected.x += AFWBurleyControl.z * eyeWidth;
            AFWBurleyPixel(selected);
            // CS copies this temporary back to MAIN in full. Keep the unused
            // half valid without running its diffusion kernel; no stale temp
            // pixels may escape into later world/UI consumers.
            uint2 partner = uint2(DTid.x + (1u - AFWBurleyControl.z) * eyeWidth, DTid.y);
            SSSRW[partner] = ColorTexture[partner];
        } else {
            // Unknown GPU domain: retain all original Burley pixel processing.
            AFWBurleyPixel(DTid);
            DTid.x += ((AFWBurleyExtent.z + 1u) / 2u) * 8u;
            if (DTid.x < AFWBurleyExtent.z * 8u) AFWBurleyPixel(DTid);
        }
        return;
    }
    AFWBurleyPixel(DTid);
}
#endif
'''

def patch_entry(source):
    if source.count(ENTRY) != 1 or 'AFWBurleyEyeV1' in source:
        raise ValueError('Unknown/already patched SSS entry')
    for word in ('groupshared', 'Barrier', 'Interlocked', 'SV_Group'):
        if word in source:
            raise ValueError('SSS dispatch dependencies need review: '+word)
    return source.replace(ENTRY, '#if defined(VR) && defined(BURLEY)\nvoid AFWBurleyPixel(uint3 DTid) {\n#else\n'+ENTRY+'\n#endif')+WRAPPER

def patch_boundary(source):
    if source.count(CLAMP) != 1 or 'uint2 afwSize' in source:
        raise ValueError('Unknown/already patched Burley boundary')
    return source.replace(CLAMP, CLAMP_FIXED)

if __name__ == '__main__':
    p=argparse.ArgumentParser();p.add_argument('installed',type=Path);p.add_argument('artifact',type=Path);a=p.parse_args()
    entry=Path('SubsurfaceScattering/SeparableSSSCS.hlsl');boundary=Path('SubsurfaceScattering/Burley.hlsli')
    original={f:(a.installed/f).read_bytes() for f in (entry,boundary)}
    fixed=patch_boundary(original[boundary].decode('utf-8-sig'))
    modified=patch_entry(original[entry].decode('utf-8-sig'))
    receipt=[]
    for f,data in original.items():
        for directory,contents in (('native',data),('reference',fixed.encode() if f==boundary else data),
                                   ('overlay',(fixed if f==boundary else modified).encode())):
            out=a.artifact/directory/f;out.parent.mkdir(parents=True,exist_ok=True)
            if out.exists() and out.read_bytes()!=contents:
                raise ValueError('Different artifact already exists: '+str(out))
            out.write_bytes(contents)
        receipt.append({'file':str(f),'before':hashlib.sha256(data).hexdigest(),
                        'after':hashlib.sha256((a.artifact/'overlay'/f).read_bytes()).hexdigest()})
    (a.artifact/'shader-overlay.json').write_text(json.dumps(receipt,indent=2)+'\n')
    print(json.dumps(receipt,indent=2))
