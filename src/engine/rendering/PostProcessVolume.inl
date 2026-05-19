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

    enum class SssrResolution : std::uint8_t
    {
        Half = 0,
        Full = 1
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
        SssrResolution sssrResolution = SssrResolution::Half;
        float sssrIntensity = 1.0f;
        float sssrMaxTraceDistance = 50.0f;
        float sssrThickness = 0.35f;
        float sssrRoughnessThreshold = 0.65f;
        float sssrStepStride = 1.5f;
        int sssrMaxSteps = 48;
        float sssrScreenFade = 0.85f;
        float sssrSpecularFade = 0.15f;
    };

    struct PostProcessVolumeGpu
    {
        float centerExposure[4]{};
        float extentUnbound[4]{};
        float gradingPrimary[4]{};
        float gradingSecondary[4]{};
        float sssrParams[4]{};
        float sssrTuning[4]{};
    };

    constexpr float kDefaultPostProcessExposure = 0.0f;
    constexpr float kDefaultPostProcessBrightness = 1.0f;
    constexpr float kDefaultPostProcessSaturation = 1.0f;
    constexpr float kDefaultPostProcessGamma = 0.580f;
    constexpr float kDefaultPostProcessHighlight = 2.600f;
    constexpr float kDefaultPostProcessShadows = 1.0f;
    constexpr float kDefaultPostProcessContrast = 1.0f;
    constexpr ReflectionMethod kDefaultReflectionMethod = ReflectionMethod::Sssr;
    constexpr SssrResolution kDefaultSssrResolution = SssrResolution::Half;
    constexpr float kDefaultSssrIntensity = 1.0f;
    constexpr float kDefaultSssrMaxTraceDistance = 50.0f;
    constexpr float kDefaultSssrThickness = 0.35f;
    constexpr float kDefaultSssrRoughnessThreshold = 0.65f;
    constexpr float kDefaultSssrStepStride = 1.5f;
    constexpr int kDefaultSssrMaxSteps = 48;
    constexpr float kDefaultSssrScreenFade = 0.85f;
    constexpr float kDefaultSssrSpecularFade = 0.15f;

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
        state.sssrResolution = kDefaultSssrResolution;
        state.sssrIntensity = kDefaultSssrIntensity;
        state.sssrMaxTraceDistance = kDefaultSssrMaxTraceDistance;
        state.sssrThickness = kDefaultSssrThickness;
        state.sssrRoughnessThreshold = kDefaultSssrRoughnessThreshold;
        state.sssrStepStride = kDefaultSssrStepStride;
        state.sssrMaxSteps = kDefaultSssrMaxSteps;
        state.sssrScreenFade = kDefaultSssrScreenFade;
        state.sssrSpecularFade = kDefaultSssrSpecularFade;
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
        state.sssrMaxTraceDistance = std::clamp(state.sssrMaxTraceDistance, 1.0f, 200.0f);
        state.sssrThickness = std::clamp(state.sssrThickness, 0.01f, 8.0f);
        state.sssrRoughnessThreshold = std::clamp(state.sssrRoughnessThreshold, 0.0f, 1.0f);
        state.sssrStepStride = std::clamp(state.sssrStepStride, 0.25f, 8.0f);
        state.sssrMaxSteps = std::clamp(state.sssrMaxSteps, 8, 128);
        state.sssrScreenFade = std::clamp(state.sssrScreenFade, 0.0f, 1.0f); 
        state.sssrSpecularFade = std::clamp(state.sssrSpecularFade, 0.0f, 1.0f);
    }

    void PackPostProcessVolumeGpu(const PostProcessVolumeState& state, PostProcessVolumeGpu& volume)
    {
        volume.gradingSecondary[2] = static_cast<float>(static_cast<std::uint8_t>(state.reflectionMethod));
        volume.gradingSecondary[3] = static_cast<float>(static_cast<std::uint8_t>(state.sssrResolution));
        volume.sssrParams[0] = state.sssrIntensity;
        volume.sssrParams[1] = state.sssrMaxTraceDistance;
        volume.sssrParams[2] = state.sssrThickness;
        volume.sssrParams[3] = state.sssrRoughnessThreshold;
        volume.sssrTuning[0] = state.sssrStepStride;
        volume.sssrTuning[1] = static_cast<float>(state.sssrMaxSteps);
        volume.sssrTuning[2] = state.sssrScreenFade;
        volume.sssrTuning[3] = state.sssrSpecularFade;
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

    const char* SssrResolutionLabel(SssrResolution resolution)
    {
        switch (resolution)
        {
        case SssrResolution::Half:
            return "Half Res";
        case SssrResolution::Full:
            return "Full Res";
        default:
            return "Half Res";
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
