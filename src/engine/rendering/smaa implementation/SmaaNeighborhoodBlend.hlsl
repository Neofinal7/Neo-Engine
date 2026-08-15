cbuffer SmaaConstants : register(b0)
{
    float4 rtMetrics;
    float4 subsampleIndices;
};

#define SMAA_RT_METRICS rtMetrics
#define SMAA_HLSL_4
#include "SMAA.hlsl"

Texture2D colorTex : register(t0);
Texture2D blendTex : register(t1);

struct VSOutput
{
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
    float4 offset : TEXCOORD1;
};

VSOutput NeighborhoodVS(uint vertexId : SV_VertexID)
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
    SMAANeighborhoodBlendingVS(output.texcoord, output.offset);
    return output;
}

float4 NeighborhoodPS(VSOutput input) : SV_Target
{
    // Keep the anti-aliasing resolve scene-referred and linear. Final-output
    // dithering belongs after tone mapping, where it matches the 10-bit target.
    return SMAANeighborhoodBlendingPS(input.texcoord, input.offset, colorTex, blendTex);
}
