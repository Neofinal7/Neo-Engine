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

        using Matrix3 = std::array<float, 9>;

        std::array<float, 3> Multiply(const Matrix3& matrix, const std::array<float, 3>& value)
        {
            return
            {
                matrix[0] * value[0] + matrix[1] * value[1] + matrix[2] * value[2],
                matrix[3] * value[0] + matrix[4] * value[1] + matrix[5] * value[2],
                matrix[6] * value[0] + matrix[7] * value[1] + matrix[8] * value[2]
            };
        }

        Matrix3 Multiply(const Matrix3& left, const Matrix3& right)
        {
            Matrix3 result{};
            for (std::size_t row = 0; row < 3; ++row)
            {
                for (std::size_t column = 0; column < 3; ++column)
                {
                    result[row * 3 + column] = left[row * 3 + 0] * right[0 * 3 + column]
                        + left[row * 3 + 1] * right[1 * 3 + column]
                        + left[row * 3 + 2] * right[2 * 3 + column];
                }
            }
            return result;
        }

        std::array<float, 2> PlanckianChromaticity(float temperatureKelvin)
        {
            const float temperature = std::clamp(temperatureKelvin, 1000.0f, 15000.0f);
            const float temperature2 = temperature * temperature;
            const float temperature3 = temperature2 * temperature;

            float x = 0.0f;
            if (temperature <= 4000.0f)
            {
                x = -0.2661239e9f / temperature3 - 0.2343580e6f / temperature2
                    + 0.8776956e3f / temperature + 0.179910f;
            }
            else
            {
                x = -3.0258469e9f / temperature3 + 2.1070379e6f / temperature2
                    + 0.2226347e3f / temperature + 0.240390f;
            }

            float y = 0.0f;
            if (temperature <= 2222.0f)
            {
                y = -1.1063814f * x * x * x - 1.34811020f * x * x + 2.18555832f * x - 0.20219683f;
            }
            else if (temperature <= 4000.0f)
            {
                y = -0.9549476f * x * x * x - 1.37418593f * x * x + 2.09137015f * x - 0.16748867f;
            }
            else
            {
                y = 3.0817580f * x * x * x - 5.87338670f * x * x + 3.75112997f * x - 0.37001483f;
            }

            return { std::clamp(x, 0.05f, 0.75f), std::clamp(y, 0.05f, 0.90f) };
        }

        std::array<float, 3> XyToXyz(const std::array<float, 2>& chromaticity)
        {
            const float y = std::max(chromaticity[1], 1e-4f);
            return { chromaticity[0] / y, 1.0f, (1.0f - chromaticity[0] - chromaticity[1]) / y };
        }
    }

    PostProcessVolumeState DefaultPostProcessVolumeState()
    {
        PostProcessVolumeState state{};
        state.exposureMode = kDefaultPostProcessExposureMode;
        state.exposure = kDefaultPostProcessExposure;
        state.autoExposureMinEv = kDefaultPostProcessAutoExposureMinEv;
        state.autoExposureMaxEv = kDefaultPostProcessAutoExposureMaxEv;
        state.autoExposureCompensation = kDefaultPostProcessAutoExposureCompensation;
        state.autoExposureSpeedToBright = kDefaultPostProcessAutoExposureSpeedToBright;
        state.autoExposureSpeedToDark = kDefaultPostProcessAutoExposureSpeedToDark;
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
        const int exposureModeIndex = std::clamp(
            static_cast<int>(state.exposureMode),
            static_cast<int>(PostProcessExposureMode::Auto),
            static_cast<int>(PostProcessExposureMode::Manual));
        state.exposureMode = static_cast<PostProcessExposureMode>(exposureModeIndex);
        state.exposure = ClampFinite(state.exposure, kDefaultPostProcessExposure, -64.0f, 64.0f);
        state.autoExposureMinEv = ClampFinite(state.autoExposureMinEv, kDefaultPostProcessAutoExposureMinEv, -16.0f, 0.0f);
        state.autoExposureMaxEv = ClampFinite(state.autoExposureMaxEv, kDefaultPostProcessAutoExposureMaxEv, 0.0f, 16.0f);
        if (state.autoExposureMinEv > state.autoExposureMaxEv)
        {
            std::swap(state.autoExposureMinEv, state.autoExposureMaxEv);
        }
        state.autoExposureCompensation = ClampFinite(state.autoExposureCompensation, kDefaultPostProcessAutoExposureCompensation, -8.0f, 8.0f);
        state.autoExposureSpeedToBright = ClampFinite(state.autoExposureSpeedToBright, kDefaultPostProcessAutoExposureSpeedToBright, 0.01f, 20.0f);
        state.autoExposureSpeedToDark = ClampFinite(state.autoExposureSpeedToDark, kDefaultPostProcessAutoExposureSpeedToDark, 0.01f, 20.0f);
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
        volume.reserved1[0] = static_cast<float>(static_cast<int>(sanitized.exposureMode));
        volume.reserved1[1] = sanitized.autoExposureMinEv;
        volume.reserved1[2] = sanitized.autoExposureMaxEv;
        volume.reserved1[3] = sanitized.autoExposureCompensation;
        volume.reserved2[0] = sanitized.autoExposureSpeedToBright;
        volume.reserved2[1] = sanitized.autoExposureSpeedToDark;
        volume.reserved2[2] = 0.0f;
        volume.reserved2[3] = 0.0f;
    }

    float PostProcessExposureScaleFromEv100(float ev100)
    {
        return std::exp2(-ev100);
    }

    std::array<float, 12> CalculateWhiteBalanceMatrix(float temperatureKelvin, float tint)
    {
        constexpr Matrix3 kIdentity
        {
            1.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 1.0f
        };
        auto pack = [](const Matrix3& matrix)
        {
            return std::array<float, 12>
            {
                matrix[0], matrix[1], matrix[2], 0.0f,
                matrix[3], matrix[4], matrix[5], 0.0f,
                matrix[6], matrix[7], matrix[8], 0.0f
            };
        };

        const float sanitizedTemperature = ClampFinite(temperatureKelvin, kDefaultPostProcessTemperature, 1000.0f, 15000.0f);
        const float sanitizedTint = ClampFinite(tint, kDefaultPostProcessTint, -100.0f, 100.0f);
        if (std::abs(sanitizedTemperature - kDefaultPostProcessTemperature) < 0.001f
            && std::abs(sanitizedTint) < 0.001f)
        {
            return pack(kIdentity);
        }

        // Linear Rec.709 / sRGB D65 matrices. Bradford is used instead of
        // RGB channel gains so neutral colors remain neutral after adaptation.
        constexpr Matrix3 kRgbToXyz
        {
            0.4123908f, 0.3575843f, 0.1804808f,
            0.2126390f, 0.7151687f, 0.0721923f,
            0.0193308f, 0.1191948f, 0.9505322f
        };
        constexpr Matrix3 kXyzToRgb
        {
             3.2409699f, -1.5373832f, -0.4986108f,
            -0.9692436f,  1.8759675f,  0.0415551f,
             0.0556301f, -0.2039770f,  1.0569715f
        };
        constexpr Matrix3 kBradford
        {
             0.8951f,  0.2664f, -0.1614f,
            -0.7502f,  1.7135f,  0.0367f,
             0.0389f, -0.0685f,  1.0296f
        };
        constexpr Matrix3 kBradfordInverse
        {
             0.986993f, -0.147054f,  0.159963f,
             0.432305f,  0.518360f,  0.049291f,
            -0.008529f,  0.040043f,  0.968487f
        };

        std::array<float, 2> targetXy = PlanckianChromaticity(sanitizedTemperature);
        // A bounded shift along the Planckian y axis provides a predictable
        // green/magenta artist control while retaining a physically sensible
        // chromatic adaptation transform.
        targetXy[1] = std::clamp(targetXy[1] + sanitizedTint * 0.00035f, 0.05f, 0.90f);

        // A white-balance setting describes the illuminant the camera should
        // neutralize, so adapt from that selected white into the D65 working
        // white rather than tinting D65 toward the selected illuminant.
        const std::array<float, 3> sourceLms = Multiply(kBradford, XyToXyz(targetXy));
        const std::array<float, 3> targetLms = Multiply(kBradford, XyToXyz({ 0.3127f, 0.3290f }));
        Matrix3 lmsScale{};
        lmsScale[0] = std::clamp(targetLms[0] / std::max(std::abs(sourceLms[0]), 1e-4f), 0.0f, 16.0f);
        lmsScale[4] = std::clamp(targetLms[1] / std::max(std::abs(sourceLms[1]), 1e-4f), 0.0f, 16.0f);
        lmsScale[8] = std::clamp(targetLms[2] / std::max(std::abs(sourceLms[2]), 1e-4f), 0.0f, 16.0f);

        const Matrix3 adaptation = Multiply(kBradfordInverse, Multiply(lmsScale, kBradford));
        const Matrix3 matrix = Multiply(kXyzToRgb, Multiply(adaptation, kRgbToXyz));
        return pack(matrix);
    }

    PostProcessVolumeState EvaluatePostProcessSettings(
        const std::array<float, 3>& cameraPosition,
        const std::vector<PostProcessVolumeItem>& volumes,
        bool* hasActiveVolume)
    {
        PostProcessVolumeState result = DefaultPostProcessVolumeState();
        bool hasBaselineVolume = false;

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
                    hasBaselineVolume = true;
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
            // Exposure mode is discrete. Let a volume take ownership once it
            // has the majority of the blend while its numeric settings still
            // interpolate smoothly through the feathered boundary.
            if (w >= 0.5f)
            {
                result.exposureMode = av.volume.exposureMode;
            }
            result.exposure = std::lerp(result.exposure, av.volume.exposure, w);
            result.autoExposureMinEv = std::lerp(result.autoExposureMinEv, av.volume.autoExposureMinEv, w);
            result.autoExposureMaxEv = std::lerp(result.autoExposureMaxEv, av.volume.autoExposureMaxEv, w);
            result.autoExposureCompensation = std::lerp(result.autoExposureCompensation, av.volume.autoExposureCompensation, w);
            result.autoExposureSpeedToBright = std::lerp(result.autoExposureSpeedToBright, av.volume.autoExposureSpeedToBright, w);
            result.autoExposureSpeedToDark = std::lerp(result.autoExposureSpeedToDark, av.volume.autoExposureSpeedToDark, w);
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
        if (hasActiveVolume != nullptr)
        {
            *hasActiveVolume = hasBaselineVolume || !activeVolumes.empty();
        }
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

    const char* PostProcessExposureModeLabel(PostProcessExposureMode mode)
    {
        switch (mode)
        {
        case PostProcessExposureMode::Auto:
            return "Auto (Adaptive)";
        case PostProcessExposureMode::Manual:
            return "Manual (Fixed EV)";
        default:
            return "Auto (Adaptive)";
        }
    }

    const char* PostProcessVolumeLabel()
    {
        return "Post Process Volume";
    }
}
