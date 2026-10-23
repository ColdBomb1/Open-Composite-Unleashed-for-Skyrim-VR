"""Preserve native deferred UV arithmetic independently of compact storage."""

OLD = '''\tfloat2 uv = float2(dispatchID.xy + 0.5) * SharedData::BufferDim.zw;
\tuv *= FrameBuffer::DynamicResolutionParams2.xy;  // adjust for dynamic res

\tuint eyeIndex = Stereo::GetEyeIndexFromTexCoord(uv);
\tuv = Stereo::ConvertFromStereoUV(uv, eyeIndex);'''

NEW = '''#if AFW_COMPACT_DOMAIN
    // Textures and dispatched pixels stay single-eye. Reconstruct the native
    // numeric coordinate before camera reconstruction, including its rounding
    // and dynamic-resolution eye selection. Do not simplify to local UVs.
    uint2 nativePixel = dispatchID.xy;
    nativePixel.x += AFW_COMPACT_EYE * uint(SharedData::BufferDim.x);
    float2 nativeInverse = SharedData::BufferDim.zw * float2(0.5, 1.0);
    float2 uv = float2(nativePixel + 0.5) * nativeInverse;
    uv *= FrameBuffer::DynamicResolutionParams2.xy;
    uint eyeIndex = (uv.x >= 0.5) ? 1 : 0;
    uv.x = 2 * uv.x - (float)eyeIndex;
#else
''' + OLD + '''
#endif'''


def patch(source):
    assert source.count(OLD) == 1, 'deferred coordinate source contract changed'
    return source.replace(OLD, NEW)
