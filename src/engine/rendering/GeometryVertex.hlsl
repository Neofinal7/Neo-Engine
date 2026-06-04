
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

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD0;
    float4 modelColumn0 : INSTANCE_MODEL0;
    float4 modelColumn1 : INSTANCE_MODEL1;
    float4 modelColumn2 : INSTANCE_MODEL2;
    float4 modelColumn3 : INSTANCE_MODEL3;
    float4 normalColumn0 : INSTANCE_NORMAL0;
    float4 normalColumn1 : INSTANCE_NORMAL1;
    float4 normalColumn2 : INSTANCE_NORMAL2;
    float4 prevModelColumn0 : INSTANCE_PREV_MODEL0;
    float4 prevModelColumn1 : INSTANCE_PREV_MODEL1;
    float4 prevModelColumn2 : INSTANCE_PREV_MODEL2;
    float4 prevModelColumn3 : INSTANCE_PREV_MODEL3;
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

float4 TransformPositionColumns(float3 position, float4 column0, float4 column1, float4 column2, float4 column3)
{
    return column0 * position.x + column1 * position.y + column2 * position.z + column3;
}

float3 TransformDirectionColumns(float3 direction, float4 column0, float4 column1, float4 column2)
{
    return column0.xyz * direction.x + column1.xyz * direction.y + column2.xyz * direction.z;
}

VSOutput main(VSInput input)
{
    VSOutput output;
    float4 worldPosition = TransformPositionColumns(input.position, input.modelColumn0, input.modelColumn1, input.modelColumn2, input.modelColumn3);
    float4 currentClipPosition = mul(viewProjUnjittered, worldPosition);
    float4 previousWorldPosition = TransformPositionColumns(input.position, input.prevModelColumn0, input.prevModelColumn1, input.prevModelColumn2, input.prevModelColumn3);
    output.position = mul(viewProj, worldPosition);
    output.currentClipPosition = currentClipPosition;
    output.previousClipPosition = mul(prevViewProjUnjittered, previousWorldPosition);
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = normalize(TransformDirectionColumns(input.normal, input.normalColumn0, input.normalColumn1, input.normalColumn2));
    output.worldTangent = float4(normalize(TransformDirectionColumns(input.tangent.xyz, input.normalColumn0, input.normalColumn1, input.normalColumn2)), input.tangent.w);
    output.uv = input.uv;
    return output;
}
