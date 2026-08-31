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

        int ClampFiniteInt(int value, int /*fallback*/, int minimum, int maximum)
        {
            return std::clamp(value, minimum, maximum);
        }
    }

    PostProcessVolumeState DefaultPostProcessVolumeState()
    {
        PostProcessVolumeState state{};
        state.exposure = kDefaultPostProcessExposure;
        state.temperature = kDefaultPostProcessTemperature;
        state.tint = kDefaultPostProcessTint;
        state.contrast = kDefaultPostProcessContrast;
        state.saturation = kDefaultPostProcessSaturation;
        state.shadows = kDefaultPostProcessShadows;
        state.highlight = kDefaultPostProcessHighlight;
        state.brightness = kDefaultPostProcessBrightness;
        state.gamma = kDefaultPostProcessGamma;
        state.blendRadius = kDefaultPostProcessBlendRadius;
        state.weight = kDefaultPostProcessWeight;
        state.priority = kDefaultPostProcessPriority;
        return state;
    }

    void ClampPostProcessVolumeState(PostProcessVolumeState& state)
    {
        state.exposure = ClampFinite(state.exposure, kDefaultPostProcessExposure, -64.0f, 64.0f);
        state.temperature = ClampFinite(state.temperature, kDefaultPostProcessTemperature, 1000.0f, 15000.0f);
        state.tint = ClampFinite(state.tint, kDefaultPostProcessTint, -100.0f, 100.0f);
        state.contrast = ClampFinite(state.contrast, kDefaultPostProcessContrast, 0.0f, 4.0f);
        state.saturation = ClampFinite(state.saturation, kDefaultPostProcessSaturation, 0.0f, 4.0f);
        state.shadows = ClampFinite(state.shadows, kDefaultPostProcessShadows, 0.0f, 4.0f);
        state.highlight = ClampFinite(state.highlight, kDefaultPostProcessHighlight, 0.0f, 4.0f);
        state.brightness = ClampFinite(state.brightness, kDefaultPostProcessBrightness, 0.0f, 4.0f);
        state.gamma = ClampFinite(state.gamma, kDefaultPostProcessGamma, 0.001f, 32.0f);
        state.blendRadius = ClampFinite(state.blendRadius, kDefaultPostProcessBlendRadius, 0.0f, 1000.0f);
        state.weight = ClampFinite(state.weight, kDefaultPostProcessWeight, 0.0f, 1.0f);
        state.priority = ClampFiniteInt(state.priority, kDefaultPostProcessPriority, -100, 100);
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
        volume.gradingSecondary[2] = sanitized.temperature;
        volume.gradingSecondary[3] = sanitized.tint;
        volume.blendingParams[0] = sanitized.blendRadius;
        volume.blendingParams[1] = sanitized.weight;
        volume.blendingParams[2] = static_cast<float>(sanitized.priority);
        volume.blendingParams[3] = 0.0f;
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

    std::array<float, 3> CalculateWhiteBalanceGains(float temperatureKelvin, float tint)
    {
        const float temp = std::clamp(temperatureKelvin, 1000.0f, 15000.0f) / 100.0f;
        float r = 0.0f;
        float g = 0.0f;
        float b = 0.0f;

        // Red
        if (temp <= 66.0f)
        {
            r = 1.0f;
        }
        else
        {
            r = std::clamp(329.698727446f * std::pow(temp - 60.0f, -0.1332047592f) / 255.0f, 0.0f, 1.0f);
        }

        // Green
        if (temp <= 66.0f)
        {
            g = std::clamp((99.4708025861f * std::log(temp) - 161.1195681661f) / 255.0f, 0.0f, 1.0f);
        }
        else
        {
            g = std::clamp(288.1221695283f * std::pow(temp - 60.0f, -0.0755148492f) / 255.0f, 0.0f, 1.0f);
        }

        // Blue
        if (temp >= 66.0f)
        {
            b = 1.0f;
        }
        else if (temp <= 19.0f)
        {
            b = 0.0f;
        }
        else
        {
            b = std::clamp((138.5177312231f * std::log(temp - 10.0f) - 305.0447927307f) / 255.0f, 0.0f, 1.0f);
        }

        auto srgbToLinear = [](float c) {
            return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
        };

        const float linR = std::max(srgbToLinear(r), 1e-4f);
        const float linG = std::max(srgbToLinear(g), 1e-4f);
        const float linB = std::max(srgbToLinear(b), 1e-4f);

        float gainR = 1.0f / linR;
        float gainG = 1.0f / linG;
        float gainB = 1.0f / linB;

        // Apply green/magenta tint (-100 to +100)
        const float tintFactor = std::exp2(-std::clamp(tint, -100.0f, 100.0f) / 50.0f);
        gainG *= tintFactor;

        // Normalize so Rec.709 luminance gain around 6500K is 1.0
        const float lum = gainR * 0.2126f + gainG * 0.7152f + gainB * 0.0722f;
        if (lum > 1e-5f)
        {
            gainR /= lum;
            gainG /= lum;
            gainB /= lum;
        }

        return { gainR, gainG, gainB };
    }

    PostProcessVolumeState EvaluatePostProcessSettings(
        const std::array<float, 3>& cameraPosition,
        const std::vector<PostProcessVolumeItem>& volumes)
    {
        PostProcessVolumeState result = DefaultPostProcessVolumeState();

        // 1. Gather baseline unbound volume if any
        int basePriority = -1000;
        for (const auto& item : volumes)
        {
            if (item.volume.unbound)
            {
                if (item.volume.priority >= basePriority)
                {
                    result = item.volume;
                    basePriority = item.volume.priority;
                }
            }
        }

        // 2. Evaluate bounded volumes with distance feathering and priority
        struct ActiveVolume
        {
            PostProcessVolumeState volume;
            float weight = 0.0f;
            int priority = 0;
        };
        std::vector<ActiveVolume> activeVolumes;
        activeVolumes.reserve(volumes.size());

        for (const auto& item : volumes)
        {
            if (item.volume.unbound)
            {
                continue;
            }

            const auto& pv = item.volume;
            const float halfX = std::max(std::abs(item.scale[0]) * 0.5f, 0.001f);
            const float halfY = std::max(std::abs(item.scale[1]) * 0.5f, 0.001f);
            const float halfZ = std::max(std::abs(item.scale[2]) * 0.5f, 0.001f);

            const float dx = std::abs(cameraPosition[0] - item.position[0]);
            const float dy = std::abs(cameraPosition[1] - item.position[1]);
            const float dz = std::abs(cameraPosition[2] - item.position[2]);

            // Outside bounding box
            if (dx > halfX || dy > halfY || dz > halfZ)
            {
                continue;
            }

            const float blend = std::max(pv.blendRadius, 0.001f);
            const float innerX = std::max(halfX - blend, 0.0f);
            const float innerY = std::max(halfY - blend, 0.0f);
            const float innerZ = std::max(halfZ - blend, 0.0f);

            const float fx = (dx <= innerX) ? 1.0f : (1.0f - (dx - innerX) / std::max(halfX - innerX, 0.0001f));
            const float fy = (dy <= innerY) ? 1.0f : (1.0f - (dy - innerY) / std::max(halfY - innerY, 0.0001f));
            const float fz = (dz <= innerZ) ? 1.0f : (1.0f - (dz - innerZ) / std::max(halfZ - innerZ, 0.0001f));

            const float rawFactor = std::clamp(std::min({ fx, fy, fz }), 0.0f, 1.0f);
            const float smoothFactor = rawFactor * rawFactor * (3.0f - 2.0f * rawFactor); // Hermite smoothstep
            const float finalWeight = smoothFactor * std::clamp(pv.weight, 0.0f, 1.0f);

            if (finalWeight > 0.0001f)
            {
                activeVolumes.push_back({ pv, finalWeight, pv.priority });
            }
        }

        std::sort(activeVolumes.begin(), activeVolumes.end(), [](const ActiveVolume& a, const ActiveVolume& b) {
            return a.priority < b.priority;
        });

        for (const auto& av : activeVolumes)
        {
            const float w = av.weight;
            result.exposure = std::lerp(result.exposure, av.volume.exposure, w);
            result.temperature = std::lerp(result.temperature, av.volume.temperature, w);
            result.tint = std::lerp(result.tint, av.volume.tint, w);
            result.contrast = std::lerp(result.contrast, av.volume.contrast, w);
            result.saturation = std::lerp(result.saturation, av.volume.saturation, w);
            result.shadows = std::lerp(result.shadows, av.volume.shadows, w);
            result.highlight = std::lerp(result.highlight, av.volume.highlight, w);
            result.brightness = std::lerp(result.brightness, av.volume.brightness, w);
            result.gamma = std::lerp(result.gamma, av.volume.gamma, w);
        }

        ClampPostProcessVolumeState(result);
        return result;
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
