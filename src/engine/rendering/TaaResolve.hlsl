struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

cbuffer TaaConstants : register(b0)
{
    float2 invRenderSize;
    float2 renderSize;
    float2 currentJitterPixels;
    float2 previousJitterPixels;
    float historyWeight;
    float clampGamma;
    float motionRejectionPixels;
    float depthRejection;
    float sharpness;
    uint historyValid;
    float2 padding;
    float4x4 inverseViewProjUnjittered;
    float4x4 previousViewProjUnjittered;
    float4 cameraPosition;
};

Texture2D currentColorTex : register(t0);
Texture2D historyColorTex : register(t1);
Texture2D motionTex : register(t2);
Texture2D currentDepthTex : register(t3);

SamplerState linearClampSampler : register(s0);
SamplerState pointClampSampler : register(s1);

float3 RGBToYCoCg(float3 color)
{
    float y = dot(color, float3(0.25, 0.5, 0.25));
    float co = color.r - color.b;
    float cg = color.g - 0.5 * (color.r + color.b);
    return float3(y, co, cg);
}

float3 YCoCgToRGB(float3 ycocg)
{
    float y = ycocg.x;
    float co = ycocg.y;
    float cg = ycocg.z;
    float r = y + 0.5 * co - 0.5 * cg;
    float g = y + 0.5 * cg;
    float b = y - 0.5 * co - 0.5 * cg;
    return float3(r, g, b);
}

float Luma(float3 color)
{
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

float3 SampleCurrentPoint(float2 uv, int2 offsetPixels)
{
    float2 offsetUv = uv + float2(offsetPixels) * invRenderSize;
    return currentColorTex.SampleLevel(pointClampSampler, saturate(offsetUv), 0.0).rgb;
}

float3 SampleCurrentReconstructed(float2 uv)
{
    float3 sum = 0.0.xxx;
    float weightSum = 0.0;

    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const float2 sampleOffsetPixels = float2(x, y);
            const float2 sampleToPixelCenter = sampleOffsetPixels - currentJitterPixels;
            const float weight = exp(-2.29 * dot(sampleToPixelCenter, sampleToPixelCenter));
            sum += max(SampleCurrentPoint(uv, int2(x, y)), 0.0.xxx) * weight;
            weightSum += weight;
        }
    }

    return sum / max(weightSum, 1e-4);
}

float SampleDepthPoint(float2 uv, int2 offsetPixels)
{
    float2 offsetUv = uv + float2(offsetPixels) * invRenderSize;
    return currentDepthTex.SampleLevel(pointClampSampler, saturate(offsetUv), 0.0).r;
}

float2 SampleMotionPoint(float2 uv, int2 offsetPixels)
{
    float2 offsetUv = uv + float2(offsetPixels) * invRenderSize;
    return motionTex.SampleLevel(pointClampSampler, saturate(offsetUv), 0.0).rg;
}

float2 ComputeSkyMotion(float2 uv)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float4 currentFarWorld = mul(inverseViewProjUnjittered, float4(ndc, 0.0, 1.0));
    float3 currentFarPosition = currentFarWorld.xyz / max(abs(currentFarWorld.w), 0.0001);
    float3 worldDirection = normalize(currentFarPosition - cameraPosition.xyz);
    float4 previousClip = mul(previousViewProjUnjittered, float4(worldDirection, 0.0));
    float invW = rcp(max(abs(previousClip.w), 0.0001));
    float2 previousNdc = previousClip.xy * invW;
    float2 previousUv = float2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
    return previousUv - uv;
}

float3 ClipHistoryToBox(float3 historyYCoCg, float3 currentYCoCg, float3 boxMin, float3 boxMax)
{
    float3 historyDirection = historyYCoCg - currentYCoCg;
    float clipT = 1.0;

    [unroll]
    for (int axis = 0; axis < 3; ++axis)
    {
        if (historyDirection[axis] > 0.0)
        {
            clipT = min(clipT, (boxMax[axis] - currentYCoCg[axis]) / historyDirection[axis]);
        }
        else if (historyDirection[axis] < 0.0)
        {
            clipT = min(clipT, (boxMin[axis] - currentYCoCg[axis]) / historyDirection[axis]);
        }
    }

    return currentYCoCg + historyDirection * saturate(clipT);
}

float3 BlendHdrWithLumaWeight(float3 currentColor, float3 historyColor, float accumulation)
{
    const float currentWeight = rcp(1.0 + max(Luma(currentColor), 0.0));
    const float historyWeightValue = rcp(1.0 + max(Luma(historyColor), 0.0));
    const float3 weightedCurrent = currentColor * currentWeight;
    const float3 weightedHistory = historyColor * historyWeightValue;
    const float resolvedWeight = lerp(currentWeight, historyWeightValue, accumulation);
    return lerp(weightedCurrent, weightedHistory, accumulation) / max(resolvedWeight, 1e-4);
}

float4 main(VSOutput input) : SV_Target0
{
    const float2 uv = saturate(input.uv);
    const float3 currentColor = max(SampleCurrentReconstructed(uv), 0.0.xxx);
    if (historyValid == 0u)
    {
        return float4(currentColor, 1.0);
    }

    float closestDepth = -1.0;
    float depthMin = 1.0;
    float depthMax = 0.0;
    int2 closestDepthOffset = int2(0, 0);

    float3 moment1 = 0.0.xxx;
    float3 moment2 = 0.0.xxx;
    float3 neighborhoodMin = 1e20.xxx;
    float3 neighborhoodMax = -1e20.xxx;

    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const int2 offset = int2(x, y);
            const float3 neighborhoodColor = RGBToYCoCg(max(SampleCurrentPoint(uv, offset), 0.0.xxx));
            moment1 += neighborhoodColor;
            moment2 += neighborhoodColor * neighborhoodColor;
            neighborhoodMin = min(neighborhoodMin, neighborhoodColor);
            neighborhoodMax = max(neighborhoodMax, neighborhoodColor);

            const float depth = SampleDepthPoint(uv, offset);
            depthMin = min(depthMin, depth);
            depthMax = max(depthMax, depth);
            if (depth > closestDepth)
            {
                closestDepth = depth;
                closestDepthOffset = offset;
            }
        }
    }

    const float2 motion = closestDepth <= 0.00001
        ? ComputeSkyMotion(uv)
        : SampleMotionPoint(uv, closestDepthOffset);
    const float2 historyUv = uv + motion;
    const float2 historyClamp = step(0.0.xx, historyUv) * step(historyUv, 1.0.xx);
    if (historyClamp.x * historyClamp.y <= 0.0)
    {
        return float4(currentColor, 1.0);
    }

    const float3 unclippedHistoryColor = max(historyColorTex.SampleLevel(linearClampSampler, historyUv, 0.0).rgb, 0.0.xxx);
    float3 historyColor = unclippedHistoryColor;

    // Clip, rather than directly clamp, so constrained history keeps its hue
    // along the current-to-history line instead of collecting in box corners.
    const float3 mean = moment1 / 9.0;
    const float3 variance = max(moment2 / 9.0 - mean * mean, 0.0.xxx);
    const float3 sigma = sqrt(variance);
    const float3 varianceMin = mean - clampGamma * sigma;
    const float3 varianceMax = mean + clampGamma * sigma;
    const float3 currentYCoCg = RGBToYCoCg(currentColor);
    const float3 clipMin = min(max(neighborhoodMin, varianceMin), currentYCoCg);
    const float3 clipMax = max(min(neighborhoodMax, varianceMax), currentYCoCg);
    const float3 historyYCoCg = RGBToYCoCg(historyColor);
    const float3 clippedHistoryYCoCg = ClipHistoryToBox(historyYCoCg, currentYCoCg, clipMin, clipMax);
    historyColor = max(YCoCgToRGB(clippedHistoryYCoCg), 0.0.xxx);

    const float historyClipAmount = length(historyYCoCg - clippedHistoryYCoCg) / max(length(historyYCoCg), 1e-3);
    const float depthDiscontinuity = depthMax - depthMin;
    const float velocityPixels = length(motion * renderSize);

    const float depthReject = saturate(depthDiscontinuity / max(depthRejection * 4.0, 1e-6));
    const float motionReject = saturate(velocityPixels / max(motionRejectionPixels, 1.0));
    const float clipReject = saturate(historyClipAmount);
    const float rejection = saturate(max(max(depthReject, motionReject), clipReject));

    const float currentDeviation = max(
        max(
            abs(currentYCoCg.x - mean.x) / max(sigma.x, 1e-3),
            abs(currentYCoCg.y - mean.y) / max(sigma.y, 1e-3)),
        abs(currentYCoCg.z - mean.z) / max(sigma.z, 1e-3));
    const float outlierDampening = smoothstep(0.5, 2.0, currentDeviation) * (1.0 - motionReject);
    const float accumulation = saturate(lerp(
        historyWeight * (1.0 - rejection),
        max(historyWeight * (1.0 - rejection), historyWeight),
        outlierDampening));
    float3 resolved = BlendHdrWithLumaWeight(currentColor, historyColor, accumulation);

    if (sharpness > 0.0)
    {
        const float3 n0 = SampleCurrentPoint(uv, int2(1, 0));
        const float3 n1 = SampleCurrentPoint(uv, int2(-1, 0));
        const float3 n2 = SampleCurrentPoint(uv, int2(0, 1));
        const float3 n3 = SampleCurrentPoint(uv, int2(0, -1));
        const float3 blurred = 0.2 * (currentColor + n0 + n1 + n2 + n3);
        resolved += (currentColor - blurred) * sharpness;
    }

    return float4(max(resolved, 0.0.xxx), 1.0);
}
