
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
    float4 position : POSITION;
    float4 normal : NORMAL;
    float4 color : COLOR0;
};

struct VSOutput
{
    float4 position : SV_Position;
    float4 color : COLOR0;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.position = mul(viewProjUnjittered, float4(input.position.xyz, 1.0));
    output.color = input.color;
    return output;
}
