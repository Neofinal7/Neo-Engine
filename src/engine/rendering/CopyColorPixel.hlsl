Texture2D sceneColor : register(t0);
SamplerState sceneSampler : register(s0);

struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VSOutput input) : SV_Target0
{
    return sceneColor.SampleLevel(sceneSampler, saturate(input.uv), 0.0);
}
