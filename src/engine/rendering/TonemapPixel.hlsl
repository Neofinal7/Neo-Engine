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
    float tonemapPadding0;
    float tonemapPadding1;
};

Texture2D sceneColor : register(t0);
Texture2D sceneDepth : register(t1);
StructuredBuffer<PostProcessVolumeData> postProcessVolumes : register(t2);
SamplerState sceneSampler : register(s0);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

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
    gamma = 1.0;
    highlight = 1.0;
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
    float luminance = dot(color, float3(0.2126, 0.7152, 0.0722));
    return lerp(luminance.xxx, color, saturation);
}

float3 ApplyContrast(float3 color, float contrast)
{
    // Use a filmic pivot near linear mid-gray to avoid washed highlights.
    const float3 pivot = 0.18.xxx;
    return (color - pivot) * contrast + pivot;
}

float3 ApplyShadowsAndHighlights(float3 color, float shadows, float highlight)
{
    float luminance = dot(color, float3(0.2126, 0.7152, 0.0722));
    float shadowWeight = 1.0 - smoothstep(0.08, 0.55, luminance);
    float highlightWeight = smoothstep(0.40, 0.96, luminance);

    // Shadows: lift/compress only in dark regions.
    float3 shadowTarget = shadows >= 1.0
        ? color + (1.0.xxx - color) * (shadows - 1.0)
        : color * shadows;
    color = lerp(color, shadowTarget, shadowWeight);

    // Highlights: recover/compress only in bright regions.
    float3 highlightTarget = highlight >= 1.0
        ? color + (1.0.xxx - color) * (highlight - 1.0)
        : color * highlight;
    color = lerp(color, highlightTarget, highlightWeight);

    return saturate(color);
}

float3 ApplyMidtones(float3 color, float gamma)
{
    // Gamma parameter acts as midtone shaping in display-linear space.
    return pow(saturate(color), 1.0 / max(gamma, 0.001));
}

float3 ApplyBrightness(float3 color, float brightness)
{
    return max(color * max(brightness, 0.0), 0.0.xxx);
}

float3 TonemapReinhard(float3 color)
{
    // Luminance-preserving extended Reinhard with a scene white point.
    // This keeps chroma stable and offers a softer shoulder than per-channel Reinhard.
    const float whitePoint = max(reinhardWhitePoint, 0.001);
    const float whitePoint2 = whitePoint * whitePoint;
    const float luminance = max(dot(color, float3(0.2126, 0.7152, 0.0722)), 1e-5);
    const float mappedLuminance = (luminance * (1.0 + luminance / whitePoint2)) / (1.0 + luminance);
    const float scale = mappedLuminance / luminance;
    return max(color * scale, 0.0.xxx);
}

float3 RRTAndODTFit(float3 v)
{
    const float3 a = v * (v + 0.0245786) - 0.000090537;
    const float3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return a / b;
}

float3 TonemapACES(float3 color)
{
    // Matrix-based ACES filmic fit (Stephen Hill style), closer to RRT+ODT behavior
    // than the common 5-constant approximation.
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

    const float shoulder = max(acesShoulder, 0.001);
    const float3 shoulderAdjusted = color / (1.0.xxx + color * max(shoulder - 1.0, 0.0));

    float3 aces = mul(ACESInputMat, shoulderAdjusted);
    aces = RRTAndODTFit(aces);
    aces = mul(ACESOutputMat, aces);
    const float strength = max(acesStrength, 0.0);
    const float3 reinhardBase = TonemapReinhard(color);
    return saturate(reinhardBase + (aces - reinhardBase) * strength);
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
    out float saturationScale,
    out float gammaScale,
    out float contrastScale,
    out float shadowScale,
    out float highlightScale)
{
    exposureScale = 1.0;
    saturationScale = 1.0;
    gammaScale = 1.0;
    contrastScale = 1.0;
    shadowScale = 1.0;
    highlightScale = 1.0;

    // Calibrated defaults so tonemapped output is usable at neutral volume settings.
    if (tonemapOperator == 1) // Reinhard
    {
        exposureScale = 0.52;
        saturationScale = 1.10;
        gammaScale = 0.76;
        contrastScale = 1.10;
        shadowScale = 1.04;
        highlightScale = 0.95;
    }
    else if (tonemapOperator == 2) // ACES
    {
        exposureScale = 0.44;
        saturationScale = 1.08;
        gammaScale = 0.72;
        contrastScale = 1.08;
        shadowScale = 1.03;
        highlightScale = 0.96;
    }
}

float4 main(PSInput input) : SV_Target
{
    float3 hdrColor = max(sceneColor.Sample(sceneSampler, input.uv).rgb, 0.0.xxx);
    float depth = sceneDepth.Sample(sceneSampler, input.uv).r;
    float3 worldPos = depth > 0.00001 ? ReconstructWorldPosition(input.uv, depth) : cameraPosition.xyz;

    float exposure;
    float brightness;
    float saturation;
    float gamma;
    float highlight;
    float shadows;
    float contrast;
    ResolvePostProcessVolume(worldPos, exposure, brightness, saturation, gamma, highlight, shadows, contrast);

    float operatorExposureScale;
    float operatorSaturationScale;
    float operatorGammaScale;
    float operatorContrastScale;
    float operatorShadowScale;
    float operatorHighlightScale;
    ResolveTonemapOperatorDefaults(
        operatorExposureScale,
        operatorSaturationScale,
        operatorGammaScale,
        operatorContrastScale,
        operatorShadowScale,
        operatorHighlightScale);

    exposure *= operatorExposureScale;
    saturation *= operatorSaturationScale;
    gamma *= operatorGammaScale;
    contrast *= operatorContrastScale;
    shadows *= operatorShadowScale;
    highlight *= operatorHighlightScale;

    // Keep physical lighting in HDR. Only exposure happens before tonemapping.
    float3 exposed = ApplyExposure(hdrColor, exposure * max(exposureBias, 0.0));
    float3 mapped = ApplyTonemapOperator(exposed);

    // Grade in post-tonemap display-linear space so controls remain stable.
    float3 graded = ApplyShadowsAndHighlights(saturate(mapped), shadows, highlight);
    graded = ApplyBrightness(graded, brightness);
    graded = ApplyMidtones(graded, gamma);
    graded = ApplyContrast(graded, contrast);
    graded = ApplySaturation(graded, saturation);

    float3 display = pow(saturate(graded), 1.0 / max(outputGamma, 0.001));
    return float4(display, 1.0);
}
