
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
    DirectionalLightData directionalLights[4];
    PointLightData pointLights[64];
    float4 lightCounts;
    float4 postProcessParams;
    PostProcessVolumeData postProcessVolumes[8];
};

Texture2D gbufferAlbedo : register(t0);
Texture2D gbufferNormal : register(t1);
Texture2D gbufferMaterial : register(t2);
Texture2D depthTexture : register(t3);
SamplerState sceneSampler : register(s0);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float3 SkyColor(float3 viewDirection)
{
    float altitude = viewDirection.y;
    float upMask = saturate(altitude);
    float downMask = saturate(-altitude);
    float horizonMask = exp2(-abs(altitude) * lerp(2.0, 12.0, saturate(atmosphereParams.y)));
    float zenithBlend = pow(upMask, max(atmosphereParams.x, 0.01));
    float3 sky = lerp(skyHorizon.rgb, skyZenith.rgb, zenithBlend);
    sky = lerp(sky, skyHorizon.rgb, saturate(horizonMask * 0.65));
    sky = lerp(sky, skyGround.rgb, downMask * downMask);

    if (lightCounts.x > 0.0 && directionalLights[0].sun.x > 0.0)
    {
        float3 sunDirection = normalize(directionalLights[0].direction.xyz);
        float sunDot = saturate(dot(viewDirection, sunDirection));
        float sunSize = clamp(directionalLights[0].sun.y, 0.001, 0.18);
        float sunIntensity = directionalLights[0].sun.x;
        float sunDisc = smoothstep(1.0 - sunSize, 1.0, sunDot);
        float sunCoreGlow = pow(sunDot, lerp(96.0, 8.0, saturate(sunSize)));
        float sunHalo = pow(sunDot, lerp(44.0, 5.0, saturate(sunSize * 5.0))) * saturate(1.0 - downMask);
        float skyLuminance = dot(sky, float3(0.2126, 0.7152, 0.0722));
        float3 warmNearSunSky = skyLuminance * float3(1.28, 1.08, 0.72);
        sky = lerp(sky, warmNearSunSky, saturate(sunHalo * 0.72));

        // Keep the sun disk shape stable in linear space. Intensity should brighten the sun, not widen it
        // through later exposure or tonemapping changes.
        float sunMask = sunDisc * saturate(1.0 - downMask);
        float3 sunTint = float3(1.0, 0.965, 0.86) * (1.0 + sunIntensity * 0.35);
        sky += float3(1.0, 0.78, 0.42) * (sunCoreGlow * sunIntensity * 0.35);
        sky = lerp(sky, sunTint, sunMask);
    }

    return sky;
}

float DistributionGGX(float3 n, float3 h, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float ndoth = saturate(dot(n, h));
    float ndoth2 = ndoth * ndoth;
    float denom = ndoth2 * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * denom * denom, 0.0001);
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
    float3 f0 = lerp(0.04.xxx * max(specular, 0.01), albedo, metallic);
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

float3 ReconstructWorldPosition(float2 uv, float depth)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float4 clip = float4(ndc, depth, 1.0);
    float4 world = mul(inverseViewProj, clip);
    return world.xyz / max(world.w, 0.0001);
}

float ResolveExposure(float3 worldPosition)
{
    float exposure = max(postProcessParams.y, 0.0);
    [loop]
    for (int i = 0; i < (int)postProcessParams.x; ++i)
    {
        float3 center = postProcessVolumes[i].centerExposure.xyz;
        float volumeExposure = max(postProcessVolumes[i].centerExposure.w, 0.0);
        float3 extent = max(postProcessVolumes[i].extentUnbound.xyz, float3(0.0, 0.0, 0.0));
        bool unbound = postProcessVolumes[i].extentUnbound.w > 0.5;
        if (unbound || all(abs(worldPosition - center) <= extent))
        {
            exposure = volumeExposure;
        }
    }
    return exposure;
}

float3 ApplyExposureAndTonemap(float3 color, float exposure)
{
    color = max(color * max(exposure, 0.0), 0.0);
    return color / (1.0 + color);
}

float4 main(PSInput input) : SV_Target
{
    float depth = depthTexture.Sample(sceneSampler, input.uv).r;
    if (depth <= 0.00001)
    {
        if (lightCounts.z <= 0.0)
        {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        float3 skyWorld = ReconstructWorldPosition(input.uv, 0.0);
        float3 skyDirection = normalize(skyWorld - cameraPosition.xyz);
        return float4(SkyColor(skyDirection) * skyZenith.w * ResolveExposure(skyWorld), 1.0);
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

    float3 lighting = float3(0.0, 0.0, 0.0);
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
            directionalLights[i].colorIntensity.w,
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
            pointLights[i].colorIntensity.w * attenuation,
            pointLights[i].tuning.z,
            pointLights[i].tuning.w,
            saturate(sourceRadius / max(distance, sourceRadius)) * 0.08);
    }

    float hemisphere = saturate(n.y * 0.5 + 0.5);
    float3 skyAmbient = lerp(skyLightGround.rgb, skyLight.rgb, hemisphere);
    float3 ambient = skyAmbient * skyLight.w * skyLightGround.w * albedo * lerp(0.35, 0.08, metallic);
    float3 color = ambient + lighting;
    return float4(ApplyExposureAndTonemap(color, ResolveExposure(worldPos)), 1.0);
}
