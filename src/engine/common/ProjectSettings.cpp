#include "ProjectSettings.h"

#include <algorithm>
#include <cmath>

namespace Neo::Engine::Internal
{
    namespace
    {
        float ClampFinite(float value, float fallback, float minimum, float maximum)
        {
            return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
        }
    }

    ProjectSettingsState DefaultProjectSettingsState()
    {
        return ProjectSettingsState{};
    }

    void ApplySmaaPresetDefaults(ProjectSettingsState& state, SmaaPreset preset)
    {
        state.smaaPreset = preset;
        switch (preset)
        {
        case SmaaPreset::Low:
            state.smaaThreshold = 0.15f;
            state.smaaMaxSearchSteps = 4;
            state.smaaMaxSearchStepsDiag = 0;
            state.smaaCornerRounding = 0;
            break;
        case SmaaPreset::Medium:
            state.smaaThreshold = 0.10f;
            state.smaaMaxSearchSteps = 8;
            state.smaaMaxSearchStepsDiag = 0;
            state.smaaCornerRounding = 0;
            break;
        case SmaaPreset::High:
            state.smaaThreshold = 0.10f;
            state.smaaMaxSearchSteps = 16;
            state.smaaMaxSearchStepsDiag = 8;
            state.smaaCornerRounding = 25;
            break;
        case SmaaPreset::Ultra:
            state.smaaThreshold = 0.05f;
            state.smaaMaxSearchSteps = 32;
            state.smaaMaxSearchStepsDiag = 16;
            state.smaaCornerRounding = 25;
            break;
        case SmaaPreset::Custom:
        default:
            break;
        }
    }

    const char* FrameLimitLabel(FrameLimitMode mode)
    {
        const int index = std::clamp(static_cast<int>(mode), 0, static_cast<int>(FrameLimitMode::Count) - 1);
        return kFrameLimitLabels[static_cast<std::size_t>(index)];
    }

    int FrameLimitFps(FrameLimitMode mode)
    {
        const int index = std::clamp(static_cast<int>(mode), 0, static_cast<int>(FrameLimitMode::Count) - 1);
        return kFrameLimitValues[static_cast<std::size_t>(index)];
    }

    bool IsUncappedFrameLimit(FrameLimitMode mode)
    {
        return mode == FrameLimitMode::Uncapped;
    }

    const char* TextureQualityLabel(TextureQualityPreset preset)
    {
        const int index = std::clamp(static_cast<int>(preset), 0, static_cast<int>(TextureQualityPreset::Count) - 1);
        return kTextureQualityLabels[static_cast<std::size_t>(index)];
    }

    unsigned int TextureQualityMaxDimension(TextureQualityPreset preset)
    {
        switch (preset)
        {
        case TextureQualityPreset::Low:
            return 512u;
        case TextureQualityPreset::Medium:
            return 1024u;
        case TextureQualityPreset::High:
            return 2048u;
        case TextureQualityPreset::Ultra:
            return 4096u;
        case TextureQualityPreset::Max:
        default:
            return 16384u;
        }
    }

    unsigned int TextureQualityMipDrop(TextureQualityPreset preset)
    {
        switch (preset)
        {
        case TextureQualityPreset::Low:
            return 2u;
        case TextureQualityPreset::Medium:
            return 1u;
        case TextureQualityPreset::High:
        case TextureQualityPreset::Ultra:
        case TextureQualityPreset::Max:
        default:
            return 0u;
        }
    }

    float TextureQualityBudgetMultiplier(TextureQualityPreset preset)
    {
        switch (preset)
        {
        case TextureQualityPreset::Low:
            return 0.35f;
        case TextureQualityPreset::Medium:
            return 0.60f;
        case TextureQualityPreset::High:
            return 1.00f;
        case TextureQualityPreset::Ultra:
            return 1.50f;
        case TextureQualityPreset::Max:
        default:
            return 2.00f;
        }
    }

    void ClampSmaaSettings(ProjectSettingsState& state)
    {
        state.smaaThreshold = ClampFinite(state.smaaThreshold, 0.10f, 0.01f, 1.0f);
        state.smaaMaxSearchSteps = std::clamp(state.smaaMaxSearchSteps, 1, 64);
        state.smaaMaxSearchStepsDiag = std::clamp(state.smaaMaxSearchStepsDiag, 0, 64);
        state.smaaCornerRounding = std::clamp(state.smaaCornerRounding, 0, 100);
    }

    void ClampProjectSettings(ProjectSettingsState& state)
    {
        state.editorScale = ClampFinite(state.editorScale, 0.9f, 0.5f, 1.5f);
        ClampSmaaSettings(state);
        const int smaaPresetIndex = std::clamp(static_cast<int>(state.smaaPreset), 0, 4);
        state.smaaPreset = static_cast<SmaaPreset>(smaaPresetIndex);
        const int antiAliasingModeIndex = std::clamp(static_cast<int>(state.antiAliasingMode), 0, static_cast<int>(AntiAliasingMode::Count) - 1);
        state.antiAliasingMode = static_cast<AntiAliasingMode>(antiAliasingModeIndex);
        const int textureQualityIndex = std::clamp(static_cast<int>(state.textureQuality), 0, static_cast<int>(TextureQualityPreset::Count) - 1);
        state.textureQuality = static_cast<TextureQualityPreset>(textureQualityIndex);
        const int frameLimitIndex = std::clamp(static_cast<int>(state.frameLimit), 0, static_cast<int>(FrameLimitMode::Count) - 1);
        state.frameLimit = static_cast<FrameLimitMode>(frameLimitIndex);
        const int tonemapIndex = std::clamp(static_cast<int>(state.tonemapOperator), 0, static_cast<int>(ProjectSettingsState::TonemapOperator::Count) - 1);
        state.tonemapOperator = static_cast<ProjectSettingsState::TonemapOperator>(tonemapIndex);
        const int agxLookIndex = std::clamp(static_cast<int>(state.tonemapAgxLook), 0, static_cast<int>(ProjectSettingsState::AgxLook::Count) - 1);
        state.tonemapAgxLook = static_cast<ProjectSettingsState::AgxLook>(agxLookIndex);
        const int transferIndex = std::clamp(static_cast<int>(state.tonemapDisplayTransfer), 0, static_cast<int>(ProjectSettingsState::DisplayTransferFunction::Count) - 1);
        state.tonemapDisplayTransfer = static_cast<ProjectSettingsState::DisplayTransferFunction>(transferIndex);
        state.tonemapAutoExposureMinEv = ClampFinite(state.tonemapAutoExposureMinEv, -8.0f, -16.0f, 0.0f);
        state.tonemapAutoExposureMaxEv = ClampFinite(state.tonemapAutoExposureMaxEv, 8.0f, 0.0f, 16.0f);
        if (state.tonemapAutoExposureMinEv > state.tonemapAutoExposureMaxEv)
        {
            std::swap(state.tonemapAutoExposureMinEv, state.tonemapAutoExposureMaxEv);
        }
        state.tonemapAutoExposureCompensation = ClampFinite(state.tonemapAutoExposureCompensation, 0.0f, -8.0f, 8.0f);
        state.tonemapAutoExposureSpeedToBright = ClampFinite(state.tonemapAutoExposureSpeedToBright, 1.5f, 0.01f, 20.0f);
        state.tonemapAutoExposureSpeedToDark = ClampFinite(state.tonemapAutoExposureSpeedToDark, 3.0f, 0.01f, 20.0f);
        state.tonemapReinhardWhitePoint = ClampFinite(state.tonemapReinhardWhitePoint, 4.0f, 0.001f, 256.0f);
        state.tonemapExposureBias = ClampFinite(state.tonemapExposureBias, 0.0f, -16.0f, 16.0f);
        state.tonemapOutputGamma = ClampFinite(state.tonemapOutputGamma, 2.2f, 0.1f, 5.0f);
        state.tonemapAcesStrength = ClampFinite(state.tonemapAcesStrength, 1.0f, 0.0f, 4.0f);
        state.tonemapAcesShoulder = ClampFinite(state.tonemapAcesShoulder, 0.5f, 0.05f, 8.0f);
    }

    const char* TonemapOperatorLabel(ProjectSettingsState::TonemapOperator op)
    {
        switch (op)
        {
        case ProjectSettingsState::TonemapOperator::None:
            return "Linear Clip (No Tone Curve)";
        case ProjectSettingsState::TonemapOperator::AgX:
            return "AgX (Modern Filmic)";
        case ProjectSettingsState::TonemapOperator::Aces:
            return "ACES Fitted (AP1 RRT/ODT)";
        case ProjectSettingsState::TonemapOperator::HableFilmic:
            return "Hable Filmic (Uncharted 2)";
        case ProjectSettingsState::TonemapOperator::KhronosPbrNeutral:
            return "Khronos PBR Neutral";
        case ProjectSettingsState::TonemapOperator::Uchimura:
            return "Uchimura (Gran Turismo)";
        case ProjectSettingsState::TonemapOperator::Reinhard:
            return "Reinhard Extended (Luminance)";
        default:
            return "AgX (Modern Filmic)";
        }
    }

    const char* AgxLookLabel(ProjectSettingsState::AgxLook look)
    {
        switch (look)
        {
        case ProjectSettingsState::AgxLook::Default:
            return "Default";
        case ProjectSettingsState::AgxLook::Punchy:
            return "Punchy";
        case ProjectSettingsState::AgxLook::Golden:
            return "Golden";
        default:
            return "Default";
        }
    }

    const char* DisplayTransferFunctionLabel(ProjectSettingsState::DisplayTransferFunction transfer)
    {
        switch (transfer)
        {
        case ProjectSettingsState::DisplayTransferFunction::SrgbPiecewise:
            return "sRGB (IEC 61966-2-1)";
        case ProjectSettingsState::DisplayTransferFunction::PureGamma:
            return "Pure Gamma Curve";
        default:
            return "sRGB (IEC 61966-2-1)";
        }
    }

    const char* AntiAliasingModeLabel(AntiAliasingMode mode)
    {
        switch (mode)
        {
        case AntiAliasingMode::None:
            return "Off";
        case AntiAliasingMode::Smaa:
            return "SMAA";
        default:
            return "SMAA";
        }
    }

    const char* ProjectSettingsLabel()
    {
        return "Project Settings";
    }
}
