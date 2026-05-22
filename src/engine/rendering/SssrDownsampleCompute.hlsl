cbuffer SssrComputeConstants : register(b0)
{
    uint2 sourceSize;
    uint2 targetSize;
    float2 invSourceSize;
    float2 invTargetSize;
    float4 params0;
    float4 params1;
};

Texture2D<float4> inputColor : register(t0);
Texture2D<float4> inputNormal : register(t1);
Texture2D<float4> inputMaterial : register(t2);
Texture2D<float> inputDepth : register(t3);
Texture2D<float2> inputMotion : register(t4);

RWTexture2D<float4> outputColor : register(u0);
RWTexture2D<float> outputDepth : register(u1);
RWTexture2D<float2> outputMotion : register(u2);
RWTexture2D<float4> outputNormal : register(u3);
RWTexture2D<float4> outputMaterial : register(u4);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.x >= targetSize.x || dispatchThreadId.y >= targetSize.y)
    {
        return;
    }

    uint2 basePixel = dispatchThreadId.xy * 2u;
    uint2 bestPixel = min(basePixel, sourceSize - 1u);
    float bestDepth = -1.0;

    [unroll]
    for (uint y = 0; y < 2u; ++y)
    {
        [unroll]
        for (uint x = 0; x < 2u; ++x)
        {
            uint2 candidate = min(basePixel + uint2(x, y), sourceSize - 1u);
            float depth = inputDepth.Load(int3(candidate, 0));
            if (depth > bestDepth)
            {
                bestDepth = depth;
                bestPixel = candidate;
            }
        }
    }

    if (bestDepth <= 0.00001)
    {
        outputColor[dispatchThreadId.xy] = float4(0.0, 0.0, 0.0, 0.0);
        outputDepth[dispatchThreadId.xy] = 0.0;
        outputMotion[dispatchThreadId.xy] = float2(0.0, 0.0);
        outputNormal[dispatchThreadId.xy] = float4(0.5, 0.5, 1.0, 1.0);
        outputMaterial[dispatchThreadId.xy] = float4(0.0, 1.0, 0.0, 1.0);
        return;
    }

    outputColor[dispatchThreadId.xy] = inputColor.Load(int3(bestPixel, 0));
    outputDepth[dispatchThreadId.xy] = bestDepth;
    outputMotion[dispatchThreadId.xy] = inputMotion.Load(int3(bestPixel, 0));
    outputNormal[dispatchThreadId.xy] = inputNormal.Load(int3(bestPixel, 0));
    outputMaterial[dispatchThreadId.xy] = inputMaterial.Load(int3(bestPixel, 0));
}
