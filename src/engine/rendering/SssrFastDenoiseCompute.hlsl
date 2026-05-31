cbuffer SssrComputeConstants : register(b0)
{
    uint2 sourceSize;
    uint2 targetSize;
    float2 invSourceSize;
    float2 invTargetSize;
    float4 params0; // x: frame index, y: history valid, z: input scale, w: unused
    float4 params1; // x: temporal stability, y: roughness threshold, zw: unused
    float4x4 currentToPreviousClip;
    float4x4 unusedMatrix;
};

Texture2D<float4> rawRadianceTexture : register(t0);
Texture2D<float4> historyTexture : register(t1);
Texture2D<float4> normalTexture : register(t2);
Texture2D<float4> materialTexture : register(t3);
Texture2D<float> depthTexture : register(t4);
Texture2D<float2> motionTexture : register(t5);
Texture2D<float2> historyMetadataTexture : register(t6);

RWTexture2D<float4> outputTexture : register(u0);
RWTexture2D<float4> historyOutputTexture : register(u1);
RWTexture2D<float2> historyMetadataOutputTexture : register(u2);

SamplerState linearSampler : register(s0);

static const float3 kLumaWeights = float3(0.2126, 0.7152, 0.0722);
static const uint kGroupSize = 8;
static const uint kFilterRadius = 1;
static const uint kSharedTileSize = kGroupSize + kFilterRadius * 2;
static const uint kSharedTileTexelCount = kSharedTileSize * kSharedTileSize;
static const float kSignalThreshold = 0.00002;
static const uint kSpatialTapCount = 9;

static const int2 kSpatialOffsets[kSpatialTapCount] =
{
    int2(0, 0),
    int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1),
    int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1)
};

groupshared float3 sharedRaw[kSharedTileTexelCount];
groupshared float sharedDepth[kSharedTileTexelCount];
groupshared float3 sharedNormal[kSharedTileTexelCount];
groupshared float sharedRoughness[kSharedTileTexelCount];
groupshared uint sharedTileHasReflectiveSurface;

struct SpatialAccum
{
    float3 sum;
    float weightSum;
    float3 moment1;
    float3 moment2;
    float momentWeightSum;
    float3 neighborhoodMin;
    float3 neighborhoodMax;
    float validSampleCount;
    float closestDepth;
    int2 closestDepthOffset;
};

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

bool IsInsideUv(float2 uv)
{
    return all(uv > 0.0.xx) && all(uv < 1.0.xx);
}

float BilateralDepthWeight(float sampleDepth, float centerDepth)
{
    return rcp(1.0 + abs(sampleDepth - centerDepth) * 96.0);
}

float BilateralNormalWeight(float3 sampleNormal, float3 centerNormal)
{
    float n = saturate(dot(sampleNormal, centerNormal));
    float n2 = n * n;
    float n4 = n2 * n2;
    return n4 * n4 * n2;
}

float BilateralRoughnessWeight(float sampleRoughness, float centerRoughness)
{
    return rcp(1.0 + abs(sampleRoughness - centerRoughness) * 14.0);
}

float SpatialDistanceWeight(int2 offset)
{
    float distanceSq = dot(float2(offset), float2(offset));
    return rcp(1.0 + distanceSq * 0.42);
}

float HistoryDistanceWeight(int2 offset)
{
    float distanceSq = dot(float2(offset), float2(offset));
    return rcp(1.0 + distanceSq * 0.95);
}

float ExtractRoughness(float4 materialData)
{
    return saturate(params0.z >= 0.75 ? materialData.y : materialData.x);
}

float LoadRoughness(int2 pixel)
{
    return ExtractRoughness(materialTexture.Load(int3(pixel, 0)));
}

float SampleRoughness(float2 uv)
{
    return ExtractRoughness(materialTexture.SampleLevel(linearSampler, uv, 0));
}

void ProjectPreviousClip(float2 uv, float depth, out float2 previousUv, out float previousDepth)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float4 previousClip = mul(currentToPreviousClip, float4(ndc, depth, 1.0));
    float invW = rcp(max(abs(previousClip.w), 0.0001));
    float3 previousNdc = previousClip.xyz * invW;
    previousUv = float2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
    previousDepth = previousNdc.z;
}

void AccumulateSpatialSample(
    int2 offset,
    uint2 centerSharedPixel,
    float centerDepth,
    float3 centerNormal,
    float centerRoughness,
    inout SpatialAccum accum)
{
    uint sampleIndex = SharedIndex(uint2(int2(centerSharedPixel) + offset));
    float sampleDepth = sharedDepth[sampleIndex];
    if (sampleDepth > accum.closestDepth)
    {
        accum.closestDepth = sampleDepth;
        accum.closestDepthOffset = offset;
    }

    float3 sampleRaw = sharedRaw[sampleIndex];
    float sampleEnergy = Luma(sampleRaw);
    [branch]
    if (sampleEnergy <= kSignalThreshold)
    {
        return;
    }

    float3 sampleNormal = sharedNormal[sampleIndex];
    float sampleRoughness = sharedRoughness[sampleIndex];
    float depthWeight = BilateralDepthWeight(sampleDepth, centerDepth);
    float normalWeight = BilateralNormalWeight(sampleNormal, centerNormal);
    float roughnessWeight = BilateralRoughnessWeight(sampleRoughness, centerRoughness);
    float kernelWeight = (offset.x == 0 && offset.y == 0) ? 4.00 : SpatialDistanceWeight(offset);
    float geometryWeight = depthWeight * normalWeight * roughnessWeight * kernelWeight;
    float weight = geometryWeight;

    accum.sum += sampleRaw * weight;
    accum.weightSum += weight;
    accum.validSampleCount += depthWeight * normalWeight;

    float3 sampleYCoCg = RGBToYCoCg(sampleRaw);
    accum.moment1 += sampleYCoCg * weight;
    accum.moment2 += sampleYCoCg * sampleYCoCg * weight;
    accum.momentWeightSum += weight;
    accum.neighborhoodMin = min(accum.neighborhoodMin, sampleYCoCg);
    accum.neighborhoodMax = max(accum.neighborhoodMax, sampleYCoCg);
}

void AccumulateHistorySample(
    float2 sampleUv,
    float predictedHistoryDepth,
    int2 offset,
    inout float3 historyAccum,
    inout float historyDepthAccum,
    inout float historyWeightSum)
{
    float4 sampleHistory = historyTexture.SampleLevel(linearSampler, sampleUv, 0);
    float depthWeight = BilateralDepthWeight(sampleHistory.a, predictedHistoryDepth);
    float weight = depthWeight * HistoryDistanceWeight(offset);
    historyAccum += max(sampleHistory.rgb, 0.0.xxx) * weight;
    historyDepthAccum += sampleHistory.a * weight;
    historyWeightSum += weight;
}

void ResolveHistory(
    float2 historyUv,
    float insideHistory,
    float predictedHistoryDepth,
    out float3 history,
    out float historyDepth,
    out float historyVariance,
    out float historySampleCount,
    out float historyWeightSum)
{
    float3 historyAccum = 0.0.xxx;
    float historyDepthAccum = 0.0;
    historyWeightSum = 0.0;
    bool canUseHistory = (params0.y > 0.0 && insideHistory > 0.0);

    [branch]
    if (canUseHistory)
    {
        AccumulateHistorySample(historyUv, predictedHistoryDepth, int2(0, 0), historyAccum, historyDepthAccum, historyWeightSum);
        AccumulateHistorySample(historyUv + float2(1.0, 0.0) * invTargetSize, predictedHistoryDepth, int2(1, 0), historyAccum, historyDepthAccum, historyWeightSum);
        AccumulateHistorySample(historyUv + float2(-1.0, 0.0) * invTargetSize, predictedHistoryDepth, int2(-1, 0), historyAccum, historyDepthAccum, historyWeightSum);
        AccumulateHistorySample(historyUv + float2(0.0, 1.0) * invTargetSize, predictedHistoryDepth, int2(0, 1), historyAccum, historyDepthAccum, historyWeightSum);
        AccumulateHistorySample(historyUv + float2(0.0, -1.0) * invTargetSize, predictedHistoryDepth, int2(0, -1), historyAccum, historyDepthAccum, historyWeightSum);
    }

    bool hasHistory = historyWeightSum > 0.0001;
    float invHistoryWeight = hasHistory ? rcp(historyWeightSum) : 0.0;
    history = hasHistory ? historyAccum * invHistoryWeight : 0.0.xxx;
    historyDepth = hasHistory ? historyDepthAccum * invHistoryWeight : 0.0;
    float2 centerMetadata = canUseHistory ? historyMetadataTexture.SampleLevel(linearSampler, historyUv, 0) : float2(1.0, 0.0);
    historyVariance = hasHistory ? centerMetadata.x : 1.0;
    historySampleCount = hasHistory ? centerMetadata.y : 0.0;
}

[numthreads(8, 8, 1)]
void main(
    uint3 dispatchThreadId : SV_DispatchThreadID,
    uint3 groupThreadId : SV_GroupThreadID,
    uint3 groupId : SV_GroupID)
{
    uint localThreadIndex = groupThreadId.y * kGroupSize + groupThreadId.x;
    int2 sharedBasePixel = int2(groupId.xy) * int(kGroupSize) - int(kFilterRadius);
    if (localThreadIndex == 0)
    {
        sharedTileHasReflectiveSurface = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    for (uint sharedTexel = localThreadIndex; sharedTexel < kSharedTileTexelCount; sharedTexel += kGroupSize * kGroupSize)
    {
        uint2 sharedPixel = uint2(sharedTexel % kSharedTileSize, sharedTexel / kSharedTileSize);
        int2 sourcePixel = ClampPixel(sharedBasePixel + int2(sharedPixel));
        float3 encodedNormal = normalTexture.Load(int3(sourcePixel, 0)).xyz;

        sharedRaw[sharedTexel] = max(rawRadianceTexture.Load(int3(sourcePixel, 0)).rgb, 0.0.xxx);
        sharedDepth[sharedTexel] = depthTexture.Load(int3(sourcePixel, 0));
        sharedNormal[sharedTexel] = normalize(encodedNormal * 2.0 - 1.0);
        sharedRoughness[sharedTexel] = LoadRoughness(sourcePixel);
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
    float roughness = sharedRoughness[centerSharedIndex];
    float roughnessThreshold = saturate(params1.y);

    if (depth > 0.00001 && roughness <= roughnessThreshold)
    {
        InterlockedOr(sharedTileHasReflectiveSurface, 1);
    }
    GroupMemoryBarrierWithGroupSync();

    if (sharedTileHasReflectiveSurface == 0)
    {
        outputTexture[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        historyOutputTexture[pixel] = float4(0.0, 0.0, 0.0, depth);
        historyMetadataOutputTexture[pixel] = float2(1.0, 0.0);
        return;
    }

    if (depth <= 0.00001)
    {
        outputTexture[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        historyOutputTexture[pixel] = float4(0.0, 0.0, 0.0, depth);
        historyMetadataOutputTexture[pixel] = float2(1.0, 0.0);
        return;
    }
    if (roughness > roughnessThreshold)
    {
        outputTexture[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        historyOutputTexture[pixel] = float4(0.0, 0.0, 0.0, depth);
        historyMetadataOutputTexture[pixel] = float2(1.0, 0.0);
        return;
    }

    float3 normal = sharedNormal[centerSharedIndex];
    float3 raw = sharedRaw[centerSharedIndex];
    float2 uv = (float2(dispatchThreadId.xy) + 0.5) * invTargetSize;

    SpatialAccum accum;
    accum.sum = 0.0.xxx;
    accum.weightSum = 0.0;
    accum.moment1 = 0.0.xxx;
    accum.moment2 = 0.0.xxx;
    accum.momentWeightSum = 0.0;
    accum.neighborhoodMin = 1e20.xxx;
    accum.neighborhoodMax = -1e20.xxx;
    accum.validSampleCount = 0.0;
    accum.closestDepth = -1.0;
    accum.closestDepthOffset = int2(0, 0);

    [unroll]
    for (uint tap = 0; tap < kSpatialTapCount; ++tap)
    {
        AccumulateSpatialSample(kSpatialOffsets[tap], centerSharedPixel, depth, normal, roughness, accum);
    }

    float2 predictedHistoryUv;
    float predictedHistoryDepth;
    ProjectPreviousClip(uv, depth, predictedHistoryUv, predictedHistoryDepth);

    float2 motion = motionTexture.Load(int3(ClampPixel(pixel + accum.closestDepthOffset), 0));
    float2 historyUv = uv + motion;
    float insideHistory = IsInsideUv(historyUv) ? 1.0 : 0.0;

    float3 history;
    float historyDepth;
    float historyVariance;
    float historySampleCount;
    float historySampleWeight;
    ResolveHistory(historyUv, insideHistory, predictedHistoryDepth, history, historyDepth, historyVariance, historySampleCount, historySampleWeight);

    float3 spatial = accum.weightSum > 0.0001 ? accum.sum / accum.weightSum : raw;
    float sampleConfidence = saturate(accum.validSampleCount / 8.0);
    float varianceWarmupWeight = smoothstep(0.10, 0.45, historyVariance);
    float rawDetailWeight = sampleConfidence * (1.0 - varianceWarmupWeight) * lerp(0.20, 0.40, roughness);
    float3 current = accum.weightSum > 0.0001 ? lerp(spatial, raw, rawDetailWeight) : raw;

    bool hasMoments = accum.momentWeightSum > 0.0001;
    float invMomentWeight = hasMoments ? rcp(accum.momentWeightSum) : 0.0;
    float3 mean = hasMoments ? accum.moment1 * invMomentWeight : RGBToYCoCg(current);
    float3 variance = hasMoments ? max(accum.moment2 * invMomentWeight - mean * mean, 0.0.xxx) : 0.0.xxx;
    float3 sigma = sqrt(variance);
    float stability = saturate(params1.x);
    float stabilityClipScale = lerp(0.35, 1.0, stability);

    if (hasMoments)
    {
        float3 supportAverage = max(YCoCgToRGB(mean), 0.0.xxx);
        float supportEnergy = Luma(supportAverage);
        float supportSigmaEnergy = max(sigma.x * 2.0, 0.0001);
        float glossyWeight = smoothstep(0.01, 0.18, roughness);
        float spatialSparseWeight = saturate((6.0 - accum.validSampleCount) / 6.0);
        float temporalWarmupWeight = 1.0 - saturate(historySampleCount / lerp(4.0, 10.0, roughness));
        float sparseWeight = max(spatialSparseWeight, max(temporalWarmupWeight, varianceWarmupWeight));
        float averageBlend = saturate(glossyWeight * max(sparseWeight * rcp(historySampleCount + 1.0), varianceWarmupWeight * 0.06));

        current = lerp(current, supportAverage, averageBlend);

        float3 currentSupportYCoCg = RGBToYCoCg(current);
        float3 colorStd = max(sigma * lerp(0.95, 1.30, roughness) * stabilityClipScale, 0.00008.xxx);
        float3 radianceMin = mean - colorStd * lerp(1.45, 2.35, roughness);
        float3 radianceMax = mean + colorStd * lerp(1.15, 1.70, roughness);
        float3 clippedCurrent = max(YCoCgToRGB(clamp(currentSupportYCoCg, radianceMin, radianceMax)), 0.0.xxx);
        float outlierEnergy = smoothstep(
            supportEnergy + supportSigmaEnergy * lerp(0.90, 1.35, roughness) + 0.0001,
            supportEnergy + supportSigmaEnergy * lerp(1.45, 2.20, roughness) + 0.0001,
            Luma(current));
        current = lerp(current, clippedCurrent, glossyWeight * max(sparseWeight * 0.60, varianceWarmupWeight * 0.45) * outlierEnergy);
    }
    float currentEnergy = Luma(current);

    float2 targetSizeF = float2(targetSize);
    float historyUvErrorPixels = length((historyUv - predictedHistoryUv) * targetSizeF);
    float predictedDepthWeight = BilateralDepthWeight(historyDepth, predictedHistoryDepth);
    float motionAgreementWeight = rcp(1.0 + historyUvErrorPixels * 0.45);

    float normalRejectionWeight = 1.0;
    float materialRejectionWeight = 1.0;
    [branch]
    if (params0.y > 0.0 && insideHistory > 0.0 && historySampleWeight > 0.0001)
    {
        float3 reprojectionNormal = normalize(normalTexture.SampleLevel(linearSampler, historyUv, 0).xyz * 2.0 - 1.0);
        float reprojectionRoughness = SampleRoughness(historyUv);
        float reprojectionNormalDot = saturate(dot(reprojectionNormal, normal));
        float normalDot2 = reprojectionNormalDot * reprojectionNormalDot;
        float normalDot4 = normalDot2 * normalDot2;
        normalRejectionWeight = lerp(0.58, 1.0, normalDot4 * normalDot4);
        materialRejectionWeight = lerp(0.70, 1.0, rcp(1.0 + abs(reprojectionRoughness - roughness) * 7.0));
    }

    float3 currentYCoCg = RGBToYCoCg(current);
    float gamma = lerp(1.05, 1.80, roughness) * stabilityClipScale;
    float3 varianceMin = mean - gamma * sigma;
    float3 varianceMax = mean + gamma * sigma;

    if (!hasMoments)
    {
        accum.neighborhoodMin = currentYCoCg;
        accum.neighborhoodMax = currentYCoCg;
    }

    float3 clipMin = min(max(accum.neighborhoodMin, varianceMin), currentYCoCg);
    float3 clipMax = max(min(accum.neighborhoodMax, varianceMax), currentYCoCg);
    float3 historyYCoCg = RGBToYCoCg(history);
    bool enoughSamplesForClamp = accum.validSampleCount >= 5.0;
    float3 clippedHistoryYCoCg = (hasMoments && enoughSamplesForClamp)
        ? ClipToBox(historyYCoCg, currentYCoCg, clipMin, clipMax)
        : historyYCoCg;
    float3 clippedHistory = max(YCoCgToRGB(clippedHistoryYCoCg), 0.0.xxx);

    float historyClipAmount = length(historyYCoCg - clippedHistoryYCoCg) / max(length(historyYCoCg), 0.001);
    float clipWeight = lerp(1.0, 1.0 - saturate(historyClipAmount * 0.70), sampleConfidence);
    float velocityPixels = length(motion * targetSizeF);
    float velocityWeight = 1.0 - smoothstep(18.0, 96.0, velocityPixels);
    float noSignal = (currentEnergy <= kSignalThreshold || accum.validSampleCount < 1.0) ? 1.0 : 0.0;
    float historyEnergy = Luma(history);
    float darkOutlier = (currentEnergy < historyEnergy * 0.72 && accum.validSampleCount < 5.0) ? 1.0 : 0.0;
    float brightOutlier = (currentEnergy > historyEnergy * 2.00 && accum.validSampleCount < 5.0) ? 1.0 : 0.0;
    float lowConfidence = 1.0 - sampleConfidence;
    float maxHistoryWeight = lerp(0.18, 0.99, stability) * lerp(0.92, 1.0, roughness);
    float sampleCountWeight = saturate((historySampleCount + 1.0) / lerp(3.0, 8.0, roughness));

    float historyPresence = params0.y * insideHistory;
    float historyWeight = historyPresence;
    historyWeight *= predictedDepthWeight * lerp(motionAgreementWeight, 1.0, 0.35);
    historyWeight *= normalRejectionWeight * materialRejectionWeight * clipWeight * velocityWeight;
    historyWeight *= lerp(0.90, 1.0, sampleCountWeight);
    historyWeight *= maxHistoryWeight;

    float stableHistory = historyPresence * predictedDepthWeight * velocityWeight;
    historyWeight = max(historyWeight, noSignal * stableHistory * lerp(0.25, 0.995, stability));
    historyWeight = max(historyWeight, darkOutlier * stableHistory * lerp(0.20, 0.985, stability));
    historyWeight = max(historyWeight, brightOutlier * stableHistory * lerp(0.15, 0.975, stability));
    historyWeight = max(historyWeight, lowConfidence * stableHistory * lerp(0.15, 0.99, stability));
    historyWeight = saturate(historyWeight);

    float3 denoised = BlendHdr(current, clippedHistory, historyWeight);
    float metadataHistoryWeight = historyPresence * predictedDepthWeight * normalRejectionWeight * materialRejectionWeight * velocityWeight;
    float relativeTemporalVariance = Luma(abs(current - clippedHistory)) / max(max(currentEnergy, Luma(clippedHistory)), 0.001);
    float maxSampleCount = max(1.0, lerp(1.0, 24.0, stability) * lerp(0.75, 1.35, roughness));
    float newSampleCount = min(historySampleCount * saturate(metadataHistoryWeight) + 1.0, maxSampleCount);
    float varianceHistoryBlend = saturate((newSampleCount - 1.0) / newSampleCount);
    float newHistoryVariance = lerp(relativeTemporalVariance, historyVariance, varianceHistoryBlend);

    float3 denoisedNonNegative = max(denoised, 0.0.xxx);
    outputTexture[pixel] = float4(denoisedNonNegative, 0.0);
    historyOutputTexture[pixel] = float4(denoisedNonNegative, depth);
    historyMetadataOutputTexture[pixel] = float2(saturate(newHistoryVariance), newSampleCount);
}
