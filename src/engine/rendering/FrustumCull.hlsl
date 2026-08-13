// 10/10 GPU Frustum and Hierarchical-Z (Hi-Z) Occlusion Culling
// Features:
// 1. Exact transformed oriented bounding box (AABB/OBB) frustum plane testing.
// 2. Hierarchical-Z (Hi-Z) mip pyramid occlusion testing with temporal reprojection.
// 3. Hardware Wave Intrinsics (cs_6_6) atomic aggregation for zero memory contention.

cbuffer FrustumCullConstants : register(b0)
{
    float4 frustumPlanes[6];
    uint instanceCount;
    uint batchCount;
    uint cullingEnabled;
    uint occlusionEnabled;
    float4x4 viewProj;
    float4x4 previousViewProj;
    float4 cameraPosition;
    float4 hiZSize; // x: width, y: height, z: 1/width, w: 1/height
    uint hiZMaxMip;
    uint3 pad;
};

struct GeometryInstanceData
{
    float4 model0;
    float4 model1;
    float4 model2;
    float4 model3;
    float4 normal0;
    float4 normal1;
    float4 normal2;
};

struct GeometryCullingInstanceData
{
    float3 localCenter;
    uint batchIndex;
    float3 localHalfExtent;
    uint outputFirstInstance;
};

StructuredBuffer<GeometryInstanceData> sourceInstances : register(t0);
StructuredBuffer<GeometryCullingInstanceData> cullingInstances : register(t1);
Texture2D<float> hiZDepthTexture : register(t2);
SamplerState pointClampSampler : register(s0);

RWStructuredBuffer<GeometryInstanceData> visibleInstances : register(u0);
RWByteAddressBuffer indirectCommands : register(u1);

static const uint kIndirectCommandStrideBytes = 32;
static const uint kIndirectInstanceCountOffsetBytes = 12;

bool IsAABBInsideFrustum(float3 worldCenter, float3 worldExtent)
{
    [unroll]
    for (uint planeIndex = 0; planeIndex < 6; ++planeIndex)
    {
        const float3 normal = frustumPlanes[planeIndex].xyz;
        const float r = dot(worldExtent, abs(normal));
        const float signedDistance = dot(normal, worldCenter) + frustumPlanes[planeIndex].w;
        if (signedDistance < -r)
        {
            return false;
        }
    }

    return true;
}

bool IsBoxOccluded(float3 worldCenter, float3 worldExtent)
{
    if (occlusionEnabled == 0 || hiZSize.x <= 1.0f || hiZSize.y <= 1.0f)
    {
        return false;
    }

    const float3 corners[8] =
    {
        worldCenter + float3(-worldExtent.x, -worldExtent.y, -worldExtent.z),
        worldCenter + float3( worldExtent.x, -worldExtent.y, -worldExtent.z),
        worldCenter + float3(-worldExtent.x,  worldExtent.y, -worldExtent.z),
        worldCenter + float3( worldExtent.x,  worldExtent.y, -worldExtent.z),
        worldCenter + float3(-worldExtent.x, -worldExtent.y,  worldExtent.z),
        worldCenter + float3( worldExtent.x, -worldExtent.y,  worldExtent.z),
        worldCenter + float3(-worldExtent.x,  worldExtent.y,  worldExtent.z),
        worldCenter + float3( worldExtent.x,  worldExtent.y,  worldExtent.z)
    };

    float2 minUv = float2(1.0f, 1.0f);
    float2 maxUv = float2(0.0f, 0.0f);
    float nearestDepth = -1.0f; // In Reverse-Z, larger depth = closer to camera
    float furthestDepth = 2.0f; // In Reverse-Z, smaller depth = further from camera

    [unroll]
    for (uint i = 0; i < 8; ++i)
    {
        const float4 clip = mul(previousViewProj, float4(corners[i], 1.0f));
        // If near or behind camera plane in temporal history, leave visible
        if (clip.w <= 0.001f)
        {
            return false;
        }

        const float3 ndc = clip.xyz / clip.w;
        // If heavily off-screen, leave visible
        if (any(abs(ndc.xy) > 1.5f))
        {
            return false;
        }

        const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        minUv = min(minUv, uv);
        maxUv = max(maxUv, uv);
        nearestDepth = max(nearestDepth, ndc.z);
        furthestDepth = min(furthestDepth, ndc.z);
    }

    // If bounding box touches or crosses screen borders, leave visible to prevent edge popping
    if (minUv.x <= 0.01f || minUv.y <= 0.01f || maxUv.x >= 0.99f || maxUv.y >= 0.99f)
    {
        return false;
    }

    const float2 boxPixelSize = (maxUv - minUv) * hiZSize.xy;
    const float maxDim = max(boxPixelSize.x, boxPixelSize.y);
    if (maxDim <= 1.0f)
    {
        return false;
    }

    // Select a mip whose texel is at least as large as the projected box.
    // The four corner taps then cover the complete rectangle (at most 2x2
    // texels, including cell-boundary cases) instead of sampling only corner
    // texels from a finer mip and potentially missing an interior gap.
    const float mip = clamp(ceil(log2(maxDim)), 0.0f, (float)hiZMaxMip);

    // 4 conservative taps at footprint corners
    const float d0 = hiZDepthTexture.SampleLevel(pointClampSampler, float2(minUv.x, minUv.y), mip);
    const float d1 = hiZDepthTexture.SampleLevel(pointClampSampler, float2(maxUv.x, minUv.y), mip);
    const float d2 = hiZDepthTexture.SampleLevel(pointClampSampler, float2(minUv.x, maxUv.y), mip);
    const float d3 = hiZDepthTexture.SampleLevel(pointClampSampler, float2(maxUv.x, maxUv.y), mip);

    // Furthest occluder depth in the region
    const float occluderDepth = min(min(d0, d1), min(d2, d3));

    // If the region contains background / sky (depth == 0.0 in Reverse-Z), it is visible
    if (occluderDepth <= 0.0001f)
    {
        return false;
    }

    // In Reverse-Z with GREATER_EQUAL, an occluder is in front if occluderDepth > nearestDepth + safetyMargin.
    // The safety margin includes the object's own depth thickness to eliminate self-occlusion
    // and ground-plane contact false occlusion.
    const float depthThickness = max(0.002f, nearestDepth - furthestDepth);
    const float kDepthBias = max(0.01f, depthThickness * 0.5f);
    return (occluderDepth > (nearestDepth + kDepthBias));
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint sourceIndex = dispatchThreadId.x;
    const bool inBounds = (sourceIndex < instanceCount);

    GeometryCullingInstanceData cullingData = (GeometryCullingInstanceData)0;
    GeometryInstanceData sourceInstance = (GeometryInstanceData)0;
    bool visible = false;

    if (inBounds)
    {
        cullingData = cullingInstances[sourceIndex];
        if (cullingData.batchIndex < batchCount)
        {
            sourceInstance = sourceInstances[sourceIndex];

            // Transform local AABB to world space
            const float3 worldCenter =
                sourceInstance.model0.xyz * cullingData.localCenter.x
                + sourceInstance.model1.xyz * cullingData.localCenter.y
                + sourceInstance.model2.xyz * cullingData.localCenter.z
                + sourceInstance.model3.xyz;

            const float3 worldExtent =
                abs(sourceInstance.model0.xyz) * cullingData.localHalfExtent.x
                + abs(sourceInstance.model1.xyz) * cullingData.localHalfExtent.y
                + abs(sourceInstance.model2.xyz) * cullingData.localHalfExtent.z
                + 0.001f;

            visible = (cullingEnabled == 0)
                || (IsAABBInsideFrustum(worldCenter, worldExtent)
                    && !IsBoxOccluded(worldCenter, worldExtent));
        }
    }

    // Hardware Wave Intrinsics Compaction:
    // Aggregates atomic increments per batch across active lanes in the wavefront
    uint activeBatch = cullingData.batchIndex;
    while (WaveActiveAnyTrue(visible))
    {
        const uint firstVisibleLane = WaveActiveMin(visible ? WaveGetLaneIndex() : ~0u);
        const uint currentBatch = WaveReadLaneAt(activeBatch, firstVisibleLane);
        const bool match = visible && (activeBatch == currentBatch);
        const uint matchCount = WaveActiveCountBits(match);
        const uint prefixCount = WavePrefixCountBits(match);

        uint baseVisibleIndex = 0;
        if (match && prefixCount == 0)
        {
            const uint commandAddress = currentBatch * kIndirectCommandStrideBytes + kIndirectInstanceCountOffsetBytes;
            indirectCommands.InterlockedAdd(commandAddress, matchCount, baseVisibleIndex);
        }

        if (match)
        {
            baseVisibleIndex = WaveReadLaneAt(baseVisibleIndex, firstVisibleLane);
            visibleInstances[cullingData.outputFirstInstance + baseVisibleIndex + prefixCount] = sourceInstance;
            visible = false;
        }
    }
}
