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

    float4 sssrSample = sssrSourceTexture.SampleLevel(sceneSampler, uv, 0);
    float confidence = sssrSample.a;
    float3 reflection = sssrSample.rgb;

    float roughness = saturate(gbufferNormal.SampleLevel(sceneSampler, uv, 0).w);
    float smoothFade = 1.0 - smoothstep(roughnessThreshold * 0.85, roughnessThreshold, roughness);
    reflection *= smoothFade;

    float3 result = scene + reflection * saturate(confidence);
    return float4(max(result, 0.0.xxx), 1.0);
}
