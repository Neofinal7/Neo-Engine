TextureCube sourceEnvironment : register(t0);
SamplerState linearSampler : register(s0);

cbuffer PrefilterConstants : register(b0)
{
    float4 prefilterParams0;
    float4 prefilterParams1;
};

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

static const float PI = 3.14159265;

float2 Hammersley(uint index, uint count)
{
    uint bits = (index << 16u) | (index >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    float radicalInverse = float(bits) * 2.3283064365386963e-10;
    return float2(float(index) / float(count), radicalInverse);
}

float3 ImportanceSampleGGX(float2 xi, float roughness, float3 normal)
{
    float a = roughness * roughness;
    float phi = 2.0 * PI * xi.x;
    float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (a * a - 1.0) * xi.y));
    float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));

    float3 halfVector = float3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);

    float3 up = abs(normal.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, normal));
    float3 bitangent = cross(normal, tangent);
    return normalize(tangent * halfVector.x + bitangent * halfVector.y + normal * halfVector.z);
}

float DistributionGGX(float3 n, float3 h, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float ndoth = saturate(dot(n, h));
    float ndoth2 = ndoth * ndoth;
    float denom = ndoth2 * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 1e-6);
}

float3 CubeFaceDirection(float faceIndex, float2 uv)
{
    float2 st = uv * 2.0 - 1.0;
    float3 dir = 0.0.xxx;
    switch ((int)faceIndex)
    {
    case 0: dir = float3(1.0, -st.y, -st.x); break;
    case 1: dir = float3(-1.0, -st.y, st.x); break;
    case 2: dir = float3(st.x, 1.0, st.y); break;
    case 3: dir = float3(st.x, -1.0, -st.y); break;
    case 4: dir = float3(st.x, -st.y, 1.0); break;
    default: dir = float3(-st.x, -st.y, -1.0); break;
    }
    return normalize(dir);
}

uint ResolvePrefilterSampleCount(float roughness)
{
    if (roughness < 0.18)
    {
        return 64u;
    }
    if (roughness < 0.45)
    {
        return 48u;
    }
    if (roughness < 0.75)
    {
        return 28u;
    }
    return 16u;
}

float4 SampleFaceNeighborhood(float faceIndex, float2 uv)
{
    float invResolution = max(prefilterParams1.x, 1e-4);
    float2 texel = invResolution.xx;
    float4 color = sourceEnvironment.SampleLevel(linearSampler, CubeFaceDirection(faceIndex, uv), 0) * 0.40;
    color += sourceEnvironment.SampleLevel(linearSampler, CubeFaceDirection(faceIndex, saturate(uv + float2(-0.5, -0.5) * texel)), 0) * 0.15;
    color += sourceEnvironment.SampleLevel(linearSampler, CubeFaceDirection(faceIndex, saturate(uv + float2(0.5, -0.5) * texel)), 0) * 0.15;
    color += sourceEnvironment.SampleLevel(linearSampler, CubeFaceDirection(faceIndex, saturate(uv + float2(-0.5, 0.5) * texel)), 0) * 0.15;
    color += sourceEnvironment.SampleLevel(linearSampler, CubeFaceDirection(faceIndex, saturate(uv + float2(0.5, 0.5) * texel)), 0) * 0.15;
    return color;
}

float4 main(PSInput input) : SV_Target
{
    float faceIndex = prefilterParams0.x;
    float mipIndex = prefilterParams0.y;
    float maxMip = max(prefilterParams0.z, 1.0);
    float roughness = saturate(mipIndex / maxMip);

    float3 normal = CubeFaceDirection(faceIndex, input.uv);
    if (mipIndex < 0.5)
    {
        return SampleFaceNeighborhood(faceIndex, input.uv);
    }

    float3 viewDir = normal;
    float3 color = 0.0.xxx;
    float totalWeight = 0.0;
    float sourceResolution = 1.0 / max(prefilterParams1.x, 1e-4);
    float sourceTexelSolidAngle = 4.0 * PI / max(6.0 * sourceResolution * sourceResolution, 1.0);

    uint sampleCount = ResolvePrefilterSampleCount(roughness);
    [loop]
    for (uint sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
    {
        float2 xi = Hammersley(sampleIndex, sampleCount);
        float3 halfVector = ImportanceSampleGGX(xi, max(roughness, 0.001), normal);
        float3 lightDir = normalize(2.0 * dot(viewDir, halfVector) * halfVector - viewDir);
        float ndotl = saturate(dot(normal, lightDir));
        if (ndotl > 0.0)
        {
            float ndoth = saturate(dot(normal, halfVector));
            float vdoth = saturate(dot(viewDir, halfVector));
            float distribution = DistributionGGX(normal, halfVector, max(roughness, 0.001));
            float pdf = max((distribution * ndoth) / max(4.0 * vdoth, 1e-4), 1e-4);
            float sampleSolidAngle = 1.0 / max(float(sampleCount) * pdf, 1e-4);
            float sourceMip = roughness <= 0.02
                ? 0.0
                : max(0.0, 0.5 * log2(sampleSolidAngle / max(sourceTexelSolidAngle, 1e-6)));
            color += sourceEnvironment.SampleLevel(linearSampler, lightDir, sourceMip).rgb * ndotl;
            totalWeight += ndotl;
        }
    }

    color /= max(totalWeight, 1e-4);
    return float4(max(color, 0.0.xxx), SampleFaceNeighborhood(faceIndex, input.uv).a);
}
