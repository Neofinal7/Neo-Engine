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
    };

    struct PostProcessVolumeGpu
    {
        float centerExposure[4]{};
        float extentUnbound[4]{};
    };

    constexpr float kDefaultPostProcessExposure = 1.0f;

    PostProcessVolumeState DefaultPostProcessVolumeState()
    {
        return PostProcessVolumeState{};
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
