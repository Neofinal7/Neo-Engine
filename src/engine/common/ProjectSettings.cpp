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
        state.tonemapReinhardWhitePoint = ClampFinite(state.tonemapReinhardWhitePoint, 4.0f, 0.001f, 256.0f);
        state.tonemapAcesStrength = ClampFinite(state.tonemapAcesStrength, 1.0f, 0.0f, 4.0f);
        state.tonemapAcesShoulder = ClampFinite(state.tonemapAcesShoulder, 0.5f, 0.05f, 8.0f);
    }

    const char* TonemapOperatorLabel(ProjectSettingsState::TonemapOperator op)
    {
        switch (op)
        {
        case ProjectSettingsState::TonemapOperator::None:
            return "None";
        case ProjectSettingsState::TonemapOperator::Reinhard:
            return "Reinhard";
        case ProjectSettingsState::TonemapOperator::Aces:
            return "ACES";
        default:
            return "ACES";
        }
    }

    const char* AntiAliasingModeLabel(AntiAliasingMode mode)
    {
        switch (mode)
        {
        case AntiAliasingMode::None:
            return "None";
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
