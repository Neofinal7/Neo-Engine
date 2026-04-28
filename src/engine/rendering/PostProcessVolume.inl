// Shared post-process volume state and helpers.
// Included from EngineApp.cpp before scene/editor/renderer sections.

    constexpr UINT kMaxPostProcessVolumes = 8;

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

    const char* PostProcessVolumeLabel()
    {
        return "Post Process Volume";
    }

    const char* PostProcessVolumeModeLabel(bool unbound)
    {
        return unbound ? "Unbound" : "Bounded";
    }
