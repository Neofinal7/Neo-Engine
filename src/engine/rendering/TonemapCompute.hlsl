struct DirectionalLightData
{
    float4 direction;
    float4 colorIntensity;
    float4 tuning;
    float4 sun;
};

struct PointLightData
{
    float4 positionRange;
    float4 colorIntensity;
    float4 tuning;
};

struct PostProcessVolumeData
{
    float4 centerExposure;
    float4 extentUnbound;
    float4 gradingPrimary;
    float4 gradingSecondary;
    float4 reserved0;
    float4 reserved1;
    float4 reserved2;
};

cbuffer LightingConstants : register(b0)
{
    float4x4 inverseViewProj;
    float4 cameraPosition;
    float4 skyZenith;
    float4 skyHorizon;
    float4 skyGround;
    float4 skyLight;
    float4 skyLightGround;
    float4 atmosphereParams;
    float4 atmosphereBlendParams;
    DirectionalLightData directionalLights[4];
    PointLightData pointLights[64];
    float4 lightCounts;
    float4 postProcessParams;
};

cbuffer TonemapConstants : register(b1)
{
    uint tonemapOperator;
    float exposureBias;
    float outputGamma;
    float reinhardWhitePoint;
    float acesStrength;
    float acesShoulder;
    float tonemapEnabled;
    uint2 viewportSize;
};

Texture2D<float4> sceneColor : register(t0);
Texture2D<float> sceneDepth : register(t1);
StructuredBuffer<PostProcessVolumeData> postProcessVolumes : register(t2);
RWTexture2D<float4> tonemapOutput : register(u0);

static const float3 kLuminanceWeights = float3(0.2126, 0.7152, 0.0722);

float InterleavedGradientNoise(float2 pixelCoord)
{
    return frac(52.9829189 * frac(dot(pixelCoord, float2(0.06711056, 0.00583715))));
}

float3 ReconstructWorldPosition(float2 uv, float depth)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float4 clip = float4(ndc, depth, 1.0);
    float4 world = mul(inverseViewProj, clip);
    return world.xyz / max(world.w, 0.0001);
}

void ResolvePostProcessVolume(
    float3 worldPosition,
    out float exposure,
    out float brightness,
    out float saturation,
    out float gamma,
    out float highlight,
    out float shadows,
    out float contrast)
{
    exposure = max(postProcessParams.z, 0.0);
    brightness = 1.0;
    saturation = 1.0;
    gamma = 0.580;
    highlight = 2.600;
    shadows = 1.0;
    contrast = 1.0;
    [loop]
    for (int i = 0; i < (int)postProcessParams.x; ++i)
    {
        float3 center = postProcessVolumes[i].centerExposure.xyz;
        float volumeExposure = max(postProcessVolumes[i].centerExposure.w, 0.0);
        float3 extent = max(postProcessVolumes[i].extentUnbound.xyz, float3(0.0, 0.0, 0.0));
        bool unbound = postProcessVolumes[i].extentUnbound.w > 0.5;
        if (unbound || all(abs(worldPosition - center) <= extent))
        {
            exposure = volumeExposure;
            saturation = postProcessVolumes[i].gradingPrimary.x;
            gamma = postProcessVolumes[i].gradingPrimary.y;
            highlight = postProcessVolumes[i].gradingPrimary.z;
            shadows = postProcessVolumes[i].gradingPrimary.w;
            contrast = postProcessVolumes[i].gradingSecondary.x;
            brightness = postProcessVolumes[i].gradingSecondary.y;
        }
    }
}

float3 ApplyExposure(float3 color, float exposure)
{
    return max(color * max(exposure, 0.0), 0.0);
}

float3 ApplySaturation(float3 color, float saturation)
{
    float luminance = dot(color, kLuminanceWeights);
    return lerp(luminance.xxx, color, saturation);
}

float3 ApplyContrast(float3 color, float contrast)
{
    const float3 pivot = 0.18.xxx;
    return (color - pivot) * contrast + pivot;
}

float3 ApplyShadowsAndHighlights(float3 color, float shadows, float highlight)
{
    float luminance = dot(color, kLuminanceWeights);
    float shadowWeight = 1.0 - smoothstep(0.08, 0.55, luminance);
    float highlightWeight = smoothstep(0.40, 0.96, luminance);
    float3 shadowTarget = color * max(shadows, 0.0);
    color = lerp(color, shadowTarget, shadowWeight);
    float3 highlightTarget = color * max(highlight, 0.0);
    color = lerp(color, highlightTarget, highlightWeight);
    return max(color, 0.0.xxx);
}

float3 ApplyMidtones(float3 color, float gamma)
{
    return pow(max(color, 0.0.xxx), 1.0 / max(gamma, 0.001));
}

float3 ApplyBrightness(float3 color, float brightness)
{
    return max(color * max(brightness, 0.0), 0.0.xxx);
}

float3 TonemapReinhard(float3 color)
{
    const float whitePoint = max(reinhardWhitePoint, 0.001);
    const float whitePoint2 = whitePoint * whitePoint;
    const float3 numerator = color * (1.0.xxx + color / whitePoint2);
    return max(numerator / (1.0.xxx + color), 0.0.xxx);
}

float3 RRTAndODTFit(float3 v)
{
    const float3 a = v * (v + 0.0245786) - 0.000090537;
    const float3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return a / b;
}

float3 TonemapACES(float3 color)
{
    const float3x3 ACESInputMat =
    {
        { 0.59719, 0.35458, 0.04823 },
        { 0.07600, 0.90834, 0.01566 },
        { 0.02840, 0.13383, 0.83777 }
    };

    const float3x3 ACESOutputMat =
    {
        {  1.60475, -0.53108, -0.07367 },
        { -0.10208,  1.10813, -0.00605 },
        { -0.00327, -0.07276,  1.07602 }
    };

    const float shoulder = max(acesShoulder, 0.05);
    const float shoulderCompression = 1.0 + shoulder * 0.35;
    const float3 shoulderAdjusted = color / (1.0.xxx + color * (shoulderCompression - 1.0));

    float3 aces = mul(ACESInputMat, shoulderAdjusted);
    aces = RRTAndODTFit(aces);
    aces = mul(ACESOutputMat, aces);
    const float strength = max(acesStrength, 0.0);
    const float3 reinhardBase = TonemapReinhard(color);
    return max(reinhardBase + (aces - reinhardBase) * strength, 0.0.xxx);
}

float3 ApplyTonemapOperator(float3 color)
{
    if (tonemapOperator == 1)
    {
        return TonemapReinhard(color);
    }
    if (tonemapOperator == 2)
    {
        return TonemapACES(color);
    }
    return max(color, 0.0.xxx);
}

void ResolveTonemapOperatorDefaults(
    out float exposureScale,
    out float brightnessScale,
    out float saturationScale,
    out float gammaScale,
    out float contrastScale,
    out float shadowScale,
    out float highlightScale)
{
    exposureScale = 1.0;
    brightnessScale = 1.0;
    saturationScale = 1.0;
    gammaScale = 1.0;
    contrastScale = 1.0;
    shadowScale = 1.0;
    highlightScale = 1.0;

    if (tonemapOperator == 1)
    {
        brightnessScale = 1.40;
    }

    if (tonemapOperator == 2)
    {
        brightnessScale = 1.40;
        gammaScale = 1.20;
    }
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.x >= viewportSize.x || dispatchThreadId.y >= viewportSize.y)
    {
        return;
    }

    float2 uv = (float2(dispatchThreadId.xy) + 0.5) / float2(viewportSize);
    float3 color = max(sceneColor[dispatchThreadId.xy].rgb, 0.0.xxx);

    if (tonemapEnabled < 0.5)
    {
        tonemapOutput[dispatchThreadId.xy] = float4(color, 1.0);
        return;
    }

    float depth = sceneDepth[dispatchThreadId.xy];
    float3 worldPos = depth > 0.00001 ? ReconstructWorldPosition(uv, depth) : cameraPosition.xyz;

    float exposure;
    float brightness;
    float saturation;
    float gamma;
    float highlight;
    float shadows;
    float contrast;
    ResolvePostProcessVolume(worldPos, exposure, brightness, saturation, gamma, highlight, shadows, contrast);

    float operatorExposureScale;
    float operatorBrightnessScale;
    float operatorSaturationScale;
    float operatorGammaScale;
    float operatorContrastScale;
    float operatorShadowScale;
    float operatorHighlightScale;
    ResolveTonemapOperatorDefaults(
        operatorExposureScale,
        operatorBrightnessScale,
        operatorSaturationScale,
        operatorGammaScale,
        operatorContrastScale,
        operatorShadowScale,
        operatorHighlightScale);

    exposure *= operatorExposureScale;
    brightness *= operatorBrightnessScale;
    saturation *= operatorSaturationScale;
    gamma *= operatorGammaScale;
    contrast *= operatorContrastScale;
    shadows *= operatorShadowScale;
    highlight *= operatorHighlightScale;

    float3 exposed = ApplyExposure(color, exposure * max(exposureBias, 0.0));
    float3 mapped = ApplyTonemapOperator(exposed);
    float3 graded = ApplyShadowsAndHighlights(max(mapped, 0.0.xxx), shadows, highlight);
    graded = ApplyBrightness(graded, brightness);
    graded = ApplyMidtones(graded, gamma);
    graded = ApplyContrast(graded, contrast);
    graded = ApplySaturation(graded, saturation);

    float3 display = pow(max(graded, 0.0.xxx), 1.0 / max(outputGamma, 0.001));
    float dither = InterleavedGradientNoise(float2(dispatchThreadId.xy)) - 0.5;
    tonemapOutput[dispatchThreadId.xy] = float4(saturate(display + dither / 255.0), 1.0);
}
