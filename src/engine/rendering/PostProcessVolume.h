#pragma once

#include <cstdint>

namespace Neo::Engine::Internal
{
    enum class SmaaPreset : std::uint8_t
    {
        Low = 0,
        Medium = 1,
        High = 2,
        Ultra = 3,
        Custom = 4
    };

    enum class ReflectionMethod : std::uint8_t
    {
        None = 0,
        Sssr = 1
    };

    enum class SssrResolutionMode : std::uint8_t
    {
        Full = 0,
        Half = 1
    };

    enum class SssrDenoiserMode : std::uint8_t
    {
        FidelityFX = 0,
        Fast = 1
    };

    struct PostProcessVolumeState
    {
        bool unbound = false;
        float exposure = 1.0f;
        float brightness = 1.0f;
        float saturation = 1.0f;
        float gamma = 0.580f;
        float highlight = 2.600f;
        float shadows = 1.0f;
        float contrast = 1.0f;
        ReflectionMethod reflectionMethod = ReflectionMethod::Sssr;
        float sssrIntensity = 1.0f;
        float sssrIblFactor = 1.0f;
        float sssrTemporalStabilityFactor = 1.0f;
        float sssrTargetFrameTimeMs = 0.0f;
        float sssrDepthBufferThickness = 0.35f;
        float sssrRoughnessThreshold = 0.2f;
        float sssrVarianceThreshold = 0.0f;
        int sssrMaxTraversalIntersections = 128;
        int sssrMinTraversalOccupancy = 4;
        int sssrMostDetailedMip = 0;
        int sssrSamplesPerQuad = 1;
        bool sssrDenoiserEnabled = true;
        SssrResolutionMode sssrResolutionMode = SssrResolutionMode::Half;
        SssrDenoiserMode sssrDenoiserMode = SssrDenoiserMode::Fast;
        bool sssrTemporalVarianceGuidedTracing = true;
    };

    struct PostProcessVolumeGpu
    {
        float centerExposure[4]{};
        float extentUnbound[4]{};
        float gradingPrimary[4]{};
        float gradingSecondary[4]{};
        float sssrParams[4]{};
        float sssrTuning[4]{};
        float sssrDispatch[4]{};
    };

    inline constexpr float kDefaultPostProcessExposure = 0.0f;
    inline constexpr float kDefaultPostProcessBrightness = 1.0f;
    inline constexpr float kDefaultPostProcessSaturation = 1.0f;
    inline constexpr float kDefaultPostProcessGamma = 0.580f;
    inline constexpr float kDefaultPostProcessHighlight = 2.600f;
    inline constexpr float kDefaultPostProcessShadows = 1.0f;
    inline constexpr float kDefaultPostProcessContrast = 1.0f;
    inline constexpr ReflectionMethod kDefaultReflectionMethod = ReflectionMethod::Sssr;
    inline constexpr float kDefaultSssrIntensity = 1.0f;
    inline constexpr float kDefaultSssrIblFactor = 1.0f;
    inline constexpr float kDefaultSssrTemporalStabilityFactor = 1.0f;
    inline constexpr float kDefaultSssrTargetFrameTimeMs = 0.0f;
    inline constexpr float kDefaultSssrDepthBufferThickness = 0.35f;
    inline constexpr float kDefaultSssrRoughnessThreshold = 0.2f;
    inline constexpr float kDefaultSssrVarianceThreshold = 0.0f;
    inline constexpr int kDefaultSssrMaxTraversalIntersections = 128;
    inline constexpr int kDefaultSssrMinTraversalOccupancy = 4;
    inline constexpr int kDefaultSssrMostDetailedMip = 0;
    inline constexpr int kDefaultSssrSamplesPerQuad = 1;
    inline constexpr bool kDefaultSssrDenoiserEnabled = true;
    inline constexpr SssrResolutionMode kDefaultSssrResolutionMode = SssrResolutionMode::Half;
    inline constexpr SssrDenoiserMode kDefaultSssrDenoiserMode = SssrDenoiserMode::Fast;
    inline constexpr bool kDefaultSssrTemporalVarianceGuidedTracing = true;

    PostProcessVolumeState DefaultPostProcessVolumeState();
    void ClampPostProcessVolumeState(PostProcessVolumeState& state);
    void PackPostProcessVolumeGpu(const PostProcessVolumeState& state, PostProcessVolumeGpu& volume);
    const char* ReflectionMethodLabel(ReflectionMethod method);
    const char* SssrResolutionModeLabel(SssrResolutionMode mode);
    const char* SssrDenoiserModeLabel(SssrDenoiserMode mode);
    float PostProcessExposureScaleFromEv100(float ev100);
    const char* SmaaPresetLabel(SmaaPreset preset);
    const char* PostProcessVolumeLabel();
}
