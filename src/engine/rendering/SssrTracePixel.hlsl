#include "SssrCommon.hlsl"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float3 SampleSceneRadiance(float2 uv)
{
    return max(sceneColorTexture.SampleLevel(sceneSampler, uv, 0).rgb, 0.0.xxx);
}

int2 UvToScreenPixel(float2 uv)
{
    return clamp((int2)(uv * screenSize.xy), int2(0, 0), (int2)screenSize.xy - int2(1, 1));
}

float LoadDepthNearest(float2 uv)
{
    return depthTexture.Load(int3(UvToScreenPixel(uv), 0)).r;
}

bool TraceScreenSpaceRay(
    float2 startUv,
    float startDeviceDepth,
    float3 worldPos,
    float3 worldNormal,
    float3 worldRayDir,
    float maxDistance,
    float thickness,
    float stepStride,
    int maxSteps,
    float2 noise,
    out float2 hitUv,
    out float hitConfidence)
{
    hitUv = float2(0.0, 0.0);
    hitConfidence = 0.0;

    if (!IsInsideScreen(startUv))
    {
        return false;
    }

    float3 rayEnd = worldPos + worldRayDir * maxDistance;
    float4 startClip = mul(viewProj, float4(worldPos, 1.0));
    float4 endClip = mul(viewProj, float4(rayEnd, 1.0));
    float endDeviceDepth;
    float2 endUv = WorldToScreenUv(rayEnd, endDeviceDepth);
    float traceDistance = maxDistance;
    if (!IsInsideScreen(endUv))
    {
        float2 fullDeltaUv = endUv - startUv;
        float clipT = 1.0;
        if (endUv.x <= 0.001 && fullDeltaUv.x < -0.00001)
        {
            clipT = min(clipT, (0.001 - startUv.x) / fullDeltaUv.x);
        }
        if (endUv.x >= 0.999 && fullDeltaUv.x > 0.00001)
        {
            clipT = min(clipT, (0.999 - startUv.x) / fullDeltaUv.x);
        }
        if (endUv.y <= 0.001 && fullDeltaUv.y < -0.00001)
        {
            clipT = min(clipT, (0.001 - startUv.y) / fullDeltaUv.y);
        }
        if (endUv.y >= 0.999 && fullDeltaUv.y > 0.00001)
        {
            clipT = min(clipT, (0.999 - startUv.y) / fullDeltaUv.y);
        }

        clipT = saturate(clipT);
        endUv = startUv + fullDeltaUv * clipT;
        endClip = lerp(startClip, endClip, clipT);
        endDeviceDepth = endClip.z / max(endClip.w, 0.0001);
        traceDistance = maxDistance * clipT;
    }

    float2 deltaUv = endUv - startUv;
    if (length(deltaUv) < 0.00001 && abs(endDeviceDepth - startDeviceDepth) < 0.00001)
    {
        return false;
    }

    const float thicknessWorld = max(thickness, 0.01);

    float jitter = noise.x;
    float prevT = 0.0;
    float prevDepthDelta = 0.0001;
    float4 clipDelta = endClip - startClip;
    const bool solveAlongX = abs(deltaUv.x) >= abs(deltaUv.y);

    [loop]
    for (int step = 1; step <= maxSteps; ++step)
    {
        float t = saturate((float(step) + jitter) / float(maxSteps));
        if (step == maxSteps)
        {
            t = 1.0;
        }

        float2 sampleUv = startUv + deltaUv * t;
        if (!IsInsideScreen(sampleUv))
        {
            break;
        }

        float targetNdc = solveAlongX ? (sampleUv.x * 2.0 - 1.0) : ((1.0 - sampleUv.y) * 2.0 - 1.0);
        float clipCoord = solveAlongX ? startClip.x : startClip.y;
        float clipCoordDelta = solveAlongX ? clipDelta.x : clipDelta.y;
        float rayTDenom = targetNdc * clipDelta.w - clipCoordDelta;
        rayTDenom = abs(rayTDenom) < 0.00001 ? (rayTDenom < 0.0 ? -0.00001 : 0.00001) : rayTDenom;
        float rayT = saturate((clipCoord - targetNdc * startClip.w) / rayTDenom);
        float4 rayClip = startClip + clipDelta * rayT;
        float rayDeviceDepth = rayClip.z / max(rayClip.w, 0.0001);

        float sceneDeviceDepth = LoadDepthNearest(sampleUv);
        if (sceneDeviceDepth <= 0.00001)
        {
            continue;
        }

        float depthDelta = rayDeviceDepth - sceneDeviceDepth;

        // Reverse-Z (near = 1, far = 0): accept only the first crossing from in front of
        // the visible depth buffer to behind it. This avoids the old wide slab trail.
        const bool crossedSurface = prevDepthDelta > 0.0 && depthDelta <= 0.0;
        if (crossedSurface)
        {
            float denom = max(prevDepthDelta - depthDelta, 0.00001);
            float hitT = lerp(prevT, t, saturate(prevDepthDelta / denom));
            float2 crossingUv = startUv + deltaUv * hitT;
            float sceneAtCrossingDepth = LoadDepthNearest(crossingUv);
            if (sceneAtCrossingDepth > 0.00001)
            {
                float targetNdc = solveAlongX ? (crossingUv.x * 2.0 - 1.0) : ((1.0 - crossingUv.y) * 2.0 - 1.0);
                float clipCoord = solveAlongX ? startClip.x : startClip.y;
                float clipCoordDelta = solveAlongX ? clipDelta.x : clipDelta.y;
                float hitRayTDenom = targetNdc * clipDelta.w - clipCoordDelta;
                hitRayTDenom = abs(hitRayTDenom) < 0.00001 ? (hitRayTDenom < 0.0 ? -0.00001 : 0.00001) : hitRayTDenom;
                float hitRayT = saturate((clipCoord - targetNdc * startClip.w) / hitRayTDenom);
                float3 rayWorld = worldPos + worldRayDir * (traceDistance * hitRayT);
                float3 hitWorld = ReconstructWorldPosition(crossingUv, sceneAtCrossingDepth);
                float hitSeparation = length(rayWorld - hitWorld);
                if (hitSeparation <= thicknessWorld && dot(hitWorld - worldPos, worldNormal) > 0.01)
                {
                    hitUv = crossingUv;
                    hitConfidence = 1.0 - saturate(hitSeparation / thicknessWorld);
                    return true;
                }
            }
        }

        if (depthDelta < -0.0005)
        {
            break;
        }

        prevT = t;
        prevDepthDelta = depthDelta;
    }

    return false;
}

float4 main(PSInput input) : SV_Target
{
    float2 traceUv = input.uv;
    float depth = LoadDepthNearest(traceUv);
    if (depth <= 0.00001)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float4 normalData = gbufferNormal.SampleLevel(sceneSampler, traceUv, 0);
    float4 materialData = gbufferMaterial.SampleLevel(sceneSampler, traceUv, 0);
    float roughness = saturate(normalData.w);
    float metallic = saturate(materialData.x);
    float specular = saturate(materialData.y);

    float3 worldPos = ReconstructWorldPosition(traceUv, depth);
    float reflectionMethod;
    float intensity;
    float maxTraceDistance;
    float thickness;
    float roughnessThreshold;
    float stepStride;
    float maxStepsFloat;
    float screenFade;
    float specularFade;
    ResolveSssrVolume(
        worldPos,
        reflectionMethod,
        intensity,
        maxTraceDistance,
        thickness,
        roughnessThreshold,
        stepStride,
        maxStepsFloat,
        screenFade,
        specularFade);

    if (reflectionMethod < 0.5 || intensity <= 0.0001 || roughness > roughnessThreshold)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 n = normalize(normalData.xyz * 2.0 - 1.0);
    float3 v = normalize(cameraPosition.xyz - worldPos);
    float3 r = reflect(-v, n);

    float2 noise = RngHammersley(input.position.xy, frameParams.x, 0);
    float coneSpread = roughness * roughness;
    float3 tangent = abs(n.z) < 0.999 ? normalize(cross(n, float3(0.0, 0.0, 1.0))) : float3(1.0, 0.0, 0.0);
    float3 bitangent = cross(n, tangent);
    float2 disk = noise * 2.0 - 1.0;
    float3 jitteredR = normalize(r + (tangent * disk.x + bitangent * disk.y) * coneSpread);

    int maxSteps = (int)max(maxStepsFloat, 8.0);

    float2 hitUv;
    float hitConfidence;
    bool hit = TraceScreenSpaceRay(
        traceUv,
        depth,
        worldPos,
        n,
        jitteredR,
        maxTraceDistance,
        thickness,
        stepStride,
        maxSteps,
        noise,
        hitUv,
        hitConfidence);

    if (!hit)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 hitRadiance = SampleSceneRadiance(hitUv);
    float2 edgeDist = abs(traceUv * 2.0 - 1.0);
    float edgeMax = max(edgeDist.x, edgeDist.y);
    float fadeRange = max(1.0 - screenFade, 0.0001);
    float borderFade = saturate((1.0 - edgeMax) / fadeRange);
    float ndotv = saturate(dot(n, v));
    float3 albedo = gbufferAlbedo.SampleLevel(sceneSampler, traceUv, 0).rgb;
    float3 f0 = lerp((0.08 * max(specular, 0.01)).xxx, albedo, metallic);
    float3 fresnel = FresnelSchlickRoughness(ndotv, f0, roughness);
    float2 envBrdf = EnvBrdfApprox(roughness, ndotv);
    float3 specWeight = max(fresnel * envBrdf.x + envBrdf.y, 0.0.xxx);

    float confidence = hitConfidence * borderFade * intensity;
    float3 reflection = hitRadiance * specWeight * confidence;
    return float4(reflection, confidence);
}
