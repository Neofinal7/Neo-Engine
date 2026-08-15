// Scene-referred auto exposure reduction. This fullscreen pass writes one
// temporally-adapted EV value into an R16_FLOAT history target.

cbuffer AutoExposureConstants : register(b0)
{
    float minimumEv;
    float maximumEv;
    float exposureCompensation;
    float speedToBright;
    float speedToDark;
    float deltaSeconds;
    float historyValid;
    float frameJitter;
};

Texture2D<float4> sceneColor : register(t0);
Texture2D<float> previousExposure : register(t1);
SamplerState sceneSampler : register(s0);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

static const float3 kRec709Luminance = float3(0.2126, 0.7152, 0.0722);

float4 main(PSInput input) : SV_Target
{
    // A rotated 8x8 log-luminance grid costs only one tiny fullscreen draw,
    // avoids readback stalls, and has enough spatial coverage for stable
    // exposure in the editor viewport. Center samples receive slightly more
    // weight so a small bright border does not dominate the frame.
    float rotation = frac(frameJitter * 0.754877666);
    float totalWeight = 0.0;
    float totalLogLuminance = 0.0;

    [unroll]
    for (uint y = 0; y < 8; ++y)
    {
        [unroll]
        for (uint x = 0; x < 8; ++x)
        {
            const float2 gridUv = (float2(x, y) + 0.5) / 8.0;
            const float2 sampleUv = frac(gridUv + float2(rotation, rotation * 0.618033989));
            const float luminance = clamp(dot(max(sceneColor.SampleLevel(sceneSampler, sampleUv, 0).rgb, 0.0), kRec709Luminance), 1e-4, 65504.0);
            const float centerDistance = length(gridUv - 0.5);
            const float weight = lerp(1.0, 0.35, saturate(centerDistance * 2.0));
            totalLogLuminance += log2(luminance) * weight;
            totalWeight += weight;
        }
    }

    const float averageLuminance = exp2(totalLogLuminance / max(totalWeight, 1e-4));
    // Positive exposure compensation brightens the displayed image, matching
    // camera exposure-compensation convention while this value remains an EV.
    const float targetEv = clamp(log2(averageLuminance / 0.18) - exposureCompensation, minimumEv, maximumEv);
    const float previousEv = historyValid > 0.5
        ? previousExposure.SampleLevel(sceneSampler, float2(0.5, 0.5), 0)
        : targetEv;

    // Increasing EV darkens the display; decreasing it brightens the display.
    const float adaptationSpeed = targetEv > previousEv ? speedToDark : speedToBright;
    const float adaptation = 1.0 - exp(-max(adaptationSpeed, 0.0) * clamp(deltaSeconds, 0.0, 0.25));
    const float adaptedEv = lerp(previousEv, targetEv, saturate(adaptation));
    return float4(adaptedEv, 0.0, 0.0, 1.0);
}
