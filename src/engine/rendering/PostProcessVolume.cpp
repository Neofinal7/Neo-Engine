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
        state.reflectionMethod = kDefaultReflectionMethod;
        state.sssrIntensity = kDefaultSssrIntensity;
        state.sssrIblFactor = kDefaultSssrIblFactor;
        state.sssrTemporalStabilityFactor = kDefaultSssrTemporalStabilityFactor;
        state.sssrTargetFrameTimeMs = kDefaultSssrTargetFrameTimeMs;
        state.sssrDepthBufferThickness = kDefaultSssrDepthBufferThickness;
        state.sssrRoughnessThreshold = kDefaultSssrRoughnessThreshold;
        state.sssrVarianceThreshold = kDefaultSssrVarianceThreshold;
        state.sssrMaxTraversalIntersections = kDefaultSssrMaxTraversalIntersections;
        state.sssrMinTraversalOccupancy = kDefaultSssrMinTraversalOccupancy;
        state.sssrMostDetailedMip = kDefaultSssrMostDetailedMip;
        state.sssrSamplesPerQuad = kDefaultSssrSamplesPerQuad;
        state.sssrDenoiserEnabled = kDefaultSssrDenoiserEnabled;
        state.sssrResolutionMode = kDefaultSssrResolutionMode;
        state.sssrDenoiserMode = kDefaultSssrDenoiserMode;
        state.sssrTemporalVarianceGuidedTracing = kDefaultSssrTemporalVarianceGuidedTracing;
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
        state.sssrIntensity = std::clamp(state.sssrIntensity, 0.0f, 4.0f);
        state.sssrIblFactor = std::clamp(state.sssrIblFactor, 0.0f, 4.0f);
        state.sssrTemporalStabilityFactor = std::clamp(state.sssrTemporalStabilityFactor, 0.0f, 1.0f);
        state.sssrTargetFrameTimeMs = std::clamp(state.sssrTargetFrameTimeMs, 0.0f, 1000.0f);
        state.sssrDepthBufferThickness = std::clamp(state.sssrDepthBufferThickness, 0.0f, 8.0f);
        state.sssrRoughnessThreshold = std::clamp(state.sssrRoughnessThreshold, 0.0f, 1.0f);
        state.sssrVarianceThreshold = std::clamp(state.sssrVarianceThreshold, 0.0f, 1.0f);
        state.sssrMaxTraversalIntersections = std::clamp(state.sssrMaxTraversalIntersections, 1, 512);
        state.sssrMinTraversalOccupancy = std::clamp(state.sssrMinTraversalOccupancy, 1, 64);
        state.sssrMostDetailedMip = std::clamp(state.sssrMostDetailedMip, 0, 12);
        state.sssrSamplesPerQuad = std::clamp(state.sssrSamplesPerQuad, 1, 4);
        state.sssrResolutionMode = static_cast<SssrResolutionMode>(
            std::clamp(static_cast<int>(state.sssrResolutionMode), 0, 1));
        state.sssrDenoiserMode = static_cast<SssrDenoiserMode>(
            std::clamp(static_cast<int>(state.sssrDenoiserMode), 0, 1));
    }

    void PackPostProcessVolumeGpu(const PostProcessVolumeState& state, PostProcessVolumeGpu& volume)
    {
        volume.gradingSecondary[2] = static_cast<float>(static_cast<std::uint8_t>(state.reflectionMethod));
        volume.gradingSecondary[3] = state.sssrTemporalVarianceGuidedTracing ? 1.0f : 0.0f;
        volume.sssrParams[0] = state.sssrIntensity;
        volume.sssrParams[1] = state.sssrIblFactor;
        volume.sssrParams[2] = state.sssrDepthBufferThickness;
        volume.sssrParams[3] = state.sssrRoughnessThreshold;
        volume.sssrTuning[0] = state.sssrTemporalStabilityFactor;
        volume.sssrTuning[1] = state.sssrVarianceThreshold;
        volume.sssrTuning[2] = static_cast<float>(state.sssrMaxTraversalIntersections);
        volume.sssrTuning[3] = static_cast<float>(state.sssrMinTraversalOccupancy);
        volume.sssrDispatch[0] = static_cast<float>(state.sssrMostDetailedMip);
        volume.sssrDispatch[1] = static_cast<float>(state.sssrSamplesPerQuad);
        volume.sssrDispatch[2] = state.sssrTemporalVarianceGuidedTracing ? 1.0f : 0.0f;
        volume.sssrDispatch[3] = state.sssrDenoiserEnabled ? 1.0f : 0.0f;
    }

    const char* ReflectionMethodLabel(ReflectionMethod method)
    {
        switch (method)
        {
        case ReflectionMethod::None:
            return "None";
        case ReflectionMethod::Sssr:
            return "SSSR";
        default:
            return "SSSR";
        }
    }

    const char* SssrResolutionModeLabel(SssrResolutionMode mode)
    {
        switch (mode)
        {
        case SssrResolutionMode::Full:
            return "Full";
        case SssrResolutionMode::Half:
            return "Half";
        default:
            return "Half";
        }
    }

    const char* SssrDenoiserModeLabel(SssrDenoiserMode mode)
    {
        switch (mode)
        {
        case SssrDenoiserMode::FidelityFX:
            return "FidelityFX";
        case SssrDenoiserMode::Fast:
            return "Fast";
        default:
            return "Fast";
        }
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
