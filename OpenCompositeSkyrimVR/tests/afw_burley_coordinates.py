"""Separate Burley's native numeric coordinates from single-eye storage."""

OLD = '\t\tfloat2 sampleUV = texCoord + uvOffset;'
NEW = '''#if AFW_COMPACT_DOMAIN
        // The native compiler fuses pixel->UV conversion with the offset.
        // Rounding an intermediate texCoord can select an adjacent point load.
        float2 sampleUV = mad(float2(diffusionPixel) + 0.5, diffusionDim.zw, uvOffset);
#else
''' + OLD + '''
#endif'''


def patch(source):
    assert source.count(OLD) == 1, 'Burley sample coordinate source contract changed'
    source = source.replace(OLD, NEW)
    old = '''    diffusionDim.x *= 2.0;
    diffusionDim.z *= 0.5;
    uint2 diffusionPixel = DTid + uint2(eyeIndex * uint(SharedData::BufferDim.x), 0);'''
    new = '''    // The upload keeps the original numeric dimensions. Only storage is
    // compact; do not rescale these values and invite compiler reassociation.
    uint2 diffusionPixel = DTid + uint2(eyeIndex * (uint(SharedData::BufferDim.x) / 2u), 0);'''
    assert source.count(old) == 1
    source = source.replace(old, new)
    old = 'samplePixcoord.x -= eyeIndex * uint(SharedData::BufferDim.x);'
    assert source.count(old) == 1
    return source.replace(old, 'samplePixcoord.x -= eyeIndex * (uint(SharedData::BufferDim.x) / 2u);')


def patch_entry(source):
    old = '\tif (any(DTid.xy >= uint2(SharedData::BufferDim.xy)))'
    assert source.count(old) == 1
    return source.replace(old, '''#if AFW_COMPACT_DOMAIN
    if (any(DTid.xy >= uint2(SharedData::BufferDim.xy * float2(0.5, 1.0))))
#else
''' + old + '''
#endif''')
