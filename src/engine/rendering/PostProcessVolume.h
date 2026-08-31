#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace Neo::Engine::Internal
{
    enum class SmaaPreset : std::uint8_t
    {
        Low = 0,
        Medium = 1,
        High = 2,
        Ultra = 3,
        Custom = 4
    };

    struct PostProcessVolumeState
    {
        bool unbound = false;
        float exposure = 0.0f;          // EV100 compensation (0.0 = neutral)
        float temperature = 6500.0f;    // White balance Kelvin (6500K = D65 daylight neutral)
        float tint = 0.0f;              // Green-Magenta tint (-100.0 to +100.0)
        float contrast = 1.0f;          // HDR Log Contrast (0.0 to 2.0)
        float saturation = 1.0f;        // HDR Saturation (0.0 to 2.0)
        float shadows = 1.0f;           // Shadow lift/gain (0.0 to 2.0)
        float highlight = 1.0f;         // Highlight gain (0.0 to 2.0)
        float brightness = 1.0f;        // Global post gain (0.0 to 2.0)
        float gamma = 1.0f;             // Midtone exponent / legacy gamma
        float blendRadius = 1.0f;       // Distance feathering in world units
        float weight = 1.0f;            // Volume influence factor (0.0 to 1.0)
        int priority = 0;               // Layering priority
    };

    struct PostProcessVolumeGpu
    {
        float centerExposure[4]{};      // xyz: center, w: exposure scale (2^-EV100)
        float extentUnbound[4]{};       // xyz: half extent, w: unbound flag (1.0 or 0.0)
        float gradingPrimary[4]{};      // x: saturation, y: gamma, z: highlight, w: shadows
        float gradingSecondary[4]{};    // x: contrast, y: brightness, z: temperature, w: tint
        float blendingParams[4]{};      // x: blendRadius, y: weight, z: priority, w: reserved
        float reserved1[4]{};
        float reserved2[4]{};
    };

    struct PostProcessVolumeItem
    {
        PostProcessVolumeState volume;
        std::array<float, 3> position{};
        std::array<float, 3> scale{ 1.0f, 1.0f, 1.0f };
    };

    inline constexpr float kDefaultPostProcessExposure = 0.0f;
    inline constexpr float kDefaultPostProcessTemperature = 6500.0f;
    inline constexpr float kDefaultPostProcessTint = 0.0f;
    inline constexpr float kDefaultPostProcessContrast = 1.0f;
    inline constexpr float kDefaultPostProcessSaturation = 1.0f;
    inline constexpr float kDefaultPostProcessShadows = 1.0f;
    inline constexpr float kDefaultPostProcessHighlight = 1.0f;
    inline constexpr float kDefaultPostProcessBrightness = 1.0f;
    inline constexpr float kDefaultPostProcessGamma = 1.0f;
    inline constexpr float kDefaultPostProcessBlendRadius = 1.0f;
    inline constexpr float kDefaultPostProcessWeight = 1.0f;
    inline constexpr int kDefaultPostProcessPriority = 0;

    PostProcessVolumeState DefaultPostProcessVolumeState();
    void ClampPostProcessVolumeState(PostProcessVolumeState& state);
    void PackPostProcessVolumeGpu(const PostProcessVolumeState& state, PostProcessVolumeGpu& volume);
    float PostProcessExposureScaleFromEv100(float ev100);
    std::array<float, 3> CalculateWhiteBalanceGains(float temperatureKelvin, float tint);
    PostProcessVolumeState EvaluatePostProcessSettings(
        const std::array<float, 3>& cameraPosition,
        const std::vector<PostProcessVolumeItem>& volumes);
    const char* SmaaPresetLabel(SmaaPreset preset);
    const char* PostProcessVolumeLabel();
}
