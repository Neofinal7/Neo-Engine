cbuffer SmaaConstants : register(b0)
{
    float4 rtMetrics;
    float4 subsampleIndices;
};

#define SMAA_RT_METRICS rtMetrics
#define SMAA_HLSL_4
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

float3 LinearToSrgbForSmaa(float3 color)
{
    const float3 safeColor = max(color, 0.0);
    const float3 higher = 1.055 * pow(safeColor, (1.0 / 2.4).xxx) - 0.055;
    const float3 lower = safeColor * 12.92;
    return lerp(lower, higher, step(0.0031308.xxx, safeColor));
}

float SmaaGammaCorrectedLuma(float2 uv)
{
    const float3 linearHdr = max(SMAASamplePoint(colorTex, uv).rgb, 0.0);
    // A compact display proxy keeps the stock SMAA threshold meaningful for
    // HDR highlights; otherwise two values far above display white create
    // exaggerated edges that the final tone curve would not show.
    const float3 displayProxy = linearHdr / (1.0 + linearHdr);
    return dot(LinearToSrgbForSmaa(displayProxy), float3(0.2126, 0.7152, 0.0722));
}

float2 SmaaLinearHdrLumaEdgeDetectionPS(float2 texcoord, float4 offset[3])
{
    // The canonical SMAA luma pass explicitly requires gamma-corrected input.
    // The scene target is intentionally linear HDR, so encode only for edge
    // classification. Neighborhood blending still happens in linear HDR.
    const float2 threshold = float2(SMAA_THRESHOLD, SMAA_THRESHOLD);
    const float luma = SmaaGammaCorrectedLuma(texcoord);
    const float left = SmaaGammaCorrectedLuma(offset[0].xy);
    const float top = SmaaGammaCorrectedLuma(offset[0].zw);

    float4 delta;
    delta.xy = abs(luma - float2(left, top));
    float2 edges = step(threshold, delta.xy);
    if (dot(edges, float2(1.0, 1.0)) == 0.0)
    {
        discard;
    }

    const float right = SmaaGammaCorrectedLuma(offset[1].xy);
    const float bottom = SmaaGammaCorrectedLuma(offset[1].zw);
    delta.zw = abs(luma - float2(right, bottom));
    float2 maximumDelta = max(delta.xy, delta.zw);

    const float leftLeft = SmaaGammaCorrectedLuma(offset[2].xy);
    const float topTop = SmaaGammaCorrectedLuma(offset[2].zw);
    delta.zw = abs(float2(left, top) - float2(leftLeft, topTop));
    maximumDelta = max(maximumDelta, delta.zw);
    const float finalDelta = max(maximumDelta.x, maximumDelta.y);
    edges *= step(finalDelta, SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * delta.xy);
    return edges;
}

float2 EdgeDetectionPS(VSOutput input) : SV_Target
{
    return SmaaLinearHdrLumaEdgeDetectionPS(input.texcoord, input.offset);
}
