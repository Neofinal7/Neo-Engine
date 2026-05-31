#pragma once

#include <array>
#include <cstddef>

#include "../rendering/PostProcessVolume.h"

namespace Neo::Engine::Internal
{
    enum class FrameLimitMode : int
    {
        Uncapped = 0,
        Fps30,
        Fps60,
        Fps120,
        Fps144,
        Fps165,
        Fps240,
        Fps360,
        Fps540,
        Count
    };

    inline constexpr std::array<int, static_cast<std::size_t>(FrameLimitMode::Count)> kFrameLimitValues
    {
        0,
        30,
        60,
        120,
        144,
        165,
        240,
        360,
        540
    };

    inline constexpr std::array<const char*, static_cast<std::size_t>(FrameLimitMode::Count)> kFrameLimitLabels
    {
        "Uncapped",
        "30 FPS",
        "60 FPS",
        "120 FPS",
        "144 FPS",
        "165 FPS",
        "240 FPS",
        "360 FPS",
        "540 FPS"
    };

    enum class AntiAliasingMode : int
    {
        None = 0,
        Smaa,
        Taa,
        Count
    };

    struct ProjectSettingsState
    {
        enum class TonemapOperator : int
        {
            None = 0,
            Reinhard,
            Aces,
            Count
        };

        float editorScale = 1.0f;
        bool vsyncEnabled = true;
        FrameLimitMode frameLimit = FrameLimitMode::Uncapped;
        AntiAliasingMode antiAliasingMode = AntiAliasingMode::Smaa;
        SmaaPreset smaaPreset = SmaaPreset::High;
        float smaaThreshold = 0.1f;
        int smaaMaxSearchSteps = 16;
        int smaaMaxSearchStepsDiag = 8;
        int smaaCornerRounding = 25;
        float taaHistoryWeight = 0.94f;
        float taaClampGamma = 1.25f;
        float taaMotionRejection = 128.0f;
        float taaDepthRejection = 0.6f;
        float taaJitterScale = 1.0f;
        float taaSharpness = 0.0f;
        int taaJitterPhaseCount = 16;
        TonemapOperator tonemapOperator = TonemapOperator::Aces;
        float tonemapReinhardWhitePoint = 4.0f;
        float tonemapAcesStrength = 1.0f;
        float tonemapAcesShoulder = 0.5f;
    };

    ProjectSettingsState DefaultProjectSettingsState();
    void ApplySmaaPresetDefaults(ProjectSettingsState& state, SmaaPreset preset);
    const char* FrameLimitLabel(FrameLimitMode mode);
    int FrameLimitFps(FrameLimitMode mode);
    bool IsUncappedFrameLimit(FrameLimitMode mode);
    void ClampSmaaSettings(ProjectSettingsState& state);
    void ClampTaaSettings(ProjectSettingsState& state);
    void ClampProjectSettings(ProjectSettingsState& state);
    const char* TonemapOperatorLabel(ProjectSettingsState::TonemapOperator op);
    const char* AntiAliasingModeLabel(AntiAliasingMode mode);
    const char* ProjectSettingsLabel();
}
