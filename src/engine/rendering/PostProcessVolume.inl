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
    };

    struct PostProcessVolumeGpu
    {
        float centerExposure[4]{};
        float extentUnbound[4]{};
        float gradingPrimary[4]{};
        float gradingSecondary[4]{};
    };

    constexpr float kDefaultPostProcessExposure = 0.0f;
    constexpr float kDefaultPostProcessBrightness = 1.0f;
    constexpr float kDefaultPostProcessSaturation = 1.0f;
    constexpr float kDefaultPostProcessGamma = 0.580f;
    constexpr float kDefaultPostProcessHighlight = 2.600f;
    constexpr float kDefaultPostProcessShadows = 1.0f;
    constexpr float kDefaultPostProcessContrast = 1.0f;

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
