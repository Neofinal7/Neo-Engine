#include "PostProcessVolume.h"

#include <algorithm>
#include <cmath>

namespace Neo::Engine::Internal
{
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
        state.exposure = std::clamp(state.exposure, -64.0f, 64.0f);
        state.brightness = std::clamp(state.brightness, 0.0f, 32.0f);
        state.saturation = std::clamp(state.saturation, -32.0f, 32.0f);
        state.gamma = std::clamp(state.gamma, 0.001f, 32.0f);
        state.highlight = std::clamp(state.highlight, -32.0f, 32.0f);
        state.shadows = std::clamp(state.shadows, -32.0f, 32.0f);
        state.contrast = std::clamp(state.contrast, -32.0f, 32.0f);
    }

    void PackPostProcessVolumeGpu(const PostProcessVolumeState& state, PostProcessVolumeGpu& volume)
    {
        volume.gradingSecondary[2] = 0.0f;
        volume.gradingSecondary[3] = 0.0f;
        volume.reserved0[0] = 0.0f;
        volume.reserved0[1] = 0.0f;
        volume.reserved0[2] = 0.0f;
        volume.reserved0[3] = 0.0f;
        volume.reserved1[0] = 0.0f;
        volume.reserved1[1] = 0.0f;
        volume.reserved1[2] = 0.0f;
        volume.reserved1[3] = 0.0f;
        volume.reserved2[0] = 0.0f;
        volume.reserved2[1] = 0.0f;
        volume.reserved2[2] = 0.0f;
        volume.reserved2[3] = 0.0f;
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
}
