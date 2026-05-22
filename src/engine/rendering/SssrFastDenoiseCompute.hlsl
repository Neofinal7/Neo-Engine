cbuffer SssrComputeConstants : register(b0)
{
    uint2 sourceSize;
    uint2 targetSize;
    float2 invSourceSize;
    float2 invTargetSize;
    float4 params0; // x: frame index, y: history valid, z: input scale, w: unused
    float4 params1;
};

Texture2D<float4> rawRadianceTexture : register(t0);
Texture2D<float4> historyTexture : register(t1);
Texture2D<float4> normalTexture : register(t2);
Texture2D<float4> materialTexture : register(t3);
Texture2D<float> depthTexture : register(t4);
Texture2D<float2> motionTexture : register(t5);

RWTexture2D<float4> outputTexture : register(u0);
RWTexture2D<float4> historyOutputTexture : register(u1);

SamplerState linearSampler : register(s0);

float3 LoadRawClamped(int2 pixel)
{
    pixel = clamp(pixel, int2(0, 0), int2(targetSize) - 1);
    return max(rawRadianceTexture.Load(int3(pixel, 0)).rgb, 0.0.xxx);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.x >= targetSize.x || dispatchThreadId.y >= targetSize.y)
    {
        return;
    }

    int2 pixel = int2(dispatchThreadId.xy);
    float depth = depthTexture.Load(int3(pixel, 0));
    float4 material = materialTexture.Load(int3(pixel, 0));
    float roughness = saturate(material.y);
    float3 normal = normalize(normalTexture.Load(int3(pixel, 0)).xyz * 2.0 - 1.0);
    float3 raw = LoadRawClamped(pixel);

    float radianceEnergy = dot(raw, float3(0.2126, 0.7152, 0.0722));
    if (depth <= 0.00001 || radianceEnergy <= 0.000001)
    {
        outputTexture[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        historyOutputTexture[pixel] = float4(0.0, 0.0, 0.0, depth);
        return;
    }

    float3 spatial = raw * 4.0;
    float weightSum = 4.0;
    const int2 offsets[4] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1) };
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        int2 samplePixel = clamp(pixel + offsets[i], int2(0, 0), int2(targetSize) - 1);
        float sampleDepth = depthTexture.Load(int3(samplePixel, 0));
        float3 sampleNormal = normalize(normalTexture.Load(int3(samplePixel, 0)).xyz * 2.0 - 1.0);
        float depthWeight = exp(-abs(sampleDepth - depth) * 64.0);
        float normalWeight = pow(saturate(dot(sampleNormal, normal)), 16.0);
        float weight = depthWeight * normalWeight;
        spatial += LoadRawClamped(samplePixel) * weight;
        weightSum += weight;
    }
    spatial /= max(weightSum, 0.0001);

    float2 uv = (float2(dispatchThreadId.xy) + 0.5) * invTargetSize;
    float2 motion = motionTexture.Load(int3(pixel, 0));
    float2 historyUv = uv + motion;
    float4 historySample = historyTexture.SampleLevel(linearSampler, historyUv, 0);
    float3 history = historySample.rgb;
    float historyDepth = historySample.a;
    float reprojectionDepth = depthTexture.SampleLevel(linearSampler, historyUv, 0);
    float3 reprojectionNormal = normalize(normalTexture.SampleLevel(linearSampler, historyUv, 0).xyz * 2.0 - 1.0);
    float reprojectionRoughness = saturate(materialTexture.SampleLevel(linearSampler, historyUv, 0).y);
    float historyValid = params0.y;
    float insideHistory = all(historyUv > 0.0.xx) && all(historyUv < 1.0.xx) ? 1.0 : 0.0;
    float rawDelta = length(raw - history) / max(max(length(raw), length(history)), 0.001);
    float historyDepthWeight = exp(-abs(historyDepth - depth) * 96.0);
    float reprojectionDepthWeight = exp(-abs(reprojectionDepth - depth) * 96.0);
    float normalRejectionWeight = pow(saturate(dot(reprojectionNormal, normal)), 24.0);
    float materialRejectionWeight = exp(-abs(reprojectionRoughness - roughness) * 12.0);
    float rejectionWeight = historyDepthWeight * reprojectionDepthWeight * normalRejectionWeight * materialRejectionWeight;
    float historyWeight = saturate(historyValid * insideHistory * rejectionWeight * (1.0 - rawDelta * 0.65));
    historyWeight *= lerp(0.82, 0.94, saturate(1.0 - roughness));

    float3 denoised = lerp(spatial, history, historyWeight);
    outputTexture[pixel] = float4(max(denoised, 0.0.xxx), 0.0);
    historyOutputTexture[pixel] = float4(max(denoised, 0.0.xxx), depth);
}
