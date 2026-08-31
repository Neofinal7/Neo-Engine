// =============================================================================
// Neo-Engine AAA Tonemapping & Color Grading Pixel Shader
// =============================================================================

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
    uint tonemapOperator;             // 0: None, 1: AgX, 2: ACES, 3: TonyMcMapface, 4: KhronosPBR, 5: Uchimura, 6: Reinhard
    uint agxLook;                     // 0: Default, 1: Punchy, 2: Golden
    uint displayTransferFunction;     // 0: IEC 61966-2-1 sRGB, 1: Pure Gamma (outputGamma)
    uint ditherMode;                  // 0: Off, 1: TPDF Interleaved Gradient Noise

    float exposureScale;              // Evaluated camera exposure scale (2^-EV100 * exposureBias)
    float whiteBalanceGainR;          // White balance R gain
    float whiteBalanceGainG;          // White balance G gain
    float whiteBalanceGainB;          // White balance B gain

    float contrast;                   // Log-space contrast factor (default 1.0)
    float saturation;                 // Luminance-preserving saturation factor (default 1.0)
    float shadows;                    // Shadow lift / gain (default 1.0)
    float highlights;                 // Highlight gain (default 1.0)

    float brightness;                 // Post gain factor (default 1.0)
    float outputGamma;                // Output gamma exponent (default 2.2)
    float reinhardWhitePoint;         // Reinhard white point (default 4.0)
    float acesGamutCompression;       // 1.0 = enable ACES 1.3 Reference Gamut Compression, 0.0 = disable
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

static const float3 kRec709Luminance = float3(0.2126, 0.7152, 0.0722);

// =============================================================================
// Dithering & Display Transfer
// =============================================================================

float3 ApplyDither(float3 color, float2 pixelCoord)
{
    // High quality triangular probability distribution function (TPDF) noise
    float r1 = frac(52.9829189 * frac(dot(pixelCoord, float2(0.06711056, 0.00583715))));
    float r2 = frac(52.9829189 * frac(dot(pixelCoord + float2(17.13, 31.41), float2(0.06711056, 0.00583715))));
    float tpdf = (r1 + r2 - 1.0) / 255.0;
    return saturate(color + tpdf);
}

float3 LinearToSrgb(float3 c)
{
    float3 higher = 1.055 * pow(max(c, 0.0), (1.0 / 2.4).xxx) - 0.055;
    float3 lower = c * 12.92;
    return lerp(lower, higher, step(0.0031308.xxx, c));
}

float3 EncodeDisplay(float3 color)
{
    if (displayTransferFunction == 0)
    {
        return LinearToSrgb(color);
    }
    return pow(max(color, 0.0), 1.0 / max(outputGamma, 0.001));
}

// =============================================================================
// Pre-Tonemap HDR Color Grading (Scene-Referred)
// =============================================================================

float3 ApplyHdrColorGrading(float3 color)
{
    // 1. Exposure
    color = max(color * max(exposureScale, 0.0), 0.0);

    // 2. White Balance (Chromatic Adaptation)
    float3 wbGains = max(float3(whiteBalanceGainR, whiteBalanceGainG, whiteBalanceGainB), 0.001);
    color *= wbGains;

    // 3. HDR Shadows & Highlights (Linear Luminance Lift & Gain)
    float lum = dot(color, kRec709Luminance);
    float shadowMask = 1.0 - smoothstep(0.0, 0.36, lum);
    float highlightMask = smoothstep(0.36, 2.5, lum);
    float lift = (shadows - 1.0) * shadowMask;
    float gain = (highlights - 1.0) * highlightMask;
    color = max(color * (1.0 + lift + gain), 0.0);

    // 4. HDR Log-Space Contrast (Pivot around 0.18 scene mid-gray)
    if (abs(contrast - 1.0) > 0.001)
    {
        float currentLum = max(dot(color, kRec709Luminance), 1e-5);
        float logLum = log2(currentLum / 0.18);
        float gradedLogLum = logLum * max(contrast, 0.0);
        float newLum = exp2(gradedLogLum) * 0.18;
        color *= (newLum / currentLum);
    }

    // 5. HDR Saturation (Linear Luminance Ratio)
    if (abs(saturation - 1.0) > 0.001)
    {
        float satLum = dot(color, kRec709Luminance);
        color = max(satLum.xxx + (color - satLum.xxx) * max(saturation, 0.0), 0.0);
    }

    // 6. Overall Brightness Gain
    color = max(color * max(brightness, 0.0), 0.0);

    return color;
}

// =============================================================================
// Tonemapper 1: AgX (Troy Sobotka - Blender 4+ / Filmic Standard)
// =============================================================================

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

float3 AgxDefaultTransfer(float3 val)
{
    float3 x2 = val * val;
    float3 x3 = x2 * val;
    float3 x4 = x3 * val;
    float3 x5 = x4 * val;
    float3 x6 = x5 * val;
    return 15.5370983086 * x6
         - 40.1536974696 * x5
         + 31.9670713192 * x4
         - 6.8687918274 * x3
         + 0.4328601625 * x2
         + 0.1783060416 * val
         + 0.0003058316;
}

float3 SrgbToLinear(float3 c)
{
    float3 higher = pow(max((c + 0.055) / 1.055, 0.0), 2.4.xxx);
    float3 lower = c / 12.92;
    return lerp(lower, higher, step(0.04045.xxx, c));
}

float3 TonemapAgX(float3 color, uint look)
{
    // Standard 16.5 stops dynamic range (-10.0 EV to +6.5 EV)
    const float minEv = -10.0;
    const float maxEv = 6.5;
    const float range = maxEv - minEv;

    // 1. Inset matrix
    float3 val = mul(kAgxInsetMatrix, max(color, 1e-6));

    // 2. Log2 curve encoding
    val = clamp((log2(val) - minEv) / range, 0.0, 1.0);

    // 3. Sigmoid transfer curve
    float3 curve = clamp(AgxDefaultTransfer(val), 0.0, 1.0);

    // 4. Outset matrix
    float3 srgb = mul(kAgxOutsetMatrix, curve);

    // 5. Look transform (Blender 4+ standard: restores rich chroma and filmic contrast)
    float lum = dot(srgb, kRec709Luminance);

    if (look == 0) // Default Look: 1.35x chroma, 1.15x contrast
    {
        srgb = lerp(lum.xxx, srgb, 1.35);
        srgb = clamp((srgb - 0.18) * 1.15 + 0.18, 0.0, 1.0);
    }
    else if (look == 1) // Punchy Look: 1.55x chroma, 1.30x contrast
    {
        srgb = lerp(lum.xxx, srgb, 1.55);
        srgb = clamp((srgb - 0.18) * 1.30 + 0.18, 0.0, 1.0);
    }
    else if (look == 2) // Golden Look
    {
        srgb = lerp(lum.xxx, srgb, 1.30) * float3(1.05, 1.01, 0.94);
        srgb = clamp((srgb - 0.18) * 1.20 + 0.18, 0.0, 1.0);
    }

    return SrgbToLinear(saturate(srgb));
}

// =============================================================================
// Tonemapper 2: ACES 1.3 (with Reference Gamut Compression)
// =============================================================================

float3 AcesGamutCompress(float3 linRgb)
{
    float ach = max(linRgb.r, max(linRgb.g, linRgb.b));
    if (ach <= 0.0) return linRgb;
    float3 dist = (ach.xxx - linRgb) / ach;
    float threshold = 0.8;
    float lim = 1.15;
    float s = (lim - threshold) / (1.0 - threshold);
    float3 compressedDist = dist;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        if (dist[i] > threshold)
        {
            float nd = (dist[i] - threshold) / (1.0 - threshold);
            float cd = nd / (1.0 + nd * (1.0 - s) / s);
            compressedDist[i] = threshold + cd * (1.0 - threshold);
        }
    }
    return ach.xxx - compressedDist * ach;
}

float3 TonemapAces(float3 color, bool enableRgc)
{
    if (enableRgc)
    {
        color = AcesGamutCompress(color);
    }
    color = max(color, 0.0);
    // Krzysztof Narkowicz ACES filmic fitted S-curve
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    float3 srgb = saturate((color * (a * color + b)) / (color * (c * color + d) + e));
    return SrgbToLinear(srgb);
}

// =============================================================================
// Tonemapper 3: Tony McMapface (Tomasz Stachowiak / Embark Studios)
// =============================================================================

float3 TonemapTonyMcMapface(float3 stimulus)
{
    stimulus = max(stimulus, 0.0);
    // Scale stimulus so scene midgray (0.18) aligns with standard display brightness
    stimulus *= 2.2;
    float3 x = stimulus / (stimulus + 1.0);
    float3 x2 = x * x;
    float3 x3 = x2 * x;
    float3 res = -0.5222 * x3 + 1.3075 * x2 + 0.2147 * x;
    return saturate(res);
}

// =============================================================================
// Tonemapper 4: Khronos PBR Neutral (Google / Khronos Group Standard)
// =============================================================================

float3 TonemapKhronosPbrNeutral(float3 color)
{
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;

    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;

    float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression) return saturate(color);

    const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / peak;

    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return saturate(lerp(color, newPeak.xxx, g));
}

// =============================================================================
// Tonemapper 5: Uchimura / Gran Turismo Filmic Curve
// =============================================================================

float UchimuraToneCurve(float x, float P, float a, float m, float l, float c, float b)
{
    float l0 = ((P - m) * l) / a;
    float S0 = m + l0;
    float S1 = m + a * l0;
    float C2 = (a * P) / (P - S1);
    float CP = -C2 / P;

    float w0 = 1.0 - smoothstep(0.0, m, x);
    float w2 = step(m + l0, x);
    float w1 = 1.0 - w0 - w2;

    float T = m * pow(max(x / m, 0.0), c) + b;
    float S = P - (P - S1) * exp(CP * (x - S0));
    float L = m + a * (x - m);

    return T * w0 + L * w1 + S * w2;
}

float3 TonemapUchimura(float3 color)
{
    float P = 1.0;
    float a = 1.0;
    float m = 0.22;
    float l = 0.4;
    float c = 1.33;
    float b = 0.0;

    color = max(color, 0.0);
    float3 res;
    res.r = UchimuraToneCurve(color.r, P, a, m, l, c, b);
    res.g = UchimuraToneCurve(color.g, P, a, m, l, c, b);
    res.b = UchimuraToneCurve(color.b, P, a, m, l, c, b);
    return saturate(res);
}

// =============================================================================
// Tonemapper 6: Luminance-Preserving Extended Reinhard
// =============================================================================

float3 TonemapReinhard(float3 color, float whitePoint)
{
    color = max(color, 0.0);
    float lum = dot(color, kRec709Luminance);
    float wp = max(whitePoint, 0.001);
    float wp2 = wp * wp;
    float mappedLum = lum * (1.0 + lum / wp2) / (1.0 + lum);
    float3 mappedColor = color * (mappedLum / max(lum, 1e-5));
    float desat = smoothstep(wp * 0.5, wp * 2.0, lum);
    return saturate(lerp(mappedColor, mappedLum.xxx, desat * 0.5));
}

// =============================================================================
// Operator Selection
// =============================================================================

float3 ApplyTonemapOperator(float3 color)
{
    switch (tonemapOperator)
    {
    case 1:
        return TonemapAgX(color, agxLook);
    case 2:
        return TonemapAces(color, acesGamutCompression > 0.5);
    case 3:
        return TonemapTonyMcMapface(color);
    case 4:
        return TonemapKhronosPbrNeutral(color);
    case 5:
        return TonemapUchimura(color);
    case 6:
        return TonemapReinhard(color, reinhardWhitePoint);
    default:
        return saturate(color);
    }
}

// =============================================================================
// Pixel Shader Main Entry Point
// =============================================================================

float4 main(PSInput input) : SV_Target
{
    float3 hdrColor = max(sceneColor.Sample(sceneSampler, input.uv).rgb, 0.0.xxx);

    // 1. Pre-Tonemap Scene-Referred HDR Color Grading
    float3 gradedHdr = ApplyHdrColorGrading(hdrColor);

    // 2. Tonemapping Operator (AgX / ACES 1.3 / Tony McMapface / Khronos PBR / Uchimura / Reinhard)
    float3 tonemapped = ApplyTonemapOperator(gradedHdr);

    // 3. Display Transfer Function (IEC 61966-2-1 sRGB or Gamma)
    float3 displayColor = EncodeDisplay(tonemapped);

    // 4. Triangular Dithering (TPDF)
    if (ditherMode != 0)
    {
        displayColor = ApplyDither(displayColor, input.position.xy);
    }

    return float4(displayColor, 1.0);
}
