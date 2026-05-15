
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
    float sunIntensity = max(directionalLights[0].sun.x, 0.0);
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

float3 SkyHdrScale()
{
    return 1.0;
}

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    float u = input.uv.x;
    float v = input.uv.y;
    float theta = u * 2.0 * 3.14159265;
    float phi = v * 3.14159265;
    float3 dir;
    dir.x = sin(phi) * cos(theta);
    dir.y = cos(phi);
    dir.z = sin(phi) * sin(theta);
    dir = normalize(dir);

    float3 skyColor = EvaluateSkyBase(dir);
    skyColor += EvaluateSunDisk(dir, skyColor);
    return float4(max(skyColor * skyZenith.w * SkyHdrScale(), 0.0.xxx), 1.0);
}
