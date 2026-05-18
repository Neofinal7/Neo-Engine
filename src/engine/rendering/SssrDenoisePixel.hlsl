#include "SssrCommon.hlsl"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    float2 uv = input.uv;
    float centerDepth = depthTexture.SampleLevel(sceneSampler, uv, 0).r;
    if (centerDepth <= 0.00001)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 centerNormal = normalize(gbufferNormal.SampleLevel(sceneSampler, uv, 0).xyz * 2.0 - 1.0);
    float centerEyeDepth = SampleLinearEyeDepth(uv);
    float4 centerSample = sssrSourceTexture.SampleLevel(sceneSampler, uv, 0);

    float3 accum = centerSample.rgb * centerSample.a;
    float weightSum = centerSample.a;

    static const float2 kOffsets[4] =
    {
        float2(1.0, 0.0),
        float2(-1.0, 0.0),
        float2(0.0, 1.0),
        float2(0.0, -1.0)
    };

    float2 texel = traceSize.zw;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float2 sampleUv = uv + kOffsets[i] * texel;
        float sampleDepth = depthTexture.SampleLevel(sceneSampler, sampleUv, 0).r;
        if (sampleDepth <= 0.00001)
        {
            continue;
        }

        float3 sampleNormal = normalize(gbufferNormal.SampleLevel(sceneSampler, sampleUv, 0).xyz * 2.0 - 1.0);
        float sampleEyeDepth = SampleLinearEyeDepth(sampleUv);
        float depthWeight = exp2(-abs(sampleEyeDepth - centerEyeDepth) * 4.0);
        float normalWeight = pow(saturate(dot(sampleNormal, centerNormal)), 32.0);
        float w = depthWeight * normalWeight;
        float4 sampleValue = sssrSourceTexture.SampleLevel(sceneSampler, sampleUv, 0);
        accum += sampleValue.rgb * sampleValue.a * w;
        weightSum += sampleValue.a * w;
    }

    if (weightSum <= 0.00001)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float confidence = saturate(weightSum / 2.5);
    return float4(accum / max(weightSum, 0.00001), confidence);
}
