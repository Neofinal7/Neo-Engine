#include "ProjectSettings.h"

#include <algorithm>

namespace Neo::Engine::Internal
{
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
        state.smaaThreshold = std::clamp(state.smaaThreshold, 0.01f, 1.0f);
        state.smaaMaxSearchSteps = std::clamp(state.smaaMaxSearchSteps, 1, 64);
        state.smaaMaxSearchStepsDiag = std::clamp(state.smaaMaxSearchStepsDiag, 0, 64);
        state.smaaCornerRounding = std::clamp(state.smaaCornerRounding, 0, 100);
    }

    void ClampTaaSettings(ProjectSettingsState& state)
    {
        state.taaHistoryWeight = std::clamp(state.taaHistoryWeight, 0.0f, 0.995f);
        state.taaClampGamma = std::clamp(state.taaClampGamma, 0.0f, 4.0f);
        state.taaMotionRejection = std::clamp(state.taaMotionRejection, 1.0f, 2048.0f);
        state.taaDepthRejection = std::clamp(state.taaDepthRejection, 0.00001f, 1.0f);
        state.taaJitterScale = std::clamp(state.taaJitterScale, 0.0f, 2.0f);
        state.taaSharpness = std::clamp(state.taaSharpness, 0.0f, 1.0f);
        state.taaJitterPhaseCount = std::clamp(state.taaJitterPhaseCount, 2, 64);
    }

    void ClampProjectSettings(ProjectSettingsState& state)
    {
        state.editorScale = std::clamp(state.editorScale, 0.5f, 1.5f);
        ClampSmaaSettings(state);
        ClampTaaSettings(state);
        const int antiAliasingModeIndex = std::clamp(static_cast<int>(state.antiAliasingMode), 0, static_cast<int>(AntiAliasingMode::Count) - 1);
        state.antiAliasingMode = static_cast<AntiAliasingMode>(antiAliasingModeIndex);
        const int frameLimitIndex = std::clamp(static_cast<int>(state.frameLimit), 0, static_cast<int>(FrameLimitMode::Count) - 1);
        state.frameLimit = static_cast<FrameLimitMode>(frameLimitIndex);
        const int tonemapIndex = std::clamp(static_cast<int>(state.tonemapOperator), 0, static_cast<int>(ProjectSettingsState::TonemapOperator::Count) - 1);
        state.tonemapOperator = static_cast<ProjectSettingsState::TonemapOperator>(tonemapIndex);
        state.tonemapReinhardWhitePoint = std::clamp(state.tonemapReinhardWhitePoint, 0.001f, 256.0f);
        state.tonemapAcesStrength = std::clamp(state.tonemapAcesStrength, 0.0f, 4.0f);
        state.tonemapAcesShoulder = std::clamp(state.tonemapAcesShoulder, 0.05f, 8.0f);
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
