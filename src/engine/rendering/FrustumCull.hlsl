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

// The source instance stream is a raw view so the culling pass can fetch only
// the model columns for every candidate. The normal columns are fetched only
// for instances that survive culling and are written to the compacted stream.
ByteAddressBuffer sourceInstances : register(t0);
StructuredBuffer<GeometryCullingInstanceData> cullingInstances : register(t1);
Texture2D<float> hiZDepthTexture : register(t2);
SamplerState pointClampSampler : register(s0);

RWStructuredBuffer<GeometryInstanceData> visibleInstances : register(u0);
RWByteAddressBuffer indirectCommands : register(u1);
RWByteAddressBuffer occlusionHistory : register(u2);

static const uint kIndirectCommandStrideBytes = 32;
static const uint kIndirectInstanceCountOffsetBytes = 12;
static const uint kGeometryInstanceStrideBytes = 112;
static const uint kGeometryInstanceNormal0OffsetBytes = 64;
static const uint kGeometryInstanceNormal1OffsetBytes = 80;
static const uint kGeometryInstanceNormal2OffsetBytes = 96;

bool IsAABBInsideFrustum(float3 worldCenter, float3 worldExtent)
{
    // The L1 radius is a conservative bound for every normalized frustum
    // plane. It lets parked/off-screen instances reject before paying for the
    // per-plane abs/dot support-radius calculation, while the exact AABB test
    // below still decides every non-rejected instance.
    const float conservativeRadius = worldExtent.x + worldExtent.y + worldExtent.z;
    [unroll]
    for (uint planeIndex = 0; planeIndex < 6; ++planeIndex)
    {
        const float3 normal = frustumPlanes[planeIndex].xyz;
        const float signedDistance = dot(normal, worldCenter) + frustumPlanes[planeIndex].w;
        if (signedDistance < -conservativeRadius)
        {
            return false;
        }

        const float r = dot(worldExtent, abs(normal));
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

    // With mipLevel = ceil(log2(maxDim)), the projected footprint spans at
    // most two texels per axis. The max-mip clamp reduces it to one texel at
    // the final level. Keep the exact row-major sample order of the previous
    // footprint walk, but express it as four predicated loads so the compiler
    // does not carry dynamic nested-loop state for every instance.
    float occluderDepth = 1.0f;
    const int mip = (int)mipLevel;
    const int minX = (int)minTexelX;
    const int maxX = (int)maxTexelX;
    const int minY = (int)minTexelY;
    const int maxY = (int)maxTexelY;

    const float sample00 = hiZDepthTexture.Load(int3(minX, minY, mip));
    if (!isfinite(sample00) || sample00 <= 0.0001f)
    {
        return false;
    }
    occluderDepth = min(occluderDepth, sample00);

    if (maxX != minX)
    {
        const float sample10 = hiZDepthTexture.Load(int3(maxX, minY, mip));
        if (!isfinite(sample10) || sample10 <= 0.0001f)
        {
            return false;
        }
        occluderDepth = min(occluderDepth, sample10);
    }

    if (maxY != minY)
    {
        const float sample01 = hiZDepthTexture.Load(int3(minX, maxY, mip));
        if (!isfinite(sample01) || sample01 <= 0.0001f)
        {
            return false;
        }
        occluderDepth = min(occluderDepth, sample01);

        if (maxX != minX)
        {
            const float sample11 = hiZDepthTexture.Load(int3(maxX, maxY, mip));
            if (!isfinite(sample11) || sample11 <= 0.0001f)
            {
                return false;
            }
            occluderDepth = min(occluderDepth, sample11);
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
    float4 model0 = 0.0f;
    float4 model1 = 0.0f;
    float4 model2 = 0.0f;
    float4 model3 = 0.0f;
    uint sourceAddress = 0;
    bool visible = false;

    if (inBounds)
    {
        cullingData = cullingInstances[sourceIndex];
        if (cullingData.batchIndex < batchCount)
        {
            sourceAddress = sourceIndex * kGeometryInstanceStrideBytes;
            model0 = asfloat(sourceInstances.Load4(sourceAddress));
            model1 = asfloat(sourceInstances.Load4(sourceAddress + 16));
            model2 = asfloat(sourceInstances.Load4(sourceAddress + 32));
            model3 = asfloat(sourceInstances.Load4(sourceAddress + 48));

            // Transform local AABB to world space
            const float3 worldCenter =
                model0.xyz * cullingData.localCenter.x
                + model1.xyz * cullingData.localCenter.y
                + model2.xyz * cullingData.localCenter.z
                + model3.xyz;

            const float3 worldExtent =
                abs(model0.xyz) * cullingData.localHalfExtent.x
                + abs(model1.xyz) * cullingData.localHalfExtent.y
                + abs(model2.xyz) * cullingData.localHalfExtent.z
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
            GeometryInstanceData sourceInstance = (GeometryInstanceData)0;
            sourceInstance.model0 = model0;
            sourceInstance.model1 = model1;
            sourceInstance.model2 = model2;
            sourceInstance.model3 = model3;
            sourceInstance.normal0 = asfloat(sourceInstances.Load4(sourceAddress + kGeometryInstanceNormal0OffsetBytes));
            sourceInstance.normal1 = asfloat(sourceInstances.Load4(sourceAddress + kGeometryInstanceNormal1OffsetBytes));
            sourceInstance.normal2 = asfloat(sourceInstances.Load4(sourceAddress + kGeometryInstanceNormal2OffsetBytes));
            visibleInstances[cullingData.outputFirstInstance + baseVisibleIndex + prefixCount] = sourceInstance;
            visible = false;
        }
    }
}
