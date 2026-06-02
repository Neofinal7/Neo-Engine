struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

struct ResolveOutput
{
    float4 color : SV_Target0;
    float4 metadata : SV_Target1;
    float depthHistory : SV_Target2;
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
Texture2D historyMetadataTex : register(t4);
Texture2D previousDepthTex : register(t5);

SamplerState linearClampSampler : register(s0);
SamplerState pointClampSampler : register(s1);

static const float kHistoryFrames = 32.0;
static const float kMinConfidence = 1.0 / kHistoryFrames;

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
    // The scene color texture has already been rasterized with the jittered
    // projection. Sample its integer pixel neighborhood directly. Applying
    // currentJitterPixels to the lookup again misaligns color against the
    // depth and motion neighborhoods used by this resolve.
    const float2 offsetUv = saturate(uv + float2(offsetPixels) * invRenderSize);
    return currentColorTex.SampleLevel(pointClampSampler, offsetUv, 0.0).rgb;
}

float2 OffsetUv(float2 uv, int2 offsetPixels)
{
    return saturate(uv + float2(offsetPixels) * invRenderSize);
}

float3 SampleCatmullRom5Tap(Texture2D tex, float2 uv)
{
    const float2 samplePos = uv * renderSize;
    const float2 centerPos = floor(samplePos - 0.5) + 0.5;
    const float2 f = samplePos - centerPos;

    const float2 f2 = f * f;
    const float2 f3 = f2 * f;

    const float2 w0 = -0.5 * f3 + f2 - 0.5 * f;
    const float2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    const float2 w2 = -1.5 * f3 + 2.0 * f2 + 0.5 * f;
    const float2 w3 = 0.5 * f3 - 0.5 * f2;

    const float2 w12 = w1 + w2;
    const float2 invW12 = rcp(max(w12, 1e-5.xx));

    const float2 uv0 = saturate((centerPos - 1.0) * invRenderSize);
    const float2 uv3 = saturate((centerPos + 2.0) * invRenderSize);
    const float2 uv12 = saturate((centerPos + w2 * invW12) * invRenderSize);

    float3 sum = 0.0.xxx;
    sum += tex.SampleLevel(linearClampSampler, float2(uv12.x, uv0.y), 0.0).rgb * (w12.x * w0.y);
    sum += tex.SampleLevel(linearClampSampler, float2(uv0.x, uv12.y), 0.0).rgb * (w0.x * w12.y);
    sum += tex.SampleLevel(linearClampSampler, uv12, 0.0).rgb * (w12.x * w12.y);
    sum += tex.SampleLevel(linearClampSampler, float2(uv3.x, uv12.y), 0.0).rgb * (w3.x * w12.y);
    sum += tex.SampleLevel(linearClampSampler, float2(uv12.x, uv3.y), 0.0).rgb * (w12.x * w3.y);
    return sum;
}

float ReconstructionWeight(float2 sampleOffsetPixels)
{
    // Karis temporal supersampling uses a Gaussian fit to Blackman-Harris 3.3.
    return exp(-2.29 * dot(sampleOffsetPixels, sampleOffsetPixels));
}

float3 SampleCurrentReconstructed(float2 uv)
{
    float3 colorSum = 0.0.xxx;
    float weightSum = 0.0;

    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const int2 offset = int2(x, y);
            // A positive projection jitter shifts rasterized geometry by +jitter.
            // Therefore an input tap at `offset` represents an unjittered
            // location at `offset - jitter`.
            const float2 sampleOffset = float2(offset) - currentJitterPixels;
            const float weight = ReconstructionWeight(sampleOffset);
            colorSum += max(SampleCurrentPoint(uv, offset), 0.0.xxx) * weight;
            weightSum += weight;
        }
    }

    return colorSum / max(weightSum, 1e-5);
}

float SampleDepthPoint(float2 uv, int2 offsetPixels)
{
    return currentDepthTex.SampleLevel(pointClampSampler, OffsetUv(uv, offsetPixels), 0.0).r;
}

float4 SampleMotionPoint(float2 uv, int2 offsetPixels)
{
    return motionTex.SampleLevel(pointClampSampler, OffsetUv(uv, offsetPixels), 0.0);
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

ResolveOutput MakeResolveOutput(float3 color, float confidence, float historyLength, float lockStrength, float disocclusion)
{
    ResolveOutput output;
    output.color = float4(max(color, 0.0.xxx), 1.0);
    output.metadata = float4(
        saturate(confidence),
        saturate(historyLength),
        saturate(lockStrength),
        saturate(disocclusion));
    output.depthHistory = 0.0;
    return output;
}

ResolveOutput main(VSOutput input)
{
    const float2 uv = saturate(input.uv);
    const float3 currentColor = max(SampleCurrentReconstructed(uv), 0.0.xxx);
    const float currentDepth = SampleDepthPoint(uv, int2(0, 0));

    float depthMin = 1.0;
    float depthMax = 0.0;

    // Motion vectors are aliased at geometry silhouettes. Keep a dilated
    // velocity sample for the foremost surface in this 3x3 neighborhood.
    // The engine uses reverse-Z with a 0.0 depth clear, so the closest
    // surface is the sample with the greatest depth value.
    float closestDepth = currentDepth;
    float4 closestMotionSample = SampleMotionPoint(uv, int2(0, 0));

    float3 moment1 = 0.0.xxx;
    float3 moment2 = 0.0.xxx;
    float3 neighborhoodMin = 1e20.xxx;
    float3 neighborhoodMax = -1e20.xxx;
    float3 crossNeighborhoodMin = 1e20.xxx;
    float3 crossNeighborhoodMax = -1e20.xxx;
    float3 diagonalNeighborhoodMin = 1e20.xxx;
    float3 diagonalNeighborhoodMax = -1e20.xxx;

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
            if (abs(x) + abs(y) <= 1)
            {
                crossNeighborhoodMin = min(crossNeighborhoodMin, neighborhoodColor);
                crossNeighborhoodMax = max(crossNeighborhoodMax, neighborhoodColor);
            }
            if (abs(x) == abs(y))
            {
                diagonalNeighborhoodMin = min(diagonalNeighborhoodMin, neighborhoodColor);
                diagonalNeighborhoodMax = max(diagonalNeighborhoodMax, neighborhoodColor);
            }

            const float depth = SampleDepthPoint(uv, offset);
            depthMin = min(depthMin, depth);
            depthMax = max(depthMax, depth);
            if (depth > closestDepth)
            {
                closestDepth = depth;
                closestMotionSample = SampleMotionPoint(uv, offset);
            }
        }
    }
    neighborhoodMin = 0.5 * (crossNeighborhoodMin + diagonalNeighborhoodMin);
    neighborhoodMax = 0.5 * (crossNeighborhoodMax + diagonalNeighborhoodMax);

    // Use closest-depth dilation instead of the center texel. At a silhouette,
    // jitter can move the center texel between foreground and background on
    // alternating phases. Reprojecting the foremost surface prevents that
    // phase-dependent surface-identity flip from leaking into the TAA result.
    const bool hasSurfaceMotionSample = any(closestMotionSample != 0.0.xxxx);
    const float4 motionSample = hasSurfaceMotionSample
        ? closestMotionSample
        : float4(ComputeSkyMotion(uv), 0.0, currentDepth);
    const float2 motion = motionSample.xy;
    const float expectedPreviousDepth = motionSample.z;
    const float currentSurfaceDepth = motionSample.w;
    const float2 historyUv = uv + motion;
    const bool historyUvValid = all(historyUv >= 0.0.xx) && all(historyUv <= 1.0.xx);
    const bool hasHistory = historyValid != 0u && historyUvValid;
    const float previousExactDepth = hasHistory
        ? previousDepthTex.SampleLevel(pointClampSampler, historyUv, 0.0).r
        : 0.0;
    const float historyDepthMismatch = hasHistory
        ? abs(previousExactDepth - expectedPreviousDepth)
        : 1.0;
    const float historyDepthReject = hasHistory
        ? saturate(historyDepthMismatch / max(depthRejection, 1e-6))
        : 0.0;
    const float4 previousMetadata = hasHistory
        ? historyMetadataTex.SampleLevel(linearClampSampler, historyUv, 0.0)
        : 0.0.xxxx;
    const float prevConfidence = saturate(previousMetadata.x);
    const float prevHistoryLength = saturate(previousMetadata.y);
    const float prevLock = saturate(previousMetadata.z);
    const float prevDisocclusion = saturate(previousMetadata.w);

    const float3 mean = moment1 / 9.0;
    const float3 variance = max(moment2 / 9.0 - mean * mean, 0.0.xxx);
    const float3 sigma = sqrt(variance);
    const float3 currentYCoCg = RGBToYCoCg(currentColor);
    const float3 varianceMin = mean - clampGamma * sigma;
    const float3 varianceMax = mean + clampGamma * sigma;
    const float3 clipMin = min(max(neighborhoodMin, varianceMin), currentYCoCg);
    const float3 clipMax = max(min(neighborhoodMax, varianceMax), currentYCoCg);

    float3 historyColor = currentColor;
    float3 historyYCoCg = currentYCoCg;
    float3 clippedHistoryYCoCg = currentYCoCg;
    float historyClipAmount = 1.0;
    if (hasHistory)
    {
        historyColor = max(SampleCatmullRom5Tap(historyColorTex, historyUv), 0.0.xxx);
        historyYCoCg = RGBToYCoCg(historyColor);

        clippedHistoryYCoCg = ClipHistoryToBox(historyYCoCg, currentYCoCg, clipMin, clipMax);
        historyColor = max(YCoCgToRGB(clippedHistoryYCoCg), 0.0.xxx);
        historyClipAmount = length(historyYCoCg - clippedHistoryYCoCg) / max(length(historyYCoCg), 1e-3);
    }

    const float depthDiscontinuity = depthMax - depthMin;
    const float velocityPixels = length(motion * renderSize);
    const float depthEdge = saturate(depthDiscontinuity / max(depthRejection, 1e-6));
    const float motionReject = saturate(velocityPixels / max(motionRejectionPixels, 1.0));
    const float clipReject = saturate(historyClipAmount);

    const float lumaDifference = abs(Luma(currentColor) - Luma(historyColor)) / max(max(Luma(currentColor), Luma(historyColor)), 1.0);
    const float chromaDifference = length(currentYCoCg.yz - clippedHistoryYCoCg.yz);
    const float shadingReject = saturate(max(lumaDifference * 1.5, chromaDifference * 0.5));
    const float disocclusion = hasHistory
        ? saturate(max(max(clipReject, historyDepthReject), prevDisocclusion * 0.5))
        : 1.0;

    const float agreement = hasHistory
        ? saturate(1.0 - max(max(shadingReject, clipReject), historyDepthReject))
        : 0.0;
    const float stability = hasHistory
        ? saturate(1.0 - max(max(max(motionReject, shadingReject), historyDepthReject), depthEdge * clipReject))
        : 0.0;
    const float carriedHistory = prevConfidence * lerp(0.25, 1.0, prevHistoryLength);
    const float lockPreservation = prevLock * stability * agreement;

    float accumulation = historyWeight * carriedHistory * (1.0 - disocclusion);
    accumulation = max(accumulation, historyWeight * lockPreservation * (1.0 - disocclusion));
    accumulation *= lerp(1.0, 0.65, motionReject);
    accumulation = hasHistory ? saturate(accumulation) : 0.0;

    float3 resolved = hasHistory
        ? BlendHdrWithLumaWeight(currentColor, historyColor, accumulation)
        : currentColor;

    if (sharpness > 0.0)
    {
        const float3 neighborhoodMean = max(YCoCgToRGB(mean), 0.0.xxx);
        const float3 detail = resolved - neighborhoodMean;
        const float stableHistory = hasHistory ? saturate(accumulation * agreement * stability) : 0.0;
        const float edgeProtection = (1.0 - depthEdge) * (1.0 - disocclusion) * (1.0 - motionReject);
        const float sharpenAmount = sharpness * stableHistory * edgeProtection;
        const float3 sharpened = resolved + detail * sharpenAmount;
        resolved = max(YCoCgToRGB(ClipHistoryToBox(RGBToYCoCg(sharpened), currentYCoCg, clipMin, clipMax)), 0.0.xxx);
    }

    const float confidenceCandidate = saturate(max(agreement, stability * 0.75));
    float confidence = hasHistory
        ? saturate(max(confidenceCandidate, lerp(prevConfidence * 0.5, prevConfidence, lockPreservation)))
        : kMinConfidence;
    confidence *= 1.0 - disocclusion * 0.75;
    confidence = max(confidence, kMinConfidence * (1.0 - disocclusion));

    float historyLength = hasHistory && disocclusion < 0.35
        ? min(1.0, max(prevHistoryLength * (1.0 - prevDisocclusion), prevConfidence * 0.5) + rcp(kHistoryFrames))
        : (confidenceCandidate > 0.5 ? kMinConfidence : 0.0);

    const float lockAcquire = hasHistory
        ? smoothstep(0.72, 0.95, min(confidence, prevConfidence) * agreement * (1.0 - motionReject))
        : 0.0;
    const float lockRelease = saturate(max(disocclusion, motionReject));
    const float lockStrength = saturate(max(prevLock * (1.0 - lockRelease), lockAcquire * historyLength));

    ResolveOutput output = MakeResolveOutput(resolved, confidence, historyLength, lockStrength, disocclusion);
    output.depthHistory = currentSurfaceDepth;
    return output;
}
