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
    float3 sunDirection = GetSunDirection();

    float altitude = viewDirection.y;
    float upMask = saturate(altitude);
    float downMask = saturate(-altitude);

    // Directional Rayleigh scattering phase: sky is naturally brighter & warmer towards the sun
    float cosTheta = clamp(dot(viewDirection, sunDirection), -1.0, 1.0);
    float rayleighPhase = 0.75 * (1.0 + cosTheta * cosTheta);

    float horizonDensity = lerp(2.5, 10.0, saturate(atmosphereParams.y));
    float horizonMask = exp(-abs(altitude) * horizonDensity);
    float zenithBlend = pow(upMask, max(atmosphereParams.x * 0.85, 0.01));
    float sunsetStrength = max(atmosphereParams.z, 0.0);
    float nightStrength = max(atmosphereParams.w, 0.0);
    float twilightRange = max(atmosphereBlendParams.x, 0.01);
    float nightRange = max(atmosphereBlendParams.y, 0.01);

    float dayBlend = smoothstep(-nightRange, twilightRange * 0.5, sunHeight);
    float twilightCore = 1.0 - smoothstep(0.01, twilightRange, abs(sunHeight));
    float sunsetBlend = saturate(twilightCore * sunsetStrength);
    float nightBlend = saturate(smoothstep(-nightRange, 0.00, -sunHeight) * nightStrength);

    // Natural HDR day sky colors (zenith is rich, horizon is warm bright Rayleigh scatter)
    float3 dayZenith = skyZenith.rgb;
    float3 dayHorizon = skyHorizon.rgb * (1.0 + saturate(cosTheta) * 0.35);
    float3 dayGround = skyGround.rgb;

    // Sunset colors: deep twilight blue at zenith, fiery amber-gold at horizon
    float3 sunsetZenith = float3(0.12, 0.16, 0.38);
    float3 sunsetHorizon = float3(1.20, 0.55, 0.15) * (1.0 + saturate(cosTheta) * 0.8);
    float3 sunsetGround = float3(0.15, 0.06, 0.03);

    // Night colors: rich deep navy/indigo starlight
    float3 nightZenith = float3(0.003, 0.006, 0.016);
    float3 nightHorizon = float3(0.008, 0.014, 0.032);
    float3 nightGround = float3(0.001, 0.002, 0.005);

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
    sky = lerp(sky, horizonColor, saturate(horizonMask * 0.75));
    // Gentle directional Rayleigh modulation (subtle, never overpowering sky blue)
    sky *= lerp(0.96, 1.08, rayleighPhase * 0.5);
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
    float userSunIntensity = max(directionalLights[0].sun.x, 0.0);
    float sunSize = clamp(directionalLights[0].sun.y, 0.001, 1.5);
    float sharpnessControl = max(directionalLights[0].sun.z, 0.0);
    float sharpness = sharpnessControl / (1.0 + sharpnessControl);

    // Compute angular separation
    float cosTheta = clamp(dot(viewDirection, sunDirection), -1.0, 1.0);
    float angle = acos(cosTheta);
    float sunRadius = sunSize;

    // Sub-pixel anti-aliased edge feathering
    float pixelAngle = max(length(float2(ddx(angle), ddy(angle))), 0.0004);
    float edgeFeather = max(pixelAngle * 1.5, sunRadius * lerp(0.30, 0.015, sharpness));
    float diskMask = 1.0 - smoothstep(sunRadius - edgeFeather, sunRadius + edgeFeather, angle);

    // Solar limb darkening (luminous center with rich warm amber edge)
    float rNorm = saturate(angle / max(sunRadius, 0.0001));
    float limb = sqrt(max(1.0 - rNorm * rNorm, 0.0));
    float limbDarkening = 0.65 + 0.35 * limb;

    // Tightly-bound solar corona (halo) that decays rapidly so it never washes out the surrounding blue sky
    float normAngle = angle / max(sunRadius, 0.0001);
    float innerCorona = exp(-max(normAngle - 1.0, 0.0) * 3.8);
    float outerHaze = exp(-angle * 10.0);
    float aureole = (innerCorona * 0.70 + outerHaze * 0.25) * (1.0 - diskMask);

    // Atmospheric sunset wavelength extinction: natural warm golden sun color
    float airMass = 1.0 / max(sunHeight + 0.05, 0.02);
    float3 extinction = exp(-airMass * float3(0.02, 0.12, 0.38) * 0.5);

    // Rich golden-yellow daylight sun chromaticity (tuned to look magnificent in Reinhard, Tony, ACES, and AgX)
    float3 baseSunColor = directionalLights[0].colorIntensity.rgb * float3(1.0, 0.88, 0.45) * extinction;
    float3 glowColor = directionalLights[0].colorIntensity.rgb * float3(1.0, 0.78, 0.32) * extinction;

    // Geometric horizon occlusion mask
    float horizonFeather = max(fwidth(viewDirection.y) * 1.5, 0.0005);
    float aboveHorizon = smoothstep(-horizonFeather, horizonFeather + 0.008, viewDirection.y);
    diskMask *= aboveHorizon;
    aureole *= aboveHorizon;

    // Calibrated radiance: core is luminous (~4.8) with deep golden rim, halo is rich (~1.6)
    float3 diskRadiance = baseSunColor * (userSunIntensity * 4.8 * limbDarkening);
    float3 aureoleRadiance = glowColor * (userSunIntensity * aureole * 1.6);

    return (diskRadiance * diskMask) + aureoleRadiance;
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
    float3 zenith = skyZenith.rgb * skyZenith.w * SkyHdrScale();
    float3 horizon = skyHorizon.rgb * skyZenith.w * SkyHdrScale();
    float3 ground = skyGround.rgb * skyZenith.w * SkyHdrScale();
    float3 sky = lerp(horizon, zenith, pow(hemisphere, 0.75));
    sky = lerp(sky, ground, pow(1.0 - hemisphere, 1.35));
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
