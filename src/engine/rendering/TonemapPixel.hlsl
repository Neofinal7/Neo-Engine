// Scene-referred HDR grading, tone mapping, and the final SDR display encode.
// Every tone operator returns linear display RGB. The output transfer function
// therefore runs exactly once, after all scene-referred operations.

cbuffer TonemapConstants : register(b1)
{
    uint tonemapOperator;             // 0: linear clip, 1: AgX, 2: ACES fitted, 3: Hable, 4: PBR Neutral, 5: Uchimura, 6: Reinhard
    uint agxLook;                     // 0: Default, 1: Punchy, 2: Golden
    uint displayTransferFunction;     // 0: IEC 61966-2-1 sRGB, 1: pure gamma
    uint ditherMode;                  // 0: Off, 1: 10-bit TPDF interleaved-gradient noise

    float manualExposureEv;           // Post-process-volume EV plus global bias
    float autoExposureEnabled;
    float outputGamma;
    uint ditherFrameIndex;

    float4 whiteBalanceRow0;
    float4 whiteBalanceRow1;
    float4 whiteBalanceRow2;

    float contrast;                   // Log-space contrast factor (1.0 = neutral)
    float saturation;                 // Luminance-preserving saturation (1.0 = neutral)
    float shadows;                    // Scene-referred shadow lift/gain (1.0 = neutral)
    float highlights;                 // Scene-referred highlight gain (1.0 = neutral)

    float brightness;                 // Scene-referred post gain (1.0 = neutral)
    float midtoneGamma;               // Luminance exponent pivoted at 0.18 (1.0 = neutral)
    float reinhardWhitePoint;
    float reserved0;
};

Texture2D<float4> sceneColor : register(t0);
Texture2D<float> autoExposureTexture : register(t1);
SamplerState sceneSampler : register(s0);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

static const float3 kRec709Luminance = float3(0.2126, 0.7152, 0.0722);

// -----------------------------------------------------------------------------
// Display transfer and final-output dithering
// -----------------------------------------------------------------------------

float3 LinearToSrgb(float3 color)
{
    const float3 safeColor = max(color, 0.0);
    const float3 higher = 1.055 * pow(safeColor, (1.0 / 2.4).xxx) - 0.055;
    const float3 lower = safeColor * 12.92;
    return lerp(lower, higher, step(0.0031308.xxx, safeColor));
}

float3 EncodeDisplay(float3 color)
{
    if (displayTransferFunction == 0)
    {
        return LinearToSrgb(color);
    }
    return pow(max(color, 0.0), 1.0 / max(outputGamma, 0.001));
}

float InterleavedGradientNoise(float2 pixelCoord)
{
    return frac(52.9829189 * frac(dot(pixelCoord, float2(0.06711056, 0.00583715))));
}

float3 ApplyDither(float3 encodedColor, float2 pixelCoord)
{
    // The presentation surface is R10G10B10A2. TPDF noise is deliberately
    // applied only after display encoding at one 10-bit LSB, not at 8-bit/HDR
    // scale and not twice in the SMAA resolve.
    const float frame = (float)ditherFrameIndex;
    const float2 frameOffset = float2(0.754877666, 0.569840296) * frame;
    const float r0 = InterleavedGradientNoise(pixelCoord + frameOffset);
    const float r1 = InterleavedGradientNoise(pixelCoord + frameOffset + float2(17.13, 31.41));
    const float tpdf = (r0 + r1 - 1.0) / 1023.0;
    return saturate(encodedColor + tpdf);
}

// -----------------------------------------------------------------------------
// Scene-referred color grading
// -----------------------------------------------------------------------------

float3 ApplyWhiteBalance(float3 color)
{
    return max(float3(
        dot(whiteBalanceRow0.rgb, color),
        dot(whiteBalanceRow1.rgb, color),
        dot(whiteBalanceRow2.rgb, color)), 0.0);
}

float3 ApplyHdrColorGrading(float3 color)
{
    const float autoExposureEv = autoExposureEnabled > 0.5
        ? autoExposureTexture.SampleLevel(sceneSampler, float2(0.5, 0.5), 0)
        : 0.0;
    const float exposureEv = clamp(manualExposureEv + autoExposureEv, -32.0, 32.0);
    color = max(color * exp2(-exposureEv), 0.0);

    // The CPU supplies a Bradford CAT matrix from the selected illuminant to
    // linear Rec.709 D65. This is a chromatic adaptation, not RGB gain hacks.
    color = ApplyWhiteBalance(color);

    const float luminance = dot(color, kRec709Luminance);
    const float shadowMask = 1.0 - smoothstep(0.0, 0.36, luminance);
    const float highlightMask = smoothstep(0.36, 2.5, luminance);
    color = max(color * (1.0 + (shadows - 1.0) * shadowMask + (highlights - 1.0) * highlightMask), 0.0);

    float currentLuminance = max(dot(color, kRec709Luminance), 1e-5);
    if (abs(contrast - 1.0) > 0.001)
    {
        const float logLuminance = log2(currentLuminance / 0.18);
        const float gradedLuminance = exp2(logLuminance * max(contrast, 0.0)) * 0.18;
        color *= gradedLuminance / currentLuminance;
        currentLuminance = max(dot(color, kRec709Luminance), 1e-5);
    }

    if (abs(midtoneGamma - 1.0) > 0.001)
    {
        const float gammaLuminance = 0.18 * pow(max(currentLuminance / 0.18, 1e-5), 1.0 / max(midtoneGamma, 0.001));
        color *= gammaLuminance / currentLuminance;
    }

    if (abs(saturation - 1.0) > 0.001)
    {
        const float saturationLuminance = dot(color, kRec709Luminance);
        color = max(saturationLuminance.xxx + (color - saturationLuminance.xxx) * max(saturation, 0.0), 0.0);
    }

    return max(color * max(brightness, 0.0), 0.0);
}

// -----------------------------------------------------------------------------
// AgX
// -----------------------------------------------------------------------------

static const float3x3 kAgxInsetMatrix =
{
    { 0.8424792686891624, 0.0784335992989182, 0.0792237255146039 },
    { 0.0637696773379965, 0.9099955871239276, 0.0262334057864816 },
    { 0.0008892110667083, 0.0825183359404289, 0.9165924530080649 }
};

static const float3x3 kAgxOutsetMatrix =
{
    {  1.196879024257989, -0.0528968517039029, -0.143977977462086 },
    { -0.0232146907038343,  1.125973770404455, -0.102759079700621 },
    { -0.0039835004497459, -0.0579705497406567,  1.061954050190403 }
};

float3 AgxDefaultContrastApprox(float3 value)
{
    const float3 x2 = value * value;
    const float3 x3 = x2 * value;
    const float3 x4 = x3 * value;
    const float3 x5 = x4 * value;
    const float3 x6 = x5 * value;
    return 15.5370983086 * x6
         - 40.1536974696 * x5
         + 31.9670713192 * x4
         - 6.8687918274 * x3
         + 0.4328601625 * x2
         + 0.1783060416 * value
         + 0.0003058316;
}

float3 TonemapAgX(float3 color, uint look)
{
    const float minimumEv = -10.0;
    const float maximumEv = 6.5;
    float3 encoded = mul(kAgxInsetMatrix, max(color, 1e-6));
    encoded = clamp((log2(encoded) - minimumEv) / (maximumEv - minimumEv), 0.0, 1.0);
    encoded = mul(kAgxOutsetMatrix, clamp(AgxDefaultContrastApprox(encoded), 0.0, 1.0));

    float luminance = dot(encoded, kRec709Luminance);
    if (look == 0)
    {
        encoded = lerp(luminance.xxx, encoded, 1.35);
        encoded = clamp((encoded - 0.18) * 1.15 + 0.18, 0.0, 1.0);
    }
    else if (look == 1)
    {
        encoded = lerp(luminance.xxx, encoded, 1.55);
        encoded = clamp((encoded - 0.18) * 1.30 + 0.18, 0.0, 1.0);
    }
    else
    {
        encoded = lerp(luminance.xxx, encoded, 1.30) * float3(1.05, 1.01, 0.94);
        encoded = clamp((encoded - 0.18) * 1.20 + 0.18, 0.0, 1.0);
    }

    // AgX's contrast approximation is display encoded. Decode to linear so
    // the common display transfer at the end is neither skipped nor doubled.
    return pow(saturate(encoded), 2.2);
}

// -----------------------------------------------------------------------------
// ACES fitted (AP1 RRT/ODT approximation)
// -----------------------------------------------------------------------------

static const float3x3 kAcesInputMatrix =
{
    { 0.59719, 0.35458, 0.04823 },
    { 0.07600, 0.90834, 0.01566 },
    { 0.02840, 0.13383, 0.83777 }
};

static const float3x3 kAcesOutputMatrix =
{
    {  1.60475, -0.53108, -0.07367 },
    { -0.10208,  1.10813, -0.00605 },
    { -0.00327, -0.07276,  1.07602 }
};

float3 AcesRrtAndOdtFit(float3 value)
{
    const float3 a = value * (value + 0.0245786) - 0.000090537;
    const float3 b = value * (0.983729 * value + 0.4329510) + 0.238081;
    return a / max(b, 1e-5);
}

float3 TonemapAcesFitted(float3 color)
{
    color = mul(kAcesInputMatrix, max(color, 0.0));
    color = AcesRrtAndOdtFit(color);
    return saturate(mul(kAcesOutputMatrix, color));
}

// -----------------------------------------------------------------------------
// Hable / Uncharted 2 filmic curve
// -----------------------------------------------------------------------------

float3 HableCurve(float3 color)
{
    const float a = 0.15;
    const float b = 0.50;
    const float c = 0.10;
    const float d = 0.20;
    const float e = 0.02;
    const float f = 0.30;
    return ((color * (a * color + c * b) + d * e) / (color * (a * color + b) + d * f)) - e / f;
}

float3 TonemapHableFilmic(float3 color)
{
    const float3 whiteScale = 1.0 / HableCurve(11.2.xxx);
    return saturate(HableCurve(max(color, 0.0)) * whiteScale);
}

// -----------------------------------------------------------------------------
// Khronos PBR Neutral, Uchimura, and luminance-preserving Reinhard
// -----------------------------------------------------------------------------

float3 TonemapKhronosPbrNeutral(float3 color)
{
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;

    const float minimum = min(color.r, min(color.g, color.b));
    const float offset = minimum < 0.08 ? minimum - 6.25 * minimum * minimum : 0.04;
    color -= offset;

    const float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression)
    {
        return saturate(color);
    }

    const float range = 1.0 - startCompression;
    const float newPeak = 1.0 - range * range / (peak + range - startCompression);
    color *= newPeak / max(peak, 1e-5);
    const float grayMix = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return saturate(lerp(color, newPeak.xxx, grayMix));
}

float UchimuraToneCurve(float value, float peak, float contrastValue, float midPoint, float linearLength, float toePower, float black)
{
    const float linearStart = ((peak - midPoint) * linearLength) / contrastValue;
    const float shoulderStart = midPoint + linearStart;
    const float shoulderValue = midPoint + contrastValue * linearStart;
    const float shoulderScale = (contrastValue * peak) / max(peak - shoulderValue, 1e-5);
    const float shoulderExponent = -shoulderScale / peak;
    const float toeWeight = 1.0 - smoothstep(0.0, midPoint, value);
    const float shoulderWeight = step(midPoint + linearStart, value);
    const float linearWeight = 1.0 - toeWeight - shoulderWeight;
    const float toe = midPoint * pow(max(value / midPoint, 0.0), toePower) + black;
    const float linearSegment = midPoint + contrastValue * (value - midPoint);
    const float shoulder = peak - (peak - shoulderValue) * exp(shoulderExponent * (value - shoulderStart));
    return toe * toeWeight + linearSegment * linearWeight + shoulder * shoulderWeight;
}

float3 TonemapUchimura(float3 color)
{
    color = max(color, 0.0);
    const float peak = 1.0;
    const float contrastValue = 1.0;
    const float midPoint = 0.22;
    const float linearLength = 0.4;
    const float toePower = 1.33;
    const float black = 0.0;
    return saturate(float3(
        UchimuraToneCurve(color.r, peak, contrastValue, midPoint, linearLength, toePower, black),
        UchimuraToneCurve(color.g, peak, contrastValue, midPoint, linearLength, toePower, black),
        UchimuraToneCurve(color.b, peak, contrastValue, midPoint, linearLength, toePower, black)));
}

float3 TonemapReinhard(float3 color, float whitePoint)
{
    color = max(color, 0.0);
    const float luminance = dot(color, kRec709Luminance);
    const float white = max(whitePoint, 0.001);
    const float mappedLuminance = luminance * (1.0 + luminance / (white * white)) / (1.0 + luminance);
    const float3 mappedColor = color * (mappedLuminance / max(luminance, 1e-5));
    const float desaturation = smoothstep(white * 0.5, white * 2.0, luminance);
    return saturate(lerp(mappedColor, mappedLuminance.xxx, desaturation * 0.5));
}

float3 ApplyTonemapOperator(float3 color)
{
    switch (tonemapOperator)
    {
    case 1: return TonemapAgX(color, agxLook);
    case 2: return TonemapAcesFitted(color);
    case 3: return TonemapHableFilmic(color);
    case 4: return TonemapKhronosPbrNeutral(color);
    case 5: return TonemapUchimura(color);
    case 6: return TonemapReinhard(color, reinhardWhitePoint);
    default: return max(color, 0.0); // Linear clip happens at the display target.
    }
}

float4 main(PSInput input) : SV_Target
{
    const float3 hdrColor = max(sceneColor.Sample(sceneSampler, input.uv).rgb, 0.0);
    const float3 gradedHdr = ApplyHdrColorGrading(hdrColor);
    const float3 displayLinear = ApplyTonemapOperator(gradedHdr);
    float3 encodedColor = EncodeDisplay(displayLinear);

    if (ditherMode != 0)
    {
        encodedColor = ApplyDither(encodedColor, input.position.xy);
    }
    else
    {
        encodedColor = saturate(encodedColor);
    }

    return float4(encodedColor, 1.0);
}
