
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
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float4 worldTangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 currentClipPosition : TEXCOORD4;
    float4 previousClipPosition : TEXCOORD5;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    float4 worldPosition = mul(model, float4(input.position, 1.0));
    float4 currentClipPosition = mul(viewProjUnjittered, worldPosition);
    float4 previousWorldPosition = mul(prevModel, float4(input.position, 1.0));
    output.position = mul(viewProj, worldPosition);
    output.currentClipPosition = currentClipPosition;
    output.previousClipPosition = mul(prevViewProjUnjittered, previousWorldPosition);
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = normalize(mul((float3x3)normalMatrix, input.normal));
    output.worldTangent = float4(normalize(mul((float3x3)normalMatrix, input.tangent.xyz)), input.tangent.w);
    output.uv = input.uv;
    return output;
}
