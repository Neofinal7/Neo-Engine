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

    enum class TextureQualityPreset : int
    {
        Low = 0,
        Medium,
        High,
        Ultra,
        Max,
        Count
    };

    inline constexpr std::array<const char*, static_cast<std::size_t>(TextureQualityPreset::Count)> kTextureQualityLabels
    {
        "Low",
        "Medium",
        "High",
        "Ultra",
        "Max"
    };

    enum class AntiAliasingMode : int
    {
        None = 0,
        Smaa,
        Count
    };

    struct ProjectSettingsState
    {
        enum class TonemapOperator : int
        {
            None = 0,
            AgX = 1,
            Aces = 2,
            // Value 3 used to be labelled Tony McMapface even though the
            // renderer did not ship Tony's required 3D LUT. Keep the stored
            // value stable, but expose the curve we actually implement.
            HableFilmic = 3,
            KhronosPbrNeutral = 4,
            Uchimura = 5,
            Reinhard = 6,
            Count
        };

        enum class AgxLook : int
        {
            Default = 0,
            Punchy = 1,
            Golden = 2,
            Count
        };

        enum class DisplayTransferFunction : int
        {
            SrgbPiecewise = 0,
            PureGamma = 1,
            Count
        };

        float editorScale = 0.9f;
        bool vsyncEnabled = true;
        FrameLimitMode frameLimit = FrameLimitMode::Uncapped;
        TextureQualityPreset textureQuality = TextureQualityPreset::Ultra;
        AntiAliasingMode antiAliasingMode = AntiAliasingMode::Smaa;
        SmaaPreset smaaPreset = SmaaPreset::High;
        float smaaThreshold = 0.1f;
        int smaaMaxSearchSteps = 16;
        int smaaMaxSearchStepsDiag = 8;
        int smaaCornerRounding = 25;

        // Tonemapping & Color Pipeline
        TonemapOperator tonemapOperator = TonemapOperator::AgX;
        AgxLook tonemapAgxLook = AgxLook::Default;
        DisplayTransferFunction tonemapDisplayTransfer = DisplayTransferFunction::SrgbPiecewise;
        bool tonemapDither = true;
        // Retained only to deserialize existing project files. Exposure is
        // configured exclusively by Post Process Volumes.
        bool tonemapAutoExposure = true;
        float tonemapAutoExposureMinEv = -8.0f;
        float tonemapAutoExposureMaxEv = 8.0f;
        float tonemapAutoExposureCompensation = 0.0f;
        float tonemapAutoExposureSpeedToBright = 1.5f;
        float tonemapAutoExposureSpeedToDark = 3.0f;
        float tonemapReinhardWhitePoint = 4.0f;
        float tonemapExposureBias = 0.0f;
        float tonemapOutputGamma = 2.2f;

        // Legacy compatibility properties. They remain readable from existing
        // project files but are not used by the corrected ACES fitted path.
        bool tonemapAcesGamutCompression = false;
        float tonemapAcesStrength = 1.0f;
        float tonemapAcesShoulder = 0.5f;
    };

    ProjectSettingsState DefaultProjectSettingsState();
    void ApplySmaaPresetDefaults(ProjectSettingsState& state, SmaaPreset preset);
    const char* FrameLimitLabel(FrameLimitMode mode);
    int FrameLimitFps(FrameLimitMode mode);
    bool IsUncappedFrameLimit(FrameLimitMode mode);
    const char* TextureQualityLabel(TextureQualityPreset preset);
    unsigned int TextureQualityMaxDimension(TextureQualityPreset preset);
    unsigned int TextureQualityMipDrop(TextureQualityPreset preset);
    float TextureQualityBudgetMultiplier(TextureQualityPreset preset);
    void ClampSmaaSettings(ProjectSettingsState& state);
    void ClampProjectSettings(ProjectSettingsState& state);
    const char* TonemapOperatorLabel(ProjectSettingsState::TonemapOperator op);
    const char* AgxLookLabel(ProjectSettingsState::AgxLook look);
    const char* DisplayTransferFunctionLabel(ProjectSettingsState::DisplayTransferFunction transfer);
    const char* AntiAliasingModeLabel(AntiAliasingMode mode);
    const char* ProjectSettingsLabel();
}
