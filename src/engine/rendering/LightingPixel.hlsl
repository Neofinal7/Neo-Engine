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

struct PostProcessVolumeData
{
    float4 centerExposure;
    float4 extentUnbound;
    float4 gradingPrimary;
    float4 gradingSecondary;
    float4 reserved0;
    float4 reserved1;
    float4 reserved2;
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
    float4 lightCounts;
    float4 postProcessParams;
};

Texture2D gbufferAlbedo : register(t0);
Texture2D gbufferNormal : register(t1);
Texture2D gbufferMaterial : register(t2);
Texture2D depthTexture : register(t3);
StructuredBuffer<PostProcessVolumeData> postProcessVolumes : register(t4);
SamplerState sceneSampler : register(s0);

static const float kPi = 3.14159265;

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

float3 GetSunDirection()
{
    return normalize(directionalLights[0].direction.xyz);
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
    float3 sunDirection = GetSunDirection();
    float sunIntensity = max(directionalLights[0].sun.x, 0.0) * SunDiskHdrScale();
    float sunSize = clamp(directionalLights[0].sun.y, 0.0001, 2.0);
    float sharpnessControl = max(directionalLights[0].sun.z, 0.0);
    float sharpness = sharpnessControl / (1.0 + sharpnessControl);

    // Project both directions onto the camera's tangent plane. A large
    // stylized sun size is otherwise a perspective-distorted cone: its
    // apparent diameter and circularity change as the sun moves toward the
    // horizon. The inverse view-projection's first two columns contain the
    // camera right/up axes, including the vertical projection scale.
    float3 cameraRight = normalize(float3(
        inverseViewProj[0][0],
        inverseViewProj[1][0],
        inverseViewProj[2][0]));
    float3 cameraUp = normalize(float3(
        inverseViewProj[0][1],
        inverseViewProj[1][1],
        inverseViewProj[2][1]));
    float3 cameraForward = normalize(cross(cameraRight, cameraUp));
    float verticalProjectionScale = max(length(float3(
        inverseViewProj[0][1],
        inverseViewProj[1][1],
        inverseViewProj[2][1])), 0.0001);

    float viewForward = dot(viewDirection, cameraForward);
    float sunForward = dot(sunDirection, cameraForward);
    if (viewForward <= 0.0001 || sunForward <= 0.0001)
    {
        return float3(0.0, 0.0, 0.0);
    }

    float2 viewTangent = float2(dot(viewDirection, cameraRight), dot(viewDirection, cameraUp)) / viewForward;
    float2 sunTangent = float2(dot(sunDirection, cameraRight), dot(sunDirection, cameraUp)) / sunForward;
    float2 screenDelta = (viewTangent - sunTangent) / verticalProjectionScale;
    float screenDistance = length(screenDelta);
    float sunRadius = tan(clamp(sunSize, 0.0001, 1.45)) / verticalProjectionScale;
    float pixelFeather = max(fwidth(screenDistance) * 1.5, 0.00035);
    float diskFeather = max(pixelFeather, sunRadius * lerp(0.32, 0.015, sharpness));
    float sunDisk = 1.0 - smoothstep(sunRadius - diskFeather, sunRadius + diskFeather, screenDistance);

    // Do not fade the whole disc as its centre approaches the horizon. That
    // changes the radiance of pixels that are still above the horizon and can
    // even make the disc darker than the sky behind it. Clip only the part of
    // the angular disc below the geometric horizon instead.
    float horizonFeather = max(fwidth(viewDirection.y) * 1.5, 0.00035);
    float aboveHorizon = smoothstep(-horizonFeather, horizonFeather, viewDirection.y);
    sunDisk *= aboveHorizon;

    float twilightRange = max(atmosphereBlendParams.x, 0.01);
    float sunTintStrength = saturate(atmosphereBlendParams.z);
    float sunsetBlend = saturate((1.0 - smoothstep(0.04, twilightRange, sunHeight)) * sunTintStrength);
    float3 sunColor = lerp(float3(1.0, 0.985, 0.92), float3(1.0, 0.74, 0.34), sunsetBlend);
    float3 diskColor = sunColor * sunIntensity;
    float3 diskOverSky = (diskColor - skyColor) * sunDisk;
    return diskOverSky;
}

float PerceptualRoughnessToAlpha(float roughness)
{
    float perceptualRoughness = max(roughness, 0.02);
    return max(perceptualRoughness * perceptualRoughness, 0.0004);
}

float DistributionGGX(float3 n, float3 h, float alpha)
{
    float a2 = alpha * alpha;
    float ndoth = saturate(dot(n, h));
    float ndoth2 = ndoth * ndoth;
    float denom = ndoth2 * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * denom * denom, 1e-10);
}

float VisibilitySmithGGXCorrelated(float ndotv, float ndotl, float alpha)
{
    float a2 = alpha * alpha;
    float ggxV = ndotl * sqrt(max(ndotv * ndotv * (1.0 - a2) + a2, 0.0));
    float ggxL = ndotv * sqrt(max(ndotl * ndotl * (1.0 - a2) + a2, 0.0));
    return 0.5 / max(ggxV + ggxL, 0.0001);
}

float3 FresnelSchlick(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosTheta, 5.0);
}

float3 EvaluateSpecularGGX(float3 n, float3 v, float3 l, float3 f0, float roughness)
{
    float3 h = normalize(v + l);
    float ndotv = max(saturate(dot(n, v)), 0.0001);
    float ndotl = saturate(dot(n, l));
    float vdoth = saturate(dot(v, h));
    float alpha = PerceptualRoughnessToAlpha(roughness);
    float d = DistributionGGX(n, h, alpha);
    float vis = VisibilitySmithGGXCorrelated(ndotv, ndotl, alpha);
    float3 f = FresnelSchlick(vdoth, f0);
    return d * vis * f;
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

float3 ComputeSpecularIblWeightFromF0(float3 f0, float2 envBrdf)
{
    return max(f0 * envBrdf.x + envBrdf.y, 0.0.xxx);
}

float3 EvaluatePbrLight(float3 albedo, float3 n, float3 v, float roughness, float metallic, float specular, float3 lightDirection, float3 lightColor, float intensity, float diffuseStrength, float specularStrength, float roughnessBoost)
{
    float3 l = normalize(lightDirection);
    float ndotl = saturate(dot(n, l));
    if (ndotl <= 0.0)
    {
        return float3(0.0, 0.0, 0.0);
    }

    float tunedRoughness = clamp(roughness + roughnessBoost, 0.02, 1.0);
    float3 f0 = lerp((0.08 * max(specular, 0.01)).xxx, albedo, metallic);
    float3 h = normalize(v + l);
    float3 f = FresnelSchlick(saturate(dot(h, v)), f0);
    float3 specularTerm = EvaluateSpecularGGX(n, v, l, f0, tunedRoughness) * specularStrength;
    float3 kd = (1.0 - f) * (1.0 - metallic);
    float3 diffuse = kd * albedo * diffuseStrength / kPi;
    return (diffuse + specularTerm) * lightColor * intensity * ndotl;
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

float3 EvaluateSkyRadiance(float3 viewDirection)
{
    float3 skyBase = EvaluateSkyBase(viewDirection);
    return max(skyBase + EvaluateSunDisk(viewDirection, skyBase), 0.0.xxx);
}

float3 ComputeSpecularSkyIbl(float3 n, float3 v, float roughness, float3 f0)
{
    float ndotv = max(saturate(dot(n, v)), 0.001);
    float3 reflection = reflect(-v, n);
    float3 dominantDirection = normalize(lerp(reflection, n, roughness * roughness));
    float3 prefilteredColor = EvaluateSkyRadiance(dominantDirection) * skyLight.w * SkyHdrScale();
    float2 envBrdf = EnvBrdfApprox(roughness, ndotv);
    float3 specularWeight = ComputeSpecularIblWeightFromF0(f0, envBrdf);
    return prefilteredColor * specularWeight;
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
        float3 skyBase = EvaluateSkyBase(skyDirection);
        float3 sky = skyBase + EvaluateSunDisk(skyDirection, skyBase);
        return float4(max(sky * skyZenith.w * SkyHdrScale(), 0.0.xxx), 1.0);
    }

    float4 albedoData = gbufferAlbedo.Sample(sceneSampler, input.uv);
    float4 normalData = gbufferNormal.Sample(sceneSampler, input.uv);
    float4 materialData = gbufferMaterial.Sample(sceneSampler, input.uv);

    float3 albedo = albedoData.rgb;
    float3 n = normalize(normalData.xyz * 2.0 - 1.0);
    float roughness = saturate(normalData.w);
    float alphaRoughness = saturate(materialData.y);
    float metallic = saturate(materialData.x);
    float specular = saturate(materialData.z);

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
    if (skyLight.w > 0.0001)
    {
        float3 f0 = lerp((0.08 * max(specular, 0.01)).xxx, albedo, metallic);
        float ndotv = max(saturate(dot(n, v)), 0.001);
        float3 kS = FresnelSchlickRoughness(ndotv, f0, roughness);
        float3 kD = (1.0 - kS) * (1.0 - metallic);
        float hemisphere = saturate(n.y * 0.5 + 0.5);
        float3 skyAmbient = lerp(skyLightGround.rgb, skyLight.rgb, hemisphere);
        ambientDiffuse = kD * albedo * skyAmbient * skyLight.w * SkyAmbientHdrScale();
        ambientSpecular = ComputeSpecularSkyIbl(n, v, roughness, f0);
    }

    float3 color = ambientDiffuse + ambientSpecular + lighting;
    float outputAlpha = 1.0;
    return float4(max(color, 0.0.xxx), outputAlpha);
}
