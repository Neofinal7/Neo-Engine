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
        float reserved0[4]{};
        float reserved1[4]{};
        float reserved2[4]{};
    };

    inline constexpr float kDefaultPostProcessExposure = 0.0f;
    inline constexpr float kDefaultPostProcessBrightness = 1.0f;
    inline constexpr float kDefaultPostProcessSaturation = 1.0f;
    inline constexpr float kDefaultPostProcessGamma = 0.580f;
    inline constexpr float kDefaultPostProcessHighlight = 2.600f;
    inline constexpr float kDefaultPostProcessShadows = 1.0f;
    inline constexpr float kDefaultPostProcessContrast = 1.0f;

    PostProcessVolumeState DefaultPostProcessVolumeState();
    void ClampPostProcessVolumeState(PostProcessVolumeState& state);
    void PackPostProcessVolumeGpu(const PostProcessVolumeState& state, PostProcessVolumeGpu& volume);
    float PostProcessExposureScaleFromEv100(float ev100);
    const char* SmaaPresetLabel(SmaaPreset preset);
    const char* PostProcessVolumeLabel();
}
