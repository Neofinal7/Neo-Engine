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

float InterleavedGradientNoise(float2 pixelCoord)
{
    // Stable screen-space noise helps hide 8-bit banding after the final resolve.
    return frac(52.9829189 * frac(dot(pixelCoord, float2(0.06711056, 0.00583715))));
}

float4 NeighborhoodPS(VSOutput input) : SV_Target
{
    float4 color = SMAANeighborhoodBlendingPS(input.texcoord, input.offset, colorTex, blendTex);
    float dither = InterleavedGradientNoise(input.position.xy) - 0.5;
    color.rgb = max(color.rgb + dither / 255.0, 0.0);
    return color;
}
