cbuffer SssrComputeConstants : register(b0)
{
    uint2 sourceSize;
    uint2 targetSize;
    float2 invSourceSize;
    float2 invTargetSize;
    float4 params0; // x: frame index, y: history valid, z: input scale, w: unused
    float4 params1; // x: temporal stability, yzw: unused
    float4x4 inverseViewProj;
    float4x4 previousViewProj;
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

static const float3 kLumaWeights = float3(0.2126, 0.7152, 0.0722);
static const uint kGroupSize = 8;
static const uint kFilterRadius = 2;
static const uint kSharedTileSize = kGroupSize + kFilterRadius * 2;
static const uint kSharedTileTexelCount = kSharedTileSize * kSharedTileSize;

groupshared float3 sharedRaw[kSharedTileTexelCount];
groupshared float sharedDepth[kSharedTileTexelCount];
groupshared float3 sharedNormal[kSharedTileTexelCount];
groupshared float sharedRoughness[kSharedTileTexelCount];

float Luma(float3 color)
{
    return dot(color, kLumaWeights);
}

float3 RGBToYCoCg(float3 color)
{
    return float3(
        dot(color, float3(0.25, 0.5, 0.25)),
        color.r - color.b,
        color.g - 0.5 * (color.r + color.b));
}

float3 YCoCgToRGB(float3 color)
{
    return float3(
        color.x + 0.5 * color.y - 0.5 * color.z,
        color.x + 0.5 * color.z,
        color.x - 0.5 * color.y - 0.5 * color.z);
}

float3 ClipToBox(float3 historyYCoCg, float3 currentYCoCg, float3 boxMin, float3 boxMax)
{
    float3 direction = historyYCoCg - currentYCoCg;
    float clipAmount = 1.0;

    [unroll]
    for (int axis = 0; axis < 3; ++axis)
    {
        if (direction[axis] > 0.0)
        {
            clipAmount = min(clipAmount, (boxMax[axis] - currentYCoCg[axis]) / direction[axis]);
        }
        else if (direction[axis] < 0.0)
        {
            clipAmount = min(clipAmount, (boxMin[axis] - currentYCoCg[axis]) / direction[axis]);
        }
    }

    return currentYCoCg + direction * saturate(clipAmount);
}

float3 BlendHdr(float3 currentColor, float3 historyColor, float historyWeight)
{
    float currentWeight = rcp(1.0 + max(Luma(currentColor), 0.0));
    float previousWeight = rcp(1.0 + max(Luma(historyColor), 0.0));
    float3 currentWeighted = currentColor * currentWeight;
    float3 historyWeighted = historyColor * previousWeight;
    float resolvedWeight = lerp(currentWeight, previousWeight, historyWeight);
    return lerp(currentWeighted, historyWeighted, historyWeight) / max(resolvedWeight, 0.0001);
}

int2 ClampPixel(int2 pixel)
{
    return clamp(pixel, int2(0, 0), int2(targetSize) - 1);
}

uint SharedIndex(uint2 sharedPixel)
{
    return sharedPixel.y * kSharedTileSize + sharedPixel.x;
}

float3 ReconstructWorldPosition(float2 uv, float depth)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float4 world = mul(inverseViewProj, float4(ndc, depth, 1.0));
    return world.xyz / max(world.w, 0.0001);
}

void ProjectPrevious(float3 worldPosition, out float2 previousUv, out float previousDepth)
{
    float4 previousClip = mul(previousViewProj, float4(worldPosition, 1.0));
    float3 previousNdc = previousClip.xyz / max(previousClip.w, 0.0001);
    previousUv = float2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
    previousDepth = previousNdc.z;
}

[numthreads(8, 8, 1)]
void main(
    uint3 dispatchThreadId : SV_DispatchThreadID,
    uint3 groupThreadId : SV_GroupThreadID,
    uint3 groupId : SV_GroupID)
{
    uint localThreadIndex = groupThreadId.y * kGroupSize + groupThreadId.x;
    int2 sharedBasePixel = int2(groupId.xy) * int(kGroupSize) - int(kFilterRadius);

    for (uint sharedTexel = localThreadIndex; sharedTexel < kSharedTileTexelCount; sharedTexel += kGroupSize * kGroupSize)
    {
        uint2 sharedPixel = uint2(sharedTexel % kSharedTileSize, sharedTexel / kSharedTileSize);
        int2 sourcePixel = ClampPixel(sharedBasePixel + int2(sharedPixel));
        float3 encodedNormal = normalTexture.Load(int3(sourcePixel, 0)).xyz;

        sharedRaw[sharedTexel] = max(rawRadianceTexture.Load(int3(sourcePixel, 0)).rgb, 0.0.xxx);
        sharedDepth[sharedTexel] = depthTexture.Load(int3(sourcePixel, 0));
        sharedNormal[sharedTexel] = normalize(encodedNormal * 2.0 - 1.0);
        sharedRoughness[sharedTexel] = saturate(materialTexture.Load(int3(sourcePixel, 0)).y);
    }

    GroupMemoryBarrierWithGroupSync();

    if (dispatchThreadId.x >= targetSize.x || dispatchThreadId.y >= targetSize.y)
    {
        return;
    }

    int2 pixel = int2(dispatchThreadId.xy);
    uint2 centerSharedPixel = groupThreadId.xy + kFilterRadius;
    uint centerSharedIndex = SharedIndex(centerSharedPixel);
    float depth = sharedDepth[centerSharedIndex];
    if (depth <= 0.00001)
    {
        outputTexture[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        historyOutputTexture[pixel] = float4(0.0, 0.0, 0.0, depth);
        return;
    }

    float roughness = sharedRoughness[centerSharedIndex];
    float3 normal = sharedNormal[centerSharedIndex];
    float3 raw = sharedRaw[centerSharedIndex];
    float rawEnergy = Luma(raw);

    float closestDepth = -1.0;
    int2 closestDepthOffset = int2(0, 0);

    float3 spatialSum = 0.0.xxx;
    float spatialWeightSum = 0.0;
    float3 moment1 = 0.0.xxx;
    float3 moment2 = 0.0.xxx;
    float momentWeightSum = 0.0;
    float3 neighborhoodMin = 1e20.xxx;
    float3 neighborhoodMax = -1e20.xxx;
    float hitWeight = 0.0;
    float validSampleCount = 0.0;

    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            uint sampleIndex = SharedIndex(uint2(int2(centerSharedPixel) + int2(x, y)));
            float sampleDepth = sharedDepth[sampleIndex];
            if (sampleDepth > closestDepth)
            {
                closestDepth = sampleDepth;
                closestDepthOffset = int2(x, y);
            }

            float3 sampleRaw = sharedRaw[sampleIndex];
            float sampleEnergy = Luma(sampleRaw);
            float sampleValid = sampleEnergy > 0.00002 ? 1.0 : 0.0;
            float3 sampleNormal = sharedNormal[sampleIndex];
            float sampleRoughness = sharedRoughness[sampleIndex];
            float depthWeight = exp(-abs(sampleDepth - depth) * 72.0);
            float normalWeight = pow(saturate(dot(sampleNormal, normal)), 18.0);
            float roughnessWeight = exp(-abs(sampleRoughness - roughness) * 12.0);
            float distanceWeight = exp(-0.45 * float(x * x + y * y));
            float kernelWeight = ((x == 0 && y == 0) ? 1.5 : 1.0) * distanceWeight;
            float weight = sampleValid * depthWeight * normalWeight * roughnessWeight * kernelWeight;

            spatialSum += sampleRaw * weight;
            spatialWeightSum += weight;
            hitWeight += sampleValid * depthWeight * normalWeight;
            validSampleCount += sampleValid * depthWeight * normalWeight;

            if (sampleValid > 0.0)
            {
                float3 sampleYCoCg = RGBToYCoCg(sampleRaw);
                moment1 += sampleYCoCg * weight;
                moment2 += sampleYCoCg * sampleYCoCg * weight;
                momentWeightSum += weight;
                neighborhoodMin = min(neighborhoodMin, sampleYCoCg);
                neighborhoodMax = max(neighborhoodMax, sampleYCoCg);
            }
        }
    }

    float3 spatial = spatialWeightSum > 0.0001 ? spatialSum / spatialWeightSum : raw;
    float rawDetailWeight = (validSampleCount >= 8.0) ? lerp(0.025, 0.12, roughness) : 0.0;
    float3 current = spatialWeightSum > 0.0001 ? lerp(spatial, raw, rawDetailWeight) : raw;
    float currentEnergy = Luma(current);

    float2 uv = (float2(dispatchThreadId.xy) + 0.5) * invTargetSize;
    float2 motion = motionTexture.Load(int3(ClampPixel(pixel + closestDepthOffset), 0));
    float2 historyUv = uv + motion;
    float insideHistory = all(historyUv > 0.0.xx) && all(historyUv < 1.0.xx) ? 1.0 : 0.0;

    float2 predictedHistoryUv;
    float predictedHistoryDepth;
    ProjectPrevious(ReconstructWorldPosition(uv, depth), predictedHistoryUv, predictedHistoryDepth);

    float3 historyAccum = 0.0.xxx;
    float historyDepthAccum = 0.0;
    float historyWeightSum = 0.0;

    [unroll]
    for (int historyY = -1; historyY <= 1; ++historyY)
    {
        [unroll]
        for (int historyX = -1; historyX <= 1; ++historyX)
        {
            float2 sampleUv = historyUv + float2(historyX, historyY) * invTargetSize;
            float4 sampleHistory = historyTexture.SampleLevel(linearSampler, sampleUv, 0);
            float depthWeight = exp(-abs(sampleHistory.a - predictedHistoryDepth) * 96.0);
            float distanceWeight = exp(-0.85 * float(historyX * historyX + historyY * historyY));
            float weight = depthWeight * distanceWeight;
            historyAccum += max(sampleHistory.rgb, 0.0.xxx) * weight;
            historyDepthAccum += sampleHistory.a * weight;
            historyWeightSum += weight;
        }
    }

    float3 history = historyWeightSum > 0.0001 ? historyAccum / historyWeightSum : 0.0.xxx;
    float historyDepth = historyWeightSum > 0.0001 ? historyDepthAccum / historyWeightSum : 0.0;

    float historyUvErrorPixels = length((historyUv - predictedHistoryUv) * float2(targetSize));
    float predictedDepthWeight = exp(-abs(historyDepth - predictedHistoryDepth) * 128.0);
    float motionAgreementWeight = exp(-historyUvErrorPixels * 0.35);

    float3 reprojectionNormal = normalize(normalTexture.SampleLevel(linearSampler, historyUv, 0).xyz * 2.0 - 1.0);
    float reprojectionRoughness = saturate(materialTexture.SampleLevel(linearSampler, historyUv, 0).y);
    float normalRejectionWeight = lerp(0.65, 1.0, pow(saturate(dot(reprojectionNormal, normal)), 8.0));
    float materialRejectionWeight = lerp(0.75, 1.0, exp(-abs(reprojectionRoughness - roughness) * 6.0));

    float3 mean = momentWeightSum > 0.0001 ? moment1 / momentWeightSum : RGBToYCoCg(current);
    float3 variance = momentWeightSum > 0.0001 ? max(moment2 / momentWeightSum - mean * mean, 0.0.xxx) : 0.0.xxx;
    float3 sigma = sqrt(variance);
    float3 currentYCoCg = RGBToYCoCg(current);
    float gamma = lerp(0.85, 1.65, roughness);
    float3 varianceMin = mean - gamma * sigma;
    float3 varianceMax = mean + gamma * sigma;

    if (momentWeightSum <= 0.0001)
    {
        neighborhoodMin = currentYCoCg;
        neighborhoodMax = currentYCoCg;
    }

    float3 clipMin = min(max(neighborhoodMin, varianceMin), currentYCoCg);
    float3 clipMax = max(min(neighborhoodMax, varianceMax), currentYCoCg);
    float3 historyYCoCg = RGBToYCoCg(history);
    float enoughSamplesForClamp = validSampleCount >= 5.0 ? 1.0 : 0.0;
    float3 clippedHistoryYCoCg = (momentWeightSum > 0.0001 && enoughSamplesForClamp > 0.0)
        ? ClipToBox(historyYCoCg, currentYCoCg, clipMin, clipMax)
        : historyYCoCg;
    float3 clippedHistory = max(YCoCgToRGB(clippedHistoryYCoCg), 0.0.xxx);

    float historyClipAmount = length(historyYCoCg - clippedHistoryYCoCg) / max(length(historyYCoCg), 0.001);
    float clipWeight = 1.0 - saturate(historyClipAmount * 0.75);
    float velocityPixels = length(motion * float2(targetSize));
    float velocityWeight = 1.0 - smoothstep(16.0, 96.0, velocityPixels);
    float noSignal = (currentEnergy <= 0.00002 || validSampleCount < 2.0) ? 1.0 : 0.0;
    float historyEnergy = Luma(history);
    float darkOutlier = (currentEnergy < historyEnergy * 0.72 && validSampleCount < 8.0) ? 1.0 : 0.0;
    float lowConfidence = 1.0 - saturate(validSampleCount / 12.0);
    float stability = saturate(params1.x);
    float maxHistoryWeight = lerp(0.94, 0.992, stability) * lerp(0.985, 1.0, roughness);
    float historyWeight = params0.y * insideHistory;
    historyWeight *= predictedDepthWeight * lerp(motionAgreementWeight, 1.0, 0.35);
    historyWeight *= normalRejectionWeight * materialRejectionWeight * clipWeight * velocityWeight;
    historyWeight *= maxHistoryWeight;
    float stableHistory = params0.y * insideHistory * predictedDepthWeight * velocityWeight;
    historyWeight = max(historyWeight, noSignal * stableHistory * 0.992);
    historyWeight = max(historyWeight, darkOutlier * stableHistory * 0.985);
    historyWeight = max(historyWeight, lowConfidence * stableHistory * lerp(0.94, 0.985, stability));
    historyWeight = saturate(historyWeight);

    float3 denoised = BlendHdr(current, clippedHistory, historyWeight);

    outputTexture[pixel] = float4(max(denoised, 0.0.xxx), 0.0);
    historyOutputTexture[pixel] = float4(max(denoised, 0.0.xxx), depth);
}
