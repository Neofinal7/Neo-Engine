// Conservative Hierarchical Depth (Hi-Z) Pyramid Generator
// Downsamples depth buffers using conservative min-reduction for Reverse-Z.
// In Reverse-Z (1.0 = near, 0.0 = far), min(depth) is the furthest surface,
// ensuring no occluder depth is ever overstated.

cbuffer HiZConstants : register(b0)
{
    uint2 srcSize;
    uint2 dstSize;
    float2 srcTexelSize;
    uint2 padding;
};

Texture2D<float> inputDepth : register(t0);
RWTexture2D<float> outputMip : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 dstCoord = dispatchThreadId.xy;
    if (dstCoord.x >= dstSize.x || dstCoord.y >= dstSize.y)
    {
        return;
    }

    // Mip 0 is a copy of the full-resolution depth buffer.  The later mips
    // are reduced by 2x2, but applying that reduction here would sample
    // dstCoord * 2 from a source with the same dimensions and corrupt the
    // pyramid (the right/bottom half would clamp to the source edge).
    if (srcSize.x == dstSize.x && srcSize.y == dstSize.y)
    {
        outputMip[dstCoord] = inputDepth.Load(int3(dstCoord, 0));
        return;
    }

    const uint2 srcCoord0 = dstCoord * 2;
    const uint2 maxCoord = srcSize - 1;
    const uint2 srcCoord1 = min(srcCoord0 + uint2(1, 0), maxCoord);
    const uint2 srcCoord2 = min(srcCoord0 + uint2(0, 1), maxCoord);
    const uint2 srcCoord3 = min(srcCoord0 + uint2(1, 1), maxCoord);

    const float d0 = inputDepth.Load(int3(srcCoord0, 0));
    const float d1 = inputDepth.Load(int3(srcCoord1, 0));
    const float d2 = inputDepth.Load(int3(srcCoord2, 0));
    const float d3 = inputDepth.Load(int3(srcCoord3, 0));

    // Reverse-Z min-reduction: smaller value = further from camera
    float minDepth = min(min(d0, d1), min(d2, d3));

    // For odd source dimensions, the boundary destination texel includes the odd remainder column/row
    const bool isLastX = (dstCoord.x == dstSize.x - 1) && ((srcSize.x & 1) != 0);
    const bool isLastY = (dstCoord.y == dstSize.y - 1) && ((srcSize.y & 1) != 0);

    if (isLastX)
    {
        const uint extraX = min(srcCoord0.x + 2, maxCoord.x);
        minDepth = min(minDepth, inputDepth.Load(int3(extraX, srcCoord0.y, 0)));
        minDepth = min(minDepth, inputDepth.Load(int3(extraX, srcCoord2.y, 0)));
    }
    if (isLastY)
    {
        const uint extraY = min(srcCoord0.y + 2, maxCoord.y);
        minDepth = min(minDepth, inputDepth.Load(int3(srcCoord0.x, extraY, 0)));
        minDepth = min(minDepth, inputDepth.Load(int3(srcCoord1.x, extraY, 0)));
    }
    if (isLastX && isLastY)
    {
        const uint extraX = min(srcCoord0.x + 2, maxCoord.x);
        const uint extraY = min(srcCoord0.y + 2, maxCoord.y);
        minDepth = min(minDepth, inputDepth.Load(int3(extraX, extraY, 0)));
    }

    outputMip[dstCoord] = minDepth;
}
