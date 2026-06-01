cbuffer SceneFrameConstants : register(b0)
{
    float4x4 viewProj;
    float4x4 prevViewProj;
    float4x4 viewProjUnjittered;
    float4x4 prevViewProjUnjittered;
    float4 cameraPosition;
    float4 viewportSize;
    float4 jitterPixels;
    float4 timeSeconds;
};

cbuffer ObjectConstants : register(b1)
{
    float4x4 model;
    float4x4 normalMatrix;
    float4x4 prevModel;
};

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD0;
};

struct VSOutput
{
    float4 position : SV_Position;
};

VSOutput main(VSInput input)
{
    const float outlinePixels = 3.0;
    const float normalProbeWorldDistance = 0.05;

    float4 worldPosition = mul(model, float4(input.position, 1.0));
    float3 worldNormal = normalize(mul((float3x3)normalMatrix, input.normal));
    float4 clipPosition = mul(viewProj, worldPosition);
    float4 offsetClipPosition = mul(viewProj, float4(worldPosition.xyz + worldNormal * normalProbeWorldDistance, 1.0));

    float2 clipDirection = offsetClipPosition.xy / max(offsetClipPosition.w, 0.0001) - clipPosition.xy / max(clipPosition.w, 0.0001);
    float clipDirectionLength = length(clipDirection);
    float2 safeDirection = clipDirectionLength > 0.000001 ? clipDirection / clipDirectionLength : float2(0.0, 1.0);
    float2 ndcOffset = safeDirection * (outlinePixels * 2.0) * viewportSize.zw;

    VSOutput output;
    output.position = clipPosition;
    output.position.xy += ndcOffset * clipPosition.w;
    return output;
}
