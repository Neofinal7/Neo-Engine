cbuffer SceneFrameConstants : register(b0)
{
    float4x4 viewProj;
    float4 cameraPosition;
    float4 viewportSize;
    float4 timeSeconds;
};

cbuffer ObjectConstants : register(b1)
{
    uint4 textureDescriptorIndices0;
    uint4 textureDescriptorIndices1;
    float4 materialBaseColor;
    float4 materialPbr;
    float4 materialAdjust;
    float4 materialTextureFlags;
};

Texture2D materialTextures[8192] : register(t0);
SamplerState materialSampler : register(s0);

uint ClampTextureDescriptorIndex(uint index)
{
    return min(index, 8191u);
}

float4 SampleMaterialTexture(uint descriptorIndex, float2 uv)
{
    return materialTextures[ClampTextureDescriptorIndex(descriptorIndex)].Sample(materialSampler, uv);
}

float4 SampleBaseColorTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.x, uv);
}

float4 SampleNormalTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.y, uv);
}

struct VSOutput
{
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float4 worldTangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 color : COLOR0;
};

struct PSOutput
{
    float4 albedo : SV_Target0;
    float4 normalRoughness : SV_Target1;
    float4 material : SV_Target2;
};

PSOutput main(VSOutput input)
{
    float4 texColor = SampleBaseColorTexture(input.uv);

    // Alpha Cutout Discard for foliage, leaves, saplings, flowers, and cutout glass
    const float alphaCutoff = 0.5f;
    clip(texColor.a - alphaCutoff);

    // Vertex color tinting (e.g. biome grass/foliage color)
    float3 baseColor = texColor.rgb * materialBaseColor.rgb * input.color.rgb;

    // Smooth Vertex Ambient Occlusion (input.color.a contains the 0.0 to 1.0 AO factor)
    // We apply an artistic curve to prevent total black pitch in deep corners while retaining deep contrast
    float ao = clamp(input.color.a, 0.0f, 1.0f);
    float aoFactor = lerp(0.25f, 1.0f, ao);
    baseColor *= aoFactor;

    // Material adjustment (brightness & saturation)
    float luminance = dot(baseColor, float3(0.2126f, 0.7152f, 0.0722f));
    baseColor = max(lerp(luminance.xxx, baseColor, max(materialAdjust.y, 0.0f)) * max(materialAdjust.x, 0.0f), 0.0f.xxx);

    float3 normal = normalize(input.worldNormal);
    float roughness = clamp(materialPbr.x > 0.0f ? materialPbr.x : 0.85f, 0.02f, 1.0f);
    float metallic = saturate(materialPbr.y);
    float specular = saturate(materialPbr.z > 0.0f ? materialPbr.z : 0.35f);

    PSOutput output;
    output.albedo = float4(baseColor, 1.0f);
    output.normalRoughness = float4(normal * 0.5f + 0.5f, roughness);
    output.material = float4(metallic, roughness * roughness, specular, 1.0f);
    return output;
}
