struct DirectionalLightData
{
    float4 direction;
    float4 colorIntensity;
    float4 tuning;
    float4 sun;
};

struct PointLightData
{
    float4 positionRange;
    float4 colorIntensity;
    float4 tuning;
};

struct ReflectionCaptureData
{
    float4 positionRadius;
    float4 projectionExtents;
    float4 params;
};

cbuffer LightingConstants : register(b0)
{
    float4x4 inverseViewProj;
    float4 cameraPosition;
    float4 skyZenith;
    float4 skyHorizon;
    float4 skyGround;
    float4 skyLight;
    float4 skyLightGround;
    float4 atmosphereParams;
    float4 atmosphereBlendParams;
    DirectionalLightData directionalLights[4];
    PointLightData pointLights[64];
    ReflectionCaptureData reflectionCaptures[16];
    float4 lightCounts;
    float4 reflectionCaptureParams;
    float4 postProcessParams;
};

Texture2D gbufferAlbedo : register(t0);
Texture2D gbufferNormal : register(t1);
Texture2D gbufferMaterial : register(t2);
Texture2D depthTexture : register(t3);
Texture2D environmentMap : register(t4);
TextureCubeArray reflectionCaptureArray : register(t5);
SamplerState sceneSampler : register(s0);
SamplerState envSampler : register(s1);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float DirectionalHdrScale()
{
    return 1.0;
}

float PointHdrScale()
{
    return 1.0;
}

float SunDiskHdrScale()
{
    return 1.0;
}

float SkyHdrScale()
{
    return 1.0;
}

float SkyAmbientHdrScale()
{
    return 1.0;
}

float GetSunElevation()
{
    if (lightCounts.x > 0.0 && directionalLights[0].sun.x > 0.0)
    {
        return normalize(directionalLights[0].direction.xyz).y;
    }

    return 1.0;
}

float3 EvaluateSkyBase(float3 viewDirection)
{
    float sunHeight = GetSunElevation();

    float altitude = viewDirection.y;
    float upMask = saturate(altitude);
    float downMask = saturate(-altitude);
    float horizonMask = exp2(-abs(altitude) * lerp(2.0, 12.0, saturate(atmosphereParams.y)));
    float zenithBlend = pow(upMask, max(atmosphereParams.x, 0.01));
    float sunsetStrength = max(atmosphereParams.z, 0.0);
    float nightStrength = max(atmosphereParams.w, 0.0);
    float twilightRange = max(atmosphereBlendParams.x, 0.01);
    float nightRange = max(atmosphereBlendParams.y, 0.01);

    float dayBlend = smoothstep(-nightRange, twilightRange * 0.45, sunHeight);
    float twilightCore = 1.0 - smoothstep(0.02, twilightRange, abs(sunHeight));
    float sunsetBlend = saturate(twilightCore * sunsetStrength);
    float nightBlend = saturate(smoothstep(-nightRange, 0.00, -sunHeight) * nightStrength);

    float3 dayZenith = skyZenith.rgb;
    float3 dayHorizon = skyHorizon.rgb;
    float3 dayGround = skyGround.rgb;

    float3 sunsetZenith = float3(0.92, 0.35, 0.12);
    float3 sunsetHorizon = float3(1.00, 0.58, 0.20);
    float3 sunsetGround = float3(0.28, 0.11, 0.06);

    float3 nightZenith = float3(0.005, 0.010, 0.028);
    float3 nightHorizon = float3(0.010, 0.018, 0.045);
    float3 nightGround = float3(0.002, 0.004, 0.010);

    float3 zenithColor = lerp(nightZenith, dayZenith, dayBlend);
    float3 horizonColor = lerp(nightHorizon, dayHorizon, dayBlend);
    float3 groundColor = lerp(nightGround, dayGround, dayBlend);

    zenithColor = lerp(zenithColor, sunsetZenith, sunsetBlend);
    horizonColor = lerp(horizonColor, sunsetHorizon, sunsetBlend);
    groundColor = lerp(groundColor, sunsetGround, sunsetBlend);

    zenithColor = lerp(zenithColor, nightZenith, nightBlend);
    horizonColor = lerp(horizonColor, nightHorizon, nightBlend);
    groundColor = lerp(groundColor, nightGround, nightBlend);

    float3 sky = lerp(horizonColor, zenithColor, zenithBlend);
    sky = lerp(sky, horizonColor, saturate(horizonMask * 0.65));
    sky = lerp(sky, groundColor, downMask * downMask);

    return sky;
}

float3 EvaluateSunDisk(float3 viewDirection, float3 skyColor)
{
    if (lightCounts.x <= 0.0 || directionalLights[0].sun.x <= 0.0)
    {
        return float3(0.0, 0.0, 0.0);
    }

    float sunHeight = GetSunElevation();
    float3 sunDirection = normalize(directionalLights[0].direction.xyz);
    float sunVisible = smoothstep(-0.25, 0.08, sunHeight);
    if (sunVisible <= 0.0)
    {
        return float3(0.0, 0.0, 0.0);
    }

    float sunDot = saturate(dot(viewDirection, sunDirection));
    float sunIntensity = max(directionalLights[0].sun.x, 0.0) * SunDiskHdrScale();
    float sunSize = clamp(directionalLights[0].sun.y, 0.0001, 2.0);
    float sharpnessControl = max(directionalLights[0].sun.z, 0.0);
    float sharpness = sharpnessControl / (1.0 + sharpnessControl);
    float sunAngle = sqrt(max(2.0 * (1.0 - sunDot), 0.0));
    float pixelFeather = max(fwidth(sunAngle) * 1.5, 0.00035);
    float diskFeather = max(pixelFeather, sunSize * lerp(0.32, 0.015, sharpness));
    float sunDisk = 1.0 - smoothstep(sunSize - diskFeather, sunSize + diskFeather, sunAngle);

    float twilightRange = max(atmosphereBlendParams.x, 0.01);
    float sunTintStrength = max(atmosphereBlendParams.z, 0.0);
    float sunsetBlend = max((1.0 - smoothstep(0.04, twilightRange, sunHeight)) * sunTintStrength, 0.0);
    float3 sunColor = lerp(float3(1.0, 0.985, 0.92), float3(1.0, 0.74, 0.34), sunsetBlend);
    float3 diskColor = sunColor * sunIntensity * sunVisible;
    float3 diskOverSky = (diskColor - skyColor) * sunDisk;
    return diskOverSky;
}

float DistributionGGX(float3 n, float3 h, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float ndoth = saturate(dot(n, h));
    float ndoth2 = ndoth * ndoth;
    float denom = ndoth2 * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * denom * denom, 1e-10);
}

float GeometrySchlickGGX(float ndotv, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return ndotv / max(ndotv * (1.0 - k) + k, 0.0001);
}

float GeometrySmith(float3 n, float3 v, float3 l, float roughness)
{
    return GeometrySchlickGGX(saturate(dot(n, v)), roughness) * GeometrySchlickGGX(saturate(dot(n, l)), roughness);
}

float3 FresnelSchlick(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosTheta, 5.0);
}

float3 FresnelSchlickRoughness(float cosTheta, float3 f0, float roughness)
{
    return f0 + (max(1.0 - roughness, f0) - f0) * pow(1.0 - cosTheta, 5.0);
}

float MaxComponent(float3 value)
{
    return max(value.x, max(value.y, value.z));
}

float2 EnvBrdfApprox(float roughness, float ndotv)
{
    float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

float3 ComputeSpecularIblWeight(float3 fresnel, float2 envBrdf)
{
    return max(fresnel * envBrdf.x + envBrdf.y, 0.0.xxx);
}

float3 EvaluatePbrLight(float3 albedo, float3 n, float3 v, float roughness, float metallic, float specular, float3 lightDirection, float3 lightColor, float intensity, float diffuseStrength, float specularStrength, float roughnessBoost)
{
    float3 l = normalize(lightDirection);
    float3 h = normalize(v + l);
    float ndotl = saturate(dot(n, l));
    if (ndotl <= 0.0)
    {
        return float3(0.0, 0.0, 0.0);
    }

    float tunedRoughness = saturate(roughness + roughnessBoost);
    float3 f0 = lerp((0.08 * max(specular, 0.01)).xxx, albedo, metallic);
    float3 f = FresnelSchlick(saturate(dot(h, v)), f0);
    float ndf = DistributionGGX(n, h, tunedRoughness);
    float g = GeometrySmith(n, v, l, tunedRoughness);
    float3 numerator = ndf * g * f;
    float denominator = max(4.0 * saturate(dot(n, v)) * ndotl, 0.0001);
    float3 specularTerm = (numerator / denominator) * specularStrength;
    float3 kd = (1.0 - f) * (1.0 - metallic);
    float3 diffuse = kd * albedo * diffuseStrength / 3.14159265;
    return (diffuse + specularTerm) * lightColor * intensity * ndotl;
}

float4 SampleReflectionCaptureRaw(float cubeIndex, float3 direction, float mipLevel)
{
    return reflectionCaptureArray.SampleLevel(envSampler, float4(normalize(direction), cubeIndex), mipLevel);
}

float3 SampleReflectionCapture(float cubeIndex, float3 direction, float mipLevel)
{
    return SampleReflectionCaptureRaw(cubeIndex, direction, mipLevel).rgb;
}

float3 SampleEnvironmentMap(float3 dir)
{
    float3 d = normalize(dir);
    float u = 0.5 + atan2(d.x, d.z) / (2.0 * 3.14159265);
    float v = 0.5 - asin(clamp(d.y, -1.0, 1.0)) / 3.14159265;
    return environmentMap.SampleLevel(envSampler, float2(u, v), 0).rgb;
}

float3 ComputeEnvironmentIrradiance(float3 normal)
{
    float3 n = normalize(normal);
    float3 up = abs(n.y) < 0.92 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, n));
    float3 bitangent = cross(n, tangent);
    float3 samples[4];
    samples[0] = n;
    samples[1] = normalize(n + tangent * 0.35 + float3(0.0, 0.35, 0.0));
    samples[2] = normalize(n - tangent * 0.35 + float3(0.0, 0.35, 0.0));
    samples[3] = normalize(n - bitangent * 0.35 + float3(0.0, 0.35, 0.0));
    float weights[4] = { 0.40, 0.20, 0.20, 0.20 };
    float3 result = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        result += SampleEnvironmentMap(samples[i]) * weights[i];
    }
    return result;
}

float3 ComputeEnvironmentSpecular(float3 reflection, float roughness)
{
    float3 r = normalize(reflection);
    if (roughness <= 0.045)
    {
        return SampleEnvironmentMap(r);
    }

    float blur = clamp(roughness, 0.0, 1.0);
    float spread = 0.05 + blur * blur * 0.50;
    float3 up = abs(r.y) < 0.92 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, r));
    float3 bitangent = cross(r, tangent);
    float3 samples[3];
    samples[0] = r;
    samples[1] = normalize(r + tangent * spread);
    samples[2] = normalize(r - bitangent * spread);
    float3 result = SampleEnvironmentMap(samples[0]) * 0.72;
    float totalWeight = 0.72;
    if (roughness > 0.10)
    {
        result += SampleEnvironmentMap(samples[1]) * 0.14;
        totalWeight += 0.14;
    }
    if (roughness > 0.32)
    {
        result += SampleEnvironmentMap(samples[2]) * 0.14;
        totalWeight += 0.14;
    }
    return result / max(totalWeight, 1e-4);
}

float3 ComputeSkyIrradianceApprox(float3 normal)
{
    float3 n = normalize(normal);
    float hemisphere = saturate(n.y * 0.5 + 0.5);
    float horizonMask = saturate(1.0 - abs(n.y));
    float3 zenith = skyZenith.rgb * skyZenith.w * SkyHdrScale();
    float3 horizon = skyHorizon.rgb * skyZenith.w * SkyHdrScale();
    float3 ground = skyGround.rgb * skyZenith.w * SkyHdrScale();
    float3 sky = lerp(horizon, zenith, pow(hemisphere, 0.65));
    sky = lerp(sky, ground, pow(1.0 - hemisphere, 1.35));
    sky += EvaluateSunDisk(n, sky) * (0.10 + horizonMask * 0.06);
    return max(sky, 0.0.xxx);
}

float3 EvaluateSkyLightGradient(float3 direction)
{
    float hemisphere = saturate(normalize(direction).y * 0.5 + 0.5);
    return max(lerp(skyLightGround.rgb, skyLight.rgb, hemisphere) * skyLight.w * SkyAmbientHdrScale(), 0.0.xxx);
}

float3 EvaluateSkyRadiance(float3 viewDirection)
{
    float3 skyBase = EvaluateSkyBase(viewDirection);
    return max(skyBase + EvaluateSunDisk(viewDirection, skyBase), 0.0.xxx);
}

float3 ComputeFallbackSkySpecular(float3 reflection, float roughness)
{
    float3 r = normalize(reflection);
    if (lightCounts.z > 0.0)
    {
        if (roughness <= 0.045)
        {
            return EvaluateSkyRadiance(r) * skyZenith.w * SkyHdrScale();
        }

        float blur = clamp(roughness, 0.0, 1.0);
        float spread = 0.05 + blur * blur * 0.55;
        float3 up = abs(r.y) < 0.92 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        float3 tangent = normalize(cross(up, r));
        float3 bitangent = cross(r, tangent);
        float3 samples[3];
        samples[0] = r;
        samples[1] = normalize(r + tangent * spread);
        samples[2] = normalize(r - bitangent * spread);

        float3 result = EvaluateSkyRadiance(samples[0]) * 0.72;
        float totalWeight = 0.72;
        if (roughness > 0.10)
        {
            result += EvaluateSkyRadiance(samples[1]) * 0.14;
            totalWeight += 0.14;
        }
        if (roughness > 0.32)
        {
            result += EvaluateSkyRadiance(samples[2]) * 0.14;
            totalWeight += 0.14;
        }
        return result * (skyZenith.w * SkyHdrScale() / max(totalWeight, 1e-4));
    }

    return EvaluateSkyLightGradient(r);
}

float ComputeReflectionCaptureWeight(float3 worldPos, int captureIndex)
{
    float3 captureCenter = reflectionCaptures[captureIndex].positionRadius.xyz;
    float influenceRadius = max(reflectionCaptures[captureIndex].positionRadius.w, 0.001);
    float3 projectionExtents = max(reflectionCaptures[captureIndex].projectionExtents.xyz, 0.05.xxx);
    float3 localPos = abs(worldPos - captureCenter);
    float3 outside = max(localPos - projectionExtents, 0.0.xxx);
    float outsideDistance = length(outside);
    if (outsideDistance <= 0.0)
    {
        return 1.0;
    }

    float fadeDistance = max(0.35, min(influenceRadius, MaxComponent(projectionExtents) * 0.45));
    float fade = 1.0 - saturate(outsideDistance / fadeDistance);
    return fade * fade;
}

void SelectReflectionCaptures(float3 worldPos, out int primaryIndex, out int secondaryIndex, out float primaryBlend, out float secondaryBlend)
{
    primaryIndex = -1;
    secondaryIndex = -1;
    primaryBlend = 0.0;
    secondaryBlend = 0.0;
    const int captureCount = (int)reflectionCaptureParams.x;

    [loop]
    for (int i = 0; i < captureCount; ++i)
    {
        float3 captureOffset = worldPos - reflectionCaptures[i].positionRadius.xyz;
        float radius = max(reflectionCaptures[i].positionRadius.w, 0.001);
        float distanceSq = dot(captureOffset, captureOffset);
        if (distanceSq > radius * radius)
        {
            continue;
        }

        float weight = ComputeReflectionCaptureWeight(worldPos, i);
        if (weight <= 0.0)
        {
            continue;
        }

        if (weight > primaryBlend)
        {
            secondaryIndex = primaryIndex;
            secondaryBlend = primaryBlend;
            primaryIndex = i;
            primaryBlend = weight;
        }
        else if (weight > secondaryBlend)
        {
            secondaryIndex = i;
            secondaryBlend = weight;
        }
    }

    float totalBlend = primaryBlend + secondaryBlend;
    if (totalBlend > 1.0)
    {
        float invTotalBlend = 1.0 / totalBlend;
        primaryBlend *= invTotalBlend;
        secondaryBlend *= invTotalBlend;
    }
}

struct BoxProjectionResult
{
    float3 direction;
    float boundaryDistance;
    float travelDistance;
};

float ComputeReflectionCaptureSpecularMipLevel(float roughness, float maxMip)
{
    // Keep very low roughness values close to mip 0 so glossy probes do not
    // immediately wash out as soon as roughness rises above zero.
    float perceptualRoughness = saturate(roughness);
    float filteredRoughness = saturate((perceptualRoughness - 0.02) / 0.98);
    filteredRoughness *= filteredRoughness;
    return min(maxMip, filteredRoughness * maxMip);
}

BoxProjectionResult ComputeBoxProjection(float3 worldPos, float3 reflectionDir, float3 captureCenter, float3 projectionExtents)
{
    float3 dir = normalize(reflectionDir);
    float3 safeDir = float3(
        abs(dir.x) < 1e-4 ? (dir.x >= 0.0 ? 1e-4 : -1e-4) : dir.x,
        abs(dir.y) < 1e-4 ? (dir.y >= 0.0 ? 1e-4 : -1e-4) : dir.y,
        abs(dir.z) < 1e-4 ? (dir.z >= 0.0 ? 1e-4 : -1e-4) : dir.z);
    float3 boxMin = captureCenter - projectionExtents;
    float3 boxMax = captureCenter + projectionExtents;
    float3 rbMax = (boxMax - worldPos) / safeDir;
    float3 rbMin = (boxMin - worldPos) / safeDir;
    float3 exitDistance = float3(
        safeDir.x > 0.0 ? rbMax.x : rbMin.x,
        safeDir.y > 0.0 ? rbMax.y : rbMin.y,
        safeDir.z > 0.0 ? rbMax.z : rbMin.z);
    float travel = min(min(exitDistance.x, exitDistance.y), exitDistance.z);
    BoxProjectionResult result;
    if (travel <= 0.0)
    {
        result.direction = dir;
        result.boundaryDistance = MaxComponent(projectionExtents);
        result.travelDistance = 0.0;
        return result;
    }

    float3 hitPoint = worldPos + dir * travel;
    result.direction = normalize(hitPoint - captureCenter);
    result.boundaryDistance = length(hitPoint - captureCenter);
    result.travelDistance = travel;
    return result;
}

float3 SampleReflectionCaptureSpecular(float3 worldPos, float3 reflectionDir, int captureIndex, float roughness, float maxMip)
{
    float3 captureCenter = reflectionCaptures[captureIndex].positionRadius.xyz;
    float3 projectionExtents = max(reflectionCaptures[captureIndex].projectionExtents.xyz, 0.05.xxx);
    float captureSlot = reflectionCaptures[captureIndex].params.x;
    BoxProjectionResult projected = ComputeBoxProjection(worldPos, reflectionDir, captureCenter, projectionExtents);
    float mipLevel = ComputeReflectionCaptureSpecularMipLevel(roughness, maxMip);
    return SampleReflectionCapture(captureSlot, projected.direction, mipLevel);
}

float3 SampleReflectionCaptureDiffuse(int captureIndex, float3 normal, float maxMip)
{
    float captureSlot = reflectionCaptures[captureIndex].params.x;
    return SampleReflectionCapture(captureSlot, normal, maxMip);
}

float ComputeReflectionCaptureVisibility(float3 worldPos, float3 reflectionDir, int captureIndex, float roughness)
{
    float3 captureCenter = reflectionCaptures[captureIndex].positionRadius.xyz;
    float3 projectionExtents = max(reflectionCaptures[captureIndex].projectionExtents.xyz, 0.05.xxx);
    float captureSlot = reflectionCaptures[captureIndex].params.x;
    BoxProjectionResult projected = ComputeBoxProjection(worldPos, reflectionDir, captureCenter, projectionExtents);
    float3 reflectedRay = normalize(reflectionDir);
    float hitDistance = SampleReflectionCaptureRaw(captureSlot, projected.direction, 0.0).a;
    if (hitDistance >= 65000.0)
    {
        return 1.0;
    }

    float surfaceDistance = length(worldPos - captureCenter);
    float selfShellBias = max(0.06, MaxComponent(projectionExtents) * lerp(0.010, 0.028, saturate(1.0 - roughness)));
    float selfShellVisibility = smoothstep(
        surfaceDistance + selfShellBias,
        surfaceDistance + selfShellBias * 2.2,
        hitDistance);

    float3 hitPosition = captureCenter + projected.direction * hitDistance;
    float3 toHit = hitPosition - worldPos;
    float hitLengthSq = dot(toHit, toHit);
    if (hitLengthSq <= 1e-6)
    {
        return 0.0;
    }

    float3 hitDirection = toHit * rsqrt(hitLengthSq);
    float alignment = saturate(dot(hitDirection, normalize(reflectionDir)));
    float hitTravel = dot(toHit, reflectedRay);
    float travelTolerance = max(0.12, projected.travelDistance * lerp(0.08, 0.22, roughness));
    float travelVisibility = 1.0 - smoothstep(
        travelTolerance,
        travelTolerance * 3.0,
        abs(hitTravel - projected.travelDistance));
    float alignmentVisibility = smoothstep(lerp(0.55, 0.72, roughness), 0.94, alignment);
    float stableVisibility = selfShellVisibility * alignmentVisibility * travelVisibility;
    return saturate(max(stableVisibility, alignmentVisibility * 0.85));
}

float3 ReconstructWorldPosition(float2 uv, float depth)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float4 clip = float4(ndc, depth, 1.0);
    float4 world = mul(inverseViewProj, clip);
    return world.xyz / max(world.w, 0.0001);
}

float4 main(PSInput input) : SV_Target
{
    float depth = depthTexture.Sample(sceneSampler, input.uv).r;
    if (depth <= 0.00001)
    {
        float3 skyWorld = ReconstructWorldPosition(input.uv, 0.0);
        float3 skyDirection = normalize(skyWorld - cameraPosition.xyz);
        if (lightCounts.z <= 0.0)
        {
            float3 fallbackSky = EvaluateSkyLightGradient(skyDirection);
            return float4(fallbackSky, reflectionCaptureParams[2] > 0.5 ? 65504.0 : 1.0);
        }
        float3 skyBase = EvaluateSkyBase(skyDirection);
        float3 sky = skyBase + EvaluateSunDisk(skyDirection, skyBase);
        return float4(max(sky * skyZenith.w * SkyHdrScale(), 0.0.xxx), reflectionCaptureParams[2] > 0.5 ? 65504.0 : 1.0);
    }

    float4 albedoData = gbufferAlbedo.Sample(sceneSampler, input.uv);
    float4 normalData = gbufferNormal.Sample(sceneSampler, input.uv);
    float4 materialData = gbufferMaterial.Sample(sceneSampler, input.uv);

    float3 albedo = albedoData.rgb;
    float3 n = normalize(normalData.xyz * 2.0 - 1.0);
    float roughness = saturate(normalData.w);
    float metallic = saturate(materialData.x);
    float specular = saturate(materialData.y);

    float3 worldPos = ReconstructWorldPosition(input.uv, depth);
    float3 v = normalize(cameraPosition.xyz - worldPos);

    float3 lighting = 0.0.xxx;
    [loop]
    for (int i = 0; i < (int)lightCounts.x; ++i)
    {
        lighting += EvaluatePbrLight(
            albedo,
            n,
            v,
            roughness,
            metallic,
            specular,
            directionalLights[i].direction.xyz,
            directionalLights[i].colorIntensity.rgb,
            directionalLights[i].colorIntensity.w * DirectionalHdrScale(),
            directionalLights[i].tuning.z,
            directionalLights[i].tuning.w,
            saturate(directionalLights[i].tuning.x * 0.02));
    }

    [loop]
    for (int i = 0; i < (int)lightCounts.y; ++i)
    {
        float3 lightOffset = pointLights[i].positionRange.xyz - worldPos;
        float distance = length(lightOffset);
        float range = max(pointLights[i].positionRange.w, 0.001);
        float sourceRadius = max(pointLights[i].tuning.x, 0.01);
        float falloff = max(pointLights[i].tuning.y, 0.01);
        float rangeFade = saturate(1.0 - pow(saturate(distance / range), falloff));
        rangeFade *= rangeFade;
        float attenuation = rangeFade / max(distance * distance + sourceRadius * sourceRadius, 1.0);
        float3 pointDirection = distance > 0.001 ? lightOffset / distance : n;
        lighting += EvaluatePbrLight(
            albedo,
            n,
            v,
            roughness,
            metallic,
            specular,
            pointDirection,
            pointLights[i].colorIntensity.rgb,
            pointLights[i].colorIntensity.w * attenuation * PointHdrScale(),
            pointLights[i].tuning.z,
            pointLights[i].tuning.w,
            saturate(sourceRadius / max(distance, sourceRadius)) * 0.08);
    }

    float3 ambientDiffuse = 0.0.xxx;
    float3 ambientSpecular = 0.0.xxx;
    bool hasReflectionCaptures = reflectionCaptureParams.x > 0.5;
    bool hasSkyDiffuseIbl = skyLight.w > 0.0001;
    bool hasSkySpecularIbl = skyLightGround.w > 0.0001;
    if (hasReflectionCaptures || hasSkyDiffuseIbl || hasSkySpecularIbl)
    {
        float hemisphere = saturate(n.y * 0.5 + 0.5);
        float3 skyAmbient = lerp(skyLightGround.rgb, skyLight.rgb, hemisphere);
        float3 fallbackAmbient = skyAmbient * skyLight.w * SkyAmbientHdrScale() * albedo * lerp(0.35, 0.08, metallic);

        float3 f0 = lerp((0.08 * max(specular, 0.01)).xxx, albedo, metallic);
        float ndotv = max(saturate(dot(n, v)), 0.001);
        float3 kS = FresnelSchlickRoughness(ndotv, f0, roughness);
        float3 kD = (1.0 - kS) * (1.0 - metallic);
        float3 reflection = reflect(-v, n);
        float2 envBrdf = EnvBrdfApprox(roughness, ndotv);
        float3 specularIblWeight = ComputeSpecularIblWeight(kS, envBrdf);

        ambientDiffuse = fallbackAmbient;
        if (atmosphereBlendParams[3] > 0.0)
        {
            float iblIntensity = max(skyLight.w, 0.0);
            float specIntensity = max(skyLightGround.w, 0.0);
            float3 diffuseTint = lerp(skyLightGround.rgb, skyLight.rgb, hemisphere);
            float3 irradiance = ComputeSkyIrradianceApprox(n);
            float3 specularRadiance = ComputeFallbackSkySpecular(reflection, roughness);
            ambientDiffuse = kD * albedo * irradiance * diffuseTint * iblIntensity * SkyAmbientHdrScale();
            ambientSpecular = specularRadiance * specularIblWeight * specIntensity * SkyAmbientHdrScale();
        }
        else if (hasSkySpecularIbl)
        {
            float specIntensity = max(skyLightGround.w, 0.0);
            float3 fallbackSpecularRadiance = ComputeFallbackSkySpecular(reflection, roughness);
            ambientSpecular = fallbackSpecularRadiance * specularIblWeight * specIntensity;
        }

        int primaryCaptureIndex = -1;
        int secondaryCaptureIndex = -1;
        float primaryCaptureBlend = 0.0;
        float secondaryCaptureBlend = 0.0;
        SelectReflectionCaptures(worldPos, primaryCaptureIndex, secondaryCaptureIndex, primaryCaptureBlend, secondaryCaptureBlend);
        if (primaryCaptureIndex >= 0)
        {
            float maxMip = max(reflectionCaptureParams.y, 1.0);
            float3 captureSpecular = 0.0.xxx;
            float3 captureDiffuse = 0.0.xxx;
            bool useCaptureDiffuse = atmosphereBlendParams[3] <= 0.0;
            bool useSecondaryCapture = secondaryCaptureIndex >= 0 && secondaryCaptureBlend > 0.18 && primaryCaptureBlend < 0.82;
            float totalCaptureBlend = saturate(primaryCaptureBlend + (useSecondaryCapture ? secondaryCaptureBlend : 0.0));
            float invCaptureBlend = totalCaptureBlend > 1e-4 ? (1.0 / totalCaptureBlend) : 0.0;
            float primarySampleBlend = primaryCaptureBlend * invCaptureBlend;
            float secondarySampleBlend = useSecondaryCapture ? (secondaryCaptureBlend * invCaptureBlend) : 0.0;

            float primaryBrightness = max(reflectionCaptures[primaryCaptureIndex].params.y, 0.0);
            float primaryVisibility = ComputeReflectionCaptureVisibility(worldPos, reflection, primaryCaptureIndex, roughness);
            float primarySpecularWeight = primaryCaptureBlend * primaryVisibility;
            if (useCaptureDiffuse)
            {
                captureDiffuse += SampleReflectionCaptureDiffuse(primaryCaptureIndex, n, maxMip) * primaryBrightness * primarySampleBlend;
            }

            float secondaryVisibility = 0.0;
            float secondarySpecularWeight = 0.0;
            if (useSecondaryCapture)
            {
                float secondaryBrightness = max(reflectionCaptures[secondaryCaptureIndex].params.y, 0.0);
                secondaryVisibility = ComputeReflectionCaptureVisibility(worldPos, reflection, secondaryCaptureIndex, roughness);
                secondarySpecularWeight = secondaryCaptureBlend * secondaryVisibility;
                if (useCaptureDiffuse)
                {
                    captureDiffuse += SampleReflectionCaptureDiffuse(secondaryCaptureIndex, n, maxMip) * secondaryBrightness * secondarySampleBlend;
                }
            }

            float totalSpecularWeight = primarySpecularWeight + secondarySpecularWeight;
            if (totalSpecularWeight > 1e-4)
            {
                float primarySpecularSampleBlend = primarySpecularWeight / totalSpecularWeight;
                captureSpecular += SampleReflectionCaptureSpecular(worldPos, reflection, primaryCaptureIndex, roughness, maxMip) * primaryBrightness * primarySpecularSampleBlend;
                if (useSecondaryCapture)
                {
                    float secondaryBrightness = max(reflectionCaptures[secondaryCaptureIndex].params.y, 0.0);
                    float secondarySpecularSampleBlend = secondarySpecularWeight / totalSpecularWeight;
                    captureSpecular += SampleReflectionCaptureSpecular(worldPos, reflection, secondaryCaptureIndex, roughness, maxMip) * secondaryBrightness * secondarySpecularSampleBlend;
                }
            }

            if (useCaptureDiffuse)
            {
                float diffuseBlend = totalCaptureBlend * 0.18;
                ambientDiffuse = lerp(ambientDiffuse, kD * albedo * captureDiffuse, diffuseBlend);
            }
            float visibilityBlend = max(primaryVisibility, secondaryVisibility);
            float specularBlend = saturate(totalCaptureBlend * visibilityBlend);
            ambientSpecular = lerp(ambientSpecular, captureSpecular * specularIblWeight, specularBlend);
        }
    }

    float3 color = ambientDiffuse + ambientSpecular + lighting;
    float outputAlpha = 1.0;
    if (reflectionCaptureParams[2] > 0.5)
    {
        outputAlpha = length(worldPos - cameraPosition.xyz);
    }
    return float4(max(color, 0.0.xxx), outputAlpha);
}
