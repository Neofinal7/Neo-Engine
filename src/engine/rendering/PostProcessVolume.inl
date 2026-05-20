// Shared post-process volume state and helpers.
// Included from EngineApp.cpp before scene/editor/renderer sections.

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
        float sssrTemporalStabilityFactor = 0.7f;
        float sssrDepthBufferThickness = 0.015f;
        float sssrRoughnessThreshold = 0.2f;
        float sssrVarianceThreshold = 0.0f;
        int sssrMaxTraversalIntersections = 128;
        int sssrMinTraversalOccupancy = 4;
        int sssrMostDetailedMip = 0;
        int sssrSamplesPerQuad = 1;
        bool sssrDenoiserEnabled = true;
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

    constexpr float kDefaultPostProcessExposure = 0.0f;
    constexpr float kDefaultPostProcessBrightness = 1.0f;
    constexpr float kDefaultPostProcessSaturation = 1.0f;
    constexpr float kDefaultPostProcessGamma = 0.580f;
    constexpr float kDefaultPostProcessHighlight = 2.600f;
    constexpr float kDefaultPostProcessShadows = 1.0f;
    constexpr float kDefaultPostProcessContrast = 1.0f;
    constexpr ReflectionMethod kDefaultReflectionMethod = ReflectionMethod::Sssr;
    constexpr float kDefaultSssrIntensity = 1.0f;
    constexpr float kDefaultSssrIblFactor = 1.0f;
    constexpr float kDefaultSssrTemporalStabilityFactor = 0.7f;
    constexpr float kDefaultSssrDepthBufferThickness = 0.015f;
    constexpr float kDefaultSssrRoughnessThreshold = 0.2f;
    constexpr float kDefaultSssrVarianceThreshold = 0.0f;
    constexpr int kDefaultSssrMaxTraversalIntersections = 128;
    constexpr int kDefaultSssrMinTraversalOccupancy = 4;
    constexpr int kDefaultSssrMostDetailedMip = 0;
    constexpr int kDefaultSssrSamplesPerQuad = 1;
    constexpr bool kDefaultSssrDenoiserEnabled = true;
    constexpr bool kDefaultSssrTemporalVarianceGuidedTracing = true;

    PostProcessVolumeState DefaultPostProcessVolumeState()
    {
        PostProcessVolumeState state{};
        state.exposure = kDefaultPostProcessExposure;
        state.brightness = kDefaultPostProcessBrightness;
        state.saturation = kDefaultPostProcessSaturation;
        state.gamma = kDefaultPostProcessGamma;
        state.highlight = kDefaultPostProcessHighlight;
        state.shadows = kDefaultPostProcessShadows;
        state.contrast = kDefaultPostProcessContrast;
        state.reflectionMethod = kDefaultReflectionMethod;
        state.sssrIntensity = kDefaultSssrIntensity;
        state.sssrIblFactor = kDefaultSssrIblFactor;
        state.sssrTemporalStabilityFactor = kDefaultSssrTemporalStabilityFactor;
        state.sssrDepthBufferThickness = kDefaultSssrDepthBufferThickness;
        state.sssrRoughnessThreshold = kDefaultSssrRoughnessThreshold;
        state.sssrVarianceThreshold = kDefaultSssrVarianceThreshold;
        state.sssrMaxTraversalIntersections = kDefaultSssrMaxTraversalIntersections;
        state.sssrMinTraversalOccupancy = kDefaultSssrMinTraversalOccupancy;
        state.sssrMostDetailedMip = kDefaultSssrMostDetailedMip;
        state.sssrSamplesPerQuad = kDefaultSssrSamplesPerQuad;
        state.sssrDenoiserEnabled = kDefaultSssrDenoiserEnabled;
        state.sssrTemporalVarianceGuidedTracing = kDefaultSssrTemporalVarianceGuidedTracing;
        return state;
    }

    void ClampPostProcessVolumeState(PostProcessVolumeState& state)
    {
        // Keep only broad stability guards. Artistic control should remain wide.
        state.exposure = std::clamp(state.exposure, -64.0f, 64.0f);
        state.brightness = std::clamp(state.brightness, 0.0f, 32.0f);
        state.saturation = std::clamp(state.saturation, -32.0f, 32.0f);
        state.gamma = std::clamp(state.gamma, 0.001f, 32.0f);
        state.highlight = std::clamp(state.highlight, -32.0f, 32.0f);
        state.shadows = std::clamp(state.shadows, -32.0f, 32.0f);
        state.contrast = std::clamp(state.contrast, -32.0f, 32.0f);
        state.sssrIntensity = std::clamp(state.sssrIntensity, 0.0f, 4.0f);
        state.sssrIblFactor = std::clamp(state.sssrIblFactor, 0.0f, 4.0f);
        state.sssrTemporalStabilityFactor = std::clamp(state.sssrTemporalStabilityFactor, 0.0f, 1.0f);
        state.sssrDepthBufferThickness = std::clamp(state.sssrDepthBufferThickness, 0.0f, 8.0f);
        state.sssrRoughnessThreshold = std::clamp(state.sssrRoughnessThreshold, 0.0f, 1.0f);
        state.sssrVarianceThreshold = std::clamp(state.sssrVarianceThreshold, 0.0f, 1.0f);
        state.sssrMaxTraversalIntersections = std::clamp(state.sssrMaxTraversalIntersections, 1, 512);
        state.sssrMinTraversalOccupancy = std::clamp(state.sssrMinTraversalOccupancy, 1, 64);
        state.sssrMostDetailedMip = std::clamp(state.sssrMostDetailedMip, 0, 12);
        state.sssrSamplesPerQuad = std::clamp(state.sssrSamplesPerQuad, 1, 4);
    }

    void PackPostProcessVolumeGpu(const PostProcessVolumeState& state, PostProcessVolumeGpu& volume)
    {
        volume.gradingSecondary[2] = static_cast<float>(static_cast<std::uint8_t>(state.reflectionMethod));
        volume.gradingSecondary[3] = state.sssrTemporalVarianceGuidedTracing ? 1.0f : 0.0f;
        volume.sssrParams[0] = state.sssrIntensity;
        volume.sssrParams[1] = state.sssrIblFactor;
        volume.sssrParams[2] = state.sssrDepthBufferThickness;
        volume.sssrParams[3] = state.sssrRoughnessThreshold;
        volume.sssrTuning[0] = state.sssrTemporalStabilityFactor;
        volume.sssrTuning[1] = state.sssrVarianceThreshold;
        volume.sssrTuning[2] = static_cast<float>(state.sssrMaxTraversalIntersections);
        volume.sssrTuning[3] = static_cast<float>(state.sssrMinTraversalOccupancy);
        volume.sssrDispatch[0] = static_cast<float>(state.sssrMostDetailedMip);
        volume.sssrDispatch[1] = static_cast<float>(state.sssrSamplesPerQuad);
        volume.sssrDispatch[2] = state.sssrTemporalVarianceGuidedTracing ? 1.0f : 0.0f;
        volume.sssrDispatch[3] = state.sssrDenoiserEnabled ? 1.0f : 0.0f;
    }

    const char* ReflectionMethodLabel(ReflectionMethod method)
    {
        switch (method)
        {
        case ReflectionMethod::None:
            return "None";
        case ReflectionMethod::Sssr:
            return "SSSR";
        default:
            return "SSSR";
        }
    }

    float PostProcessExposureScaleFromEv100(float ev100)
    {
        return std::exp2(-ev100);
    }

    const char* SmaaPresetLabel(SmaaPreset preset)
    {
        switch (preset)
        {
        case SmaaPreset::Low:
            return "Low";
        case SmaaPreset::Medium:
            return "Med";
        case SmaaPreset::High:
            return "High";
        case SmaaPreset::Ultra:
            return "Ultra";
        case SmaaPreset::Custom:
            return "Custom";
        default:
            return "High";
        }
    }

    const char* PostProcessVolumeLabel()
    {
        return "Post Process Volume";
    }

    const char* PostProcessVolumeModeLabel(bool unbound)
    {
        return unbound ? "Unbound" : "Bounded";
    }
