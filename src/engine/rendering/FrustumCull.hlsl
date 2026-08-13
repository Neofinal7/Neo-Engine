// GPU-driven conservative frustum culling for the scene's instanced geometry.
// The source and destination instance layouts intentionally match the input
// layout consumed by GeometryVertex.hlsl (7 float4 values / 112 bytes).

cbuffer FrustumCullConstants : register(b0)
{
    float4 frustumPlanes[6];
    uint instanceCount;
    uint batchCount;
    uint cullingEnabled;
    uint occlusionEnabled;
    float4x4 viewProj;
    float4 cameraForward;
    float4 cameraRight;
    float4 cameraUp;
    float4 viewportSize;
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
    float4 boundsCenterRadius;
    uint batchIndex;
    uint outputFirstInstance;
    uint2 reserved;
};

StructuredBuffer<GeometryInstanceData> sourceInstances : register(t0);
StructuredBuffer<GeometryCullingInstanceData> cullingInstances : register(t1);
Texture2D<float> previousSceneDepth : register(t2);
RWStructuredBuffer<GeometryInstanceData> visibleInstances : register(u0);
RWByteAddressBuffer indirectCommands : register(u1);

static const uint kIndirectCommandStrideBytes = 32;
static const uint kIndirectInstanceCountOffsetBytes = 12;

bool IsSphereInsideFrustum(float3 center, float radius)
{
    [unroll]
    for (uint planeIndex = 0; planeIndex < 6; ++planeIndex)
    {
        const float signedDistance = dot(frustumPlanes[planeIndex].xyz, center) + frustumPlanes[planeIndex].w;
        if (signedDistance < -radius)
        {
            return false;
        }
    }

    return true;
}

bool ProjectToNdc(float3 worldPosition, out float2 ndc)
{
    const float4 clipPosition = mul(viewProj, float4(worldPosition, 1.0f));
    if (clipPosition.w <= 0.0001f)
    {
        ndc = 0.0f;
        return false;
    }

    ndc = clipPosition.xy / clipPosition.w;
    return all(abs(ndc) <= 100000.0f);
}

bool IsSphereOccluded(float3 center, float radius)
{
    if (occlusionEnabled == 0 || viewportSize.x <= 1.0f || viewportSize.y <= 1.0f)
    {
        return false;
    }

    float2 projectedCenter;
    float2 projectedRight;
    float2 projectedLeft;
    float2 projectedUp;
    float2 projectedDown;
    if (!ProjectToNdc(center, projectedCenter)
        || !ProjectToNdc(center + cameraRight.xyz * radius, projectedRight)
        || !ProjectToNdc(center - cameraRight.xyz * radius, projectedLeft)
        || !ProjectToNdc(center + cameraUp.xyz * radius, projectedUp)
        || !ProjectToNdc(center - cameraUp.xyz * radius, projectedDown))
    {
        return false;
    }

    float2 minNdc = min(projectedCenter, min(min(projectedRight, projectedLeft), min(projectedUp, projectedDown)));
    float2 maxNdc = max(projectedCenter, max(max(projectedRight, projectedLeft), max(projectedUp, projectedDown)));
    minNdc -= viewportSize.zw * 2.0f;
    maxNdc += viewportSize.zw * 2.0f;

    const float2 screenMin = float2(
        (minNdc.x * 0.5f + 0.5f) * viewportSize.x,
        (0.5f - maxNdc.y * 0.5f) * viewportSize.y);
    const float2 screenMax = float2(
        (maxNdc.x * 0.5f + 0.5f) * viewportSize.x,
        (0.5f - minNdc.y * 0.5f) * viewportSize.y);
    // Clamping samples to the border is not conservative when the projected
    // sphere crosses the viewport edge: the border pixel can belong to an
    // unrelated occluder while a visible part of the sphere is off-screen.
    // Frustum culling already handles the off-screen portion, so leave these
    // edge-touching objects visible for temporal occlusion.
    if (screenMin.x < 0.0f
        || screenMin.y < 0.0f
        || screenMax.x >= viewportSize.x
        || screenMax.y >= viewportSize.y)
    {
        return false;
    }
    const float2 screenExtent = screenMax - screenMin;
    // A single low-resolution sample pattern is not conservative for very
    // large objects. Leave those objects to the depth test in the geometry
    // pass instead of risking a visible pop at their silhouette.
    if (screenExtent.x > viewportSize.x * 0.45f || screenExtent.y > viewportSize.y * 0.45f)
    {
        return false;
    }

    const float4 nearestClipPosition = mul(
        viewProj,
        float4(center - cameraForward.xyz * radius, 1.0f));
    if (nearestClipPosition.w <= 0.0001f)
    {
        return false;
    }

    const float nearestDepth = nearestClipPosition.z / nearestClipPosition.w;
    if (nearestDepth <= 0.0001f || nearestDepth > 1.0001f)
    {
        return false;
    }

    const int2 maxPixel = int2(viewportSize.xy) - 1;
    const float kDepthBias = 0.003f;
    [unroll]
    for (uint sampleY = 0; sampleY < 5; ++sampleY)
    {
        const float y = (float)sampleY * 0.25f;
        [unroll]
        for (uint sampleX = 0; sampleX < 5; ++sampleX)
        {
            const float x = (float)sampleX * 0.25f;
            const float2 samplePosition = clamp(lerp(screenMin, screenMax, float2(x, y)), 0.0f, viewportSize.xy - 1.0f);
            const int2 pixel = clamp(int2(samplePosition), int2(0, 0), maxPixel);
            const float occluderDepth = previousSceneDepth.Load(int3(pixel, 0));
            // Neo uses reverse-Z with GREATER_EQUAL: a larger depth value is
            // closer to the camera. Every sample must contain a clearly nearer
            // surface before this sphere can be rejected.
            if (occluderDepth <= nearestDepth + kDepthBias)
            {
                return false;
            }
        }
    }

    return true;
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint sourceIndex = dispatchThreadId.x;
    if (sourceIndex >= instanceCount)
    {
        return;
    }

    const GeometryCullingInstanceData cullingData = cullingInstances[sourceIndex];
    if (cullingData.batchIndex >= batchCount)
    {
        return;
    }

    const GeometryInstanceData sourceInstance = sourceInstances[sourceIndex];
    const float3 worldCenter =
        sourceInstance.model0.xyz * cullingData.boundsCenterRadius.x
        + sourceInstance.model1.xyz * cullingData.boundsCenterRadius.y
        + sourceInstance.model2.xyz * cullingData.boundsCenterRadius.z
        + sourceInstance.model3.xyz;
    const float largestScale = max(
        max(length(sourceInstance.model0.xyz), length(sourceInstance.model1.xyz)),
        length(sourceInstance.model2.xyz));
    // A small conservative margin prevents precision at a frustum plane from
    // producing a visible one-pixel pop. The sphere remains conservative under
    // arbitrary rotation and non-uniform scale.
    const float worldRadius = abs(cullingData.boundsCenterRadius.w) * largestScale + 0.001f;
    const bool visible = cullingEnabled == 0
        || (IsSphereInsideFrustum(worldCenter, worldRadius)
            && !IsSphereOccluded(worldCenter, worldRadius));
    if (!visible)
    {
        return;
    }

    const uint commandAddress = cullingData.batchIndex * kIndirectCommandStrideBytes
        + kIndirectInstanceCountOffsetBytes;
    uint visibleBatchIndex = 0;
    indirectCommands.InterlockedAdd(commandAddress, 1, visibleBatchIndex);
    visibleInstances[cullingData.outputFirstInstance + visibleBatchIndex] = sourceInstance;
}
