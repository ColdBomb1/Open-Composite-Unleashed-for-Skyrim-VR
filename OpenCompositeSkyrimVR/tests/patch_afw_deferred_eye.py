"""Create a narrow overlay from the installed deferred shader, not a CS checkout."""
import argparse
import hashlib
import json
from pathlib import Path

ENTRY = '[numthreads(8, 8, 1)] void main(uint3 dispatchID : SV_DispatchThreadID) {'
WRAPPER = r'''
// AFW DeferredEye V1. The original pixel program above is unchanged.
// b7 belongs to this shader contract only while its Dispatch is in flight.
#if defined(VR)
cbuffer AFWDeferredEyeV1 : register(b7)
{
    uint4 AFWDeferredControl; // magic, version, eye, enabled
    uint4 AFWDeferredExtent;  // texture width/height, original groups X/Y
}
#endif
[numthreads(8, 8, 1)] void main(uint3 dispatchID : SV_DispatchThreadID)
{
#if defined(VR)
    if (AFWDeferredControl.x == 0x41465741u && AFWDeferredControl.y == 1u &&
        AFWDeferredControl.z < 2u && AFWDeferredControl.w == 1u) {
        // This first optimization supports full resolution. Inspect the actual
        // GPU constants, not a guessed CPU copy or dispatch-rounded width.
        if (all(SharedData::BufferDim.xy == float2(AFWDeferredExtent.xy)) &&
            all(FrameBuffer::DynamicResolutionParams2.xy == float2(1, 1))) {
            uint eyeWidth = AFWDeferredExtent.x / 2u;
            if (dispatchID.x >= eyeWidth) return; // no padding crosses the seam
            dispatchID.x += AFWDeferredControl.z * eyeWidth;
            AFWDeferredPixel(dispatchID);
        } else {
            // A dynamic-resolution/constant-domain mismatch retains the entire
            // original dispatch footprint, even though fewer groups launched.
            // Each lane processes two disjoint strips; no readback or GPU wait.
            AFWDeferredPixel(dispatchID);
            dispatchID.x += ((AFWDeferredExtent.z + 1u) / 2u) * 8u;
            if (dispatchID.x < AFWDeferredExtent.z * 8u)
                AFWDeferredPixel(dispatchID);
        }
        return;
    }
#endif
    AFWDeferredPixel(dispatchID);
}
'''

def patch(source):
    if source.count(ENTRY) != 1 or 'AFWDeferredEyeV1' in source:
        raise ValueError('Unknown or already patched deferred shader entry')
    for forbidden in ('groupshared', 'GroupMemoryBarrier', 'DeviceMemoryBarrier', 'AllMemoryBarrier', 'Interlocked', 'SV_Group'):
        if forbidden in source:
            raise ValueError('Pixel independence requires review: ' + forbidden)
    return source.replace(ENTRY, 'void AFWDeferredPixel(uint3 dispatchID) {') + WRAPPER

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('installed', type=Path)
    parser.add_argument('overlay', type=Path)
    args = parser.parse_args()
    source = args.installed / 'DeferredCompositeCS.hlsl'
    output = args.overlay / source.name
    args.overlay.mkdir(parents=True, exist_ok=True)
    patched = patch(source.read_text())
    native = args.overlay.parent / 'native' / source.name
    native.parent.mkdir(parents=True, exist_ok=True)
    if not native.exists():
        native.write_bytes(source.read_bytes())
    elif native.read_bytes() != source.read_bytes():
        raise ValueError('Different native source already archived here')
    output.write_text(patched, encoding='utf-8')
    receipt = {'source': str(source), 'sha256Before': hashlib.sha256(source.read_bytes()).hexdigest(),
               'overlay': str(output), 'sha256After': hashlib.sha256(output.read_bytes()).hexdigest()}
    (args.overlay.parent / 'shader-overlay.json').write_text(json.dumps(receipt, indent=2))
    print(json.dumps(receipt, indent=2))
