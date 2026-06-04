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
    const float outlinePixels = 3.0;
    const float normalProbeWorldDistance = 0.05;

    float4 worldPosition = TransformPositionColumns(input.position, input.modelColumn0, input.modelColumn1, input.modelColumn2, input.modelColumn3);
    float3 worldNormal = normalize(TransformDirectionColumns(input.normal, input.normalColumn0, input.normalColumn1, input.normalColumn2));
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
