#ifndef NEO_SSSR_COMMON_HLSL
#define NEO_SSSR_COMMON_HLSL

struct PostProcessVolumeData
{
    float4 centerExposure;
    float4 extentUnbound;
    float4 gradingPrimary;
    float4 gradingSecondary;
    float4 sssrParams;
    float4 sssrTuning;
};

cbuffer SssrLightingConstants : register(b0)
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
    float4 lightCounts;
    float4 postProcessParams;
};

cbuffer SssrPassConstants : register(b1)
{
    float4x4 viewProj;
    float4 screenSize;
    float4 traceSize;
    float4 frameParams;
};

Texture2D gbufferAlbedo : register(t0);
Texture2D gbufferNormal : register(t1);
Texture2D gbufferMaterial : register(t2);
Texture2D depthTexture : register(t3);
Texture2D sceneColorTexture : register(t4);
StructuredBuffer<PostProcessVolumeData> postProcessVolumes : register(t5);
Texture2D sssrSourceTexture : register(t6);
SamplerState sceneSampler : register(s0);

static const float kPi = 3.14159265;
static const float kReflectionMethodNone = 0.0;
static const float kReflectionMethodSssr = 1.0;

float InterleavedGradientNoise(float2 pixel, float frameIndex)
{
    float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    return frac(magic.z * frac(dot(pixel + frameIndex * float2(47.0, 17.0), magic.xy)));
}

float2 RngHammersley(float2 pixel, float frameIndex, uint sampleIndex)
{
    float noise = InterleavedGradientNoise(pixel, frameIndex + sampleIndex * 13.0);
    float u = frac(noise + sampleIndex * 0.6180339887);
    float v = frac(noise * 1.3247179572 + sampleIndex * 0.3819660112);
    return float2(u, v);
}

float3 ReconstructWorldPosition(float2 uv, float depth)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float4 clip = float4(ndc, depth, 1.0);
    float4 world = mul(inverseViewProj, clip);
    return world.xyz / max(world.w, 0.0001);
}

float3 ReconstructViewPosition(float2 uv, float depth)
{
    float3 worldPos = ReconstructWorldPosition(uv, depth);
    return mul(float4(worldPos - cameraPosition.xyz, 0.0), float4x4(
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0)).xyz;
}

float LinearEyeDepth(float depth)
{
    float3 worldPos = ReconstructWorldPosition(float2(0.5, 0.5), depth);
    return length(worldPos - cameraPosition.xyz);
}

float SampleLinearEyeDepth(float2 uv)
{
    return LinearEyeDepth(depthTexture.SampleLevel(sceneSampler, uv, 0).r);
}

float2 WorldToScreenUv(float3 worldPos, out float screenDepth)
{
    float4 clip = mul(viewProj, float4(worldPos, 1.0));
    float w = max(clip.w, 0.0001);
    float3 ndc = clip.xyz / w;
    screenDepth = ndc.z;
    return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

bool IsInsideScreen(float2 uv)
{
    return all(uv > 0.001) && all(uv < 0.999);
}

void ResolveSssrVolume(
    float3 worldPosition,
    out float reflectionMethod,
    out float intensity,
    out float maxTraceDistance,
    out float thickness,
    out float roughnessThreshold,
    out float stepStride,
    out float maxSteps,
    out float screenFade,
    out float specularFade)
{
    reflectionMethod = kReflectionMethodNone;
    intensity = 0.0;
    maxTraceDistance = 50.0;
    thickness = 0.35;
    roughnessThreshold = 0.65;
    stepStride = 1.5;
    maxSteps = 48.0;
    screenFade = 0.85;
    specularFade = 0.15;

    [loop]
    for (int i = 0; i < (int)postProcessParams.x; ++i)
    {
        float3 center = postProcessVolumes[i].centerExposure.xyz;
        float3 extent = max(postProcessVolumes[i].extentUnbound.xyz, float3(0.0, 0.0, 0.0));
        bool unbound = postProcessVolumes[i].extentUnbound.w > 0.5;
        if (unbound || all(abs(worldPosition - center) <= extent))
        {
            reflectionMethod = postProcessVolumes[i].gradingSecondary.z;
            intensity = postProcessVolumes[i].sssrParams.x;
            maxTraceDistance = postProcessVolumes[i].sssrParams.y;
            thickness = postProcessVolumes[i].sssrParams.z;
            roughnessThreshold = postProcessVolumes[i].sssrParams.w;
            stepStride = postProcessVolumes[i].sssrTuning.x;
            maxSteps = postProcessVolumes[i].sssrTuning.y;
            screenFade = postProcessVolumes[i].sssrTuning.z;
            specularFade = postProcessVolumes[i].sssrTuning.w;
        }
    }
}

float3 FresnelSchlickRoughness(float cosTheta, float3 f0, float roughness)
{
    return f0 + (max(float3(1.0 - roughness, 1.0 - roughness, 1.0 - roughness), f0) - f0) * pow(1.0 - cosTheta, 5.0);
}

float2 EnvBrdfApprox(float roughness, float ndotv)
{
    float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

#endif
