#include "SssrCommon.hlsl"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    float2 uv = input.uv;
    float3 scene = max(sceneColorTexture.SampleLevel(sceneSampler, uv, 0).rgb, 0.0.xxx);
    float depth = depthTexture.SampleLevel(sceneSampler, uv, 0).r;
    if (depth <= 0.00001)
    {
        return float4(scene, 1.0);
    }

    float3 worldPos = ReconstructWorldPosition(uv, depth);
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

    if (reflectionMethod < 0.5 || intensity <= 0.0001)
    {
        return float4(scene, 1.0);
    }

    float3 radiance = max(sssrSourceTexture.SampleLevel(sceneSampler, uv, 0).rgb, 0.0.xxx);
    float4 materialData = gbufferMaterial.SampleLevel(sceneSampler, uv, 0);
    float metallic = saturate(materialData.x);
    float perceptualRoughness = sqrt(saturate(materialData.y));
    float3 baseColor = max(gbufferAlbedo.SampleLevel(sceneSampler, uv, 0).rgb, 0.0.xxx);
    float3 normal = normalize(gbufferNormal.SampleLevel(sceneSampler, uv, 0).xyz * 2.0 - 1.0);
    float3 view = normalize(cameraPosition.xyz - worldPos);
    float ndotv = saturate(dot(normal, view));
    float3 f0 = lerp(0.04.xxx, baseColor, metallic.xxx);
    float2 envBrdf = EnvBrdfApprox(perceptualRoughness, ndotv);
    float3 specularWeight = max(f0 * envBrdf.x + envBrdf.y, 0.0.xxx);

    float3 result = scene + radiance * specularWeight * intensity;
    return float4(max(result, 0.0.xxx), 1.0);
}
