// GPU frustum and current-frame hierarchical-Z (Hi-Z) occlusion culling.
// The Hi-Z image is generated from the current camera's depth prepass, so the
// occlusion test remains valid while the camera is moving.

cbuffer FrustumCullConstants : register(b0)
{
    float4 frustumPlanes[6];
    uint instanceCount;
    uint batchCount;
    uint cullingEnabled;
    uint occlusionEnabled;
    float4x4 viewProj;
    float4 cameraPosition;
    float4 hiZSize; // x: width, y: height, z: 1/width, w: 1/height
    uint hiZMaxMip;
    uint resetOcclusionHistory;
    uint2 pad;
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
RWByteAddressBuffer occlusionHistory : register(u2);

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
        const float4 clip = mul(viewProj, float4(corners[i], 1.0f));
        // If near or behind the camera plane, leave visible. The projected
        // rectangle is not reliable when the box crosses the perspective
        // divide, and a false occlusion result would make the mesh pop.
        if (clip.w <= 0.001f)
        {
            return false;
        }

        const float3 ndc = clip.xyz / clip.w;
        if (ndc.z < 0.0f || ndc.z > 1.0f)
        {
            return false;
        }

        // If heavily off-screen, leave visible.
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

    if (!isfinite(maxDim))
    {
        return false;
    }

    // Select a mip whose texel is at least as large as the projected box.
    // At this level the projected rectangle normally covers at most 2x2
    // texels, but the explicit footprint walk below also handles odd-sized
    // Hi-Z levels and exact cell-boundary cases without missing an interior
    // gap between the four corners.
    const uint mipLevel = min(hiZMaxMip, (uint)ceil(log2(maxDim)));
    const uint2 hiZDimensions = uint2(hiZSize.x, hiZSize.y);
    const uint2 mipSize = max(uint2(1, 1), hiZDimensions >> mipLevel);
    const uint maxMipX = mipSize.x - 1;
    const uint maxMipY = mipSize.y - 1;
    const uint minTexelX = min((uint)floor(minUv.x * (float)mipSize.x), maxMipX);
    const uint minTexelY = min((uint)floor(minUv.y * (float)mipSize.y), maxMipY);
    const uint maxTexelX = min((uint)floor(maxUv.x * (float)mipSize.x), maxMipX);
    const uint maxTexelY = min((uint)floor(maxUv.y * (float)mipSize.y), maxMipY);

    if (minTexelX > maxTexelX || minTexelY > maxTexelY)
    {
        return false;
    }

    float occluderDepth = 1.0f;
    [loop]
    for (uint y = minTexelY; y <= maxTexelY; ++y)
    {
        [loop]
        for (uint x = minTexelX; x <= maxTexelX; ++x)
        {
            const float sampleDepth = hiZDepthTexture.Load(int3(int2(x, y), (int)mipLevel));
            // Reverse-Z sky/clear depth is zero. One zero sample means the
            // rectangle is not fully covered by an occluder, so fail open.
            if (!isfinite(sampleDepth) || sampleDepth <= 0.0001f)
            {
                return false;
            }
            occluderDepth = min(occluderDepth, sampleDepth);
        }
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

            if (cullingEnabled == 0)
            {
                occlusionHistory.Store(sourceIndex * 4, 0u);
                visible = true;
            }
            else
            {
                const bool insideFrustum = IsAABBInsideFrustum(worldCenter, worldExtent);
                if (!insideFrustum)
                {
                    // A frustum miss is not an occlusion result. Reset the
                    // hysteresis bit so a later re-entry starts visible.
                    occlusionHistory.Store(sourceIndex * 4, 0u);
                    visible = false;
                }
                else if (occlusionEnabled == 0)
                {
                    occlusionHistory.Store(sourceIndex * 4, 0u);
                    visible = true;
                }
                else
                {
                    const bool occludedThisFrame = IsBoxOccluded(worldCenter, worldExtent);
                    const bool occludedLastFrame = resetOcclusionHistory == 0
                        && occlusionHistory.Load(sourceIndex * 4) != 0;
                    occlusionHistory.Store(sourceIndex * 4, occludedThisFrame ? 1u : 0u);

                    // One-frame hysteresis: the first occluded result stays
                    // visible, while visibility is restored immediately when
                    // the current result is visible.
                    visible = !occludedThisFrame || !occludedLastFrame;
                }
            }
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
