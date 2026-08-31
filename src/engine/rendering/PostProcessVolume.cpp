#include "PostProcessVolume.h"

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
        state.exposure = ClampFinite(state.exposure, kDefaultPostProcessExposure, -64.0f, 64.0f);
        state.brightness = ClampFinite(state.brightness, kDefaultPostProcessBrightness, 0.0f, 32.0f);
        state.saturation = ClampFinite(state.saturation, kDefaultPostProcessSaturation, -32.0f, 32.0f);
        state.gamma = ClampFinite(state.gamma, kDefaultPostProcessGamma, 0.001f, 32.0f);
        state.highlight = ClampFinite(state.highlight, kDefaultPostProcessHighlight, -32.0f, 32.0f);
        state.shadows = ClampFinite(state.shadows, kDefaultPostProcessShadows, -32.0f, 32.0f);
        state.contrast = ClampFinite(state.contrast, kDefaultPostProcessContrast, -32.0f, 32.0f);
    }

    void PackPostProcessVolumeGpu(const PostProcessVolumeState& state, PostProcessVolumeGpu& volume)
    {
        PostProcessVolumeState sanitized = state;
        ClampPostProcessVolumeState(sanitized);
        volume.gradingPrimary[0] = sanitized.saturation;
        volume.gradingPrimary[1] = sanitized.gamma;
        volume.gradingPrimary[2] = sanitized.highlight;
        volume.gradingPrimary[3] = sanitized.shadows;
        volume.gradingSecondary[0] = sanitized.contrast;
        volume.gradingSecondary[1] = sanitized.brightness;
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
