cbuffer SmaaConstants : register(b0)
{
    float4 rtMetrics;
    float4 subsampleIndices;
};

#define SMAA_RT_METRICS rtMetrics
#define SMAA_HLSL_4
#define SMAA_PRESET_HIGH
#include "SMAA.hlsl"

Texture2D colorTex : register(t0);

struct VSOutput
{
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
    float4 offset[3] : TEXCOORD1;
};

VSOutput EdgeDetectionVS(uint vertexId : SV_VertexID)
{
    float2 positions[3] =
    {
        float2(-1.0, -1.0),
        float2(-1.0, 3.0),
        float2(3.0, -1.0)
    };

    float2 uvs[3] =
    {
        float2(0.0, 1.0),
        float2(0.0, -1.0),
        float2(2.0, 1.0)
    };

    VSOutput output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    output.texcoord = uvs[vertexId];
    SMAAEdgeDetectionVS(output.texcoord, output.offset);
    return output;
}

float2 EdgeDetectionPS(VSOutput input) : SV_Target
{
    return SMAALumaEdgeDetectionPS(input.texcoord, input.offset, colorTex);
}
