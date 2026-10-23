"""Build an AFW shader overlay from the user's installed VR include.

Does not deploy or replace CommunityShaders.dll. Exact anchors reject unknown
source layouts instead of copying a different development shader tree.
"""
import argparse
import hashlib
import json
from pathlib import Path

def patch(source):
    if 'AFWEngineEyeV1' in source:
        raise ValueError('Input already contains the AFW engine-eye extension')
    def replace(old, new):
        nonlocal source
        if source.count(old) != 1:
            raise ValueError('Missing/ambiguous shader anchor: ' + old[:80])
        source = source.replace(old, new)
    replace('namespace Stereo\n{', '''// AFW engine single-eye V1: Lighting only; b7 is reserved by this contract.
// An unbound/ordinary b7 never activates the extension. Both shaders must also
// pass bytecode reflection before the Input plugin enables engine mono draws.
#if defined(VR) && defined(LIGHTING)
cbuffer AFWEngineEyeV1 : register(b7)
{
    uint4 AFWEngineEyeControl;
}
bool AFWEngineEyeActive()
{
    return AFWEngineEyeControl.x == 0x41465736u &&
        AFWEngineEyeControl.y == 1u && AFWEngineEyeControl.z < 2u &&
        AFWEngineEyeControl.w == 1u;
}
#endif

namespace Stereo
{''')
    replace('uint GetEyeIndexVS(uint instanceID = 0)\n\t{', '''uint GetEyeIndexVS(uint instanceID = 0)
    {
#if defined(VR) && defined(LIGHTING)
        if (AFWEngineEyeActive()) return AFWEngineEyeControl.z;
#endif''')
    replace('uint GetEyeIndexPS(float4 position, float4 offset = 0.0.xxxx)\n\t{', '''uint GetEyeIndexPS(float4 position, float4 offset = 0.0.xxxx)
    {
#if defined(VR) && defined(LIGHTING)
        if (AFWEngineEyeActive()) return AFWEngineEyeControl.z;
#endif''')
    replace('bool isStereoEnabled = (StereoEnabled != 0);', '''float placementStereo = StereoEnabled;
#if defined(LIGHTING)
        if (AFWEngineEyeActive()) placementStereo = 1.0f;
#endif
        bool isStereoEnabled = (placementStereo != 0);''')
    replace('float stereoAdjustment = 2.0f - StereoEnabled;', 'float stereoAdjustment = 2.0f - placementStereo;')
    return source

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    original = args.source.read_bytes()
    result = patch(original.decode('utf-8-sig').replace('\r\n', '\n')).encode()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(result)
    print(json.dumps({'sourceSha256': hashlib.sha256(original).hexdigest(),
        'patchedSha256': hashlib.sha256(result).hexdigest(), 'output': str(args.output)}))
