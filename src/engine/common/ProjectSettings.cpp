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

    void ClampSmaaSettings(ProjectSettingsState& state)
    {
        state.smaaThreshold = ClampFinite(state.smaaThreshold, 0.10f, 0.01f, 1.0f);
        state.smaaMaxSearchSteps = std::clamp(state.smaaMaxSearchSteps, 1, 64);
        state.smaaMaxSearchStepsDiag = std::clamp(state.smaaMaxSearchStepsDiag, 0, 64);
        state.smaaCornerRounding = std::clamp(state.smaaCornerRounding, 0, 100);
    }

    void ClampTaaSettings(ProjectSettingsState& state)
    {
        state.taaHistoryWeight = ClampFinite(state.taaHistoryWeight, 0.94f, 0.0f, 0.995f);
        state.taaClampGamma = ClampFinite(state.taaClampGamma, 1.25f, 0.0f, 4.0f);
        state.taaMotionRejection = ClampFinite(state.taaMotionRejection, 128.0f, 1.0f, 2048.0f);
        state.taaDepthRejection = ClampFinite(state.taaDepthRejection, 0.6f, 0.00001f, 1.0f);
        state.taaJitterScale = ClampFinite(state.taaJitterScale, 1.0f, 0.0f, 2.0f);
        state.taaSharpness = ClampFinite(state.taaSharpness, 0.0f, 0.0f, 1.0f);
        state.taaJitterPhaseCount = std::clamp(state.taaJitterPhaseCount, 2, 64);
    }

    void ClampProjectSettings(ProjectSettingsState& state)
    {
        state.editorScale = ClampFinite(state.editorScale, 0.9f, 0.5f, 1.5f);
        ClampSmaaSettings(state);
        ClampTaaSettings(state);
        const int smaaPresetIndex = std::clamp(static_cast<int>(state.smaaPreset), 0, 4);
        state.smaaPreset = static_cast<SmaaPreset>(smaaPresetIndex);
        const int antiAliasingModeIndex = std::clamp(static_cast<int>(state.antiAliasingMode), 0, static_cast<int>(AntiAliasingMode::Count) - 1);
        state.antiAliasingMode = static_cast<AntiAliasingMode>(antiAliasingModeIndex);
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
        case AntiAliasingMode::Taa:
            return "TAA";
        default:
            return "SMAA";
        }
    }

    const char* ProjectSettingsLabel()
    {
        return "Project Settings";
    }
}
