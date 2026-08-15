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

    enum class PostProcessExposureMode : std::uint8_t
    {
        Auto = 0,
        Manual = 1
    };

    struct PostProcessVolumeState
    {
        bool unbound = false;
        PostProcessExposureMode exposureMode = PostProcessExposureMode::Auto;
        float exposure = 0.0f;          // Fixed EV100 value when exposureMode is Manual
        float autoExposureMinEv = -8.0f;
        float autoExposureMaxEv = 8.0f;
        float autoExposureCompensation = 0.0f;
        float autoExposureSpeedToBright = 1.5f;
        float autoExposureSpeedToDark = 3.0f;
        float temperature = 6500.0f;    // White balance Kelvin (6500K = D65 daylight neutral)
        float tint = 0.0f;              // Green-Magenta tint (-100.0 to +100.0)
        float contrast = 1.0f;          // HDR Log Contrast (0.0 to 2.0)
        float saturation = 1.0f;        // HDR Saturation (0.0 to 2.0)
        float shadows = 1.0f;           // Shadow lift/gain (0.0 to 2.0)
        float highlight = 1.0f;         // Highlight gain (0.0 to 2.0)
        float brightness = 1.0f;        // Global post gain (0.0 to 2.0)
        float gamma = 1.0f;             // Midtone exponent around 0.18 scene gray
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
        float reserved1[4]{};           // x: exposure mode, y: auto min EV, z: auto max EV, w: compensation
        float reserved2[4]{};           // x: adapt-to-bright speed, y: adapt-to-dark speed
    };

    struct PostProcessVolumeItem
    {
        PostProcessVolumeState volume;
        std::array<float, 3> position{};
        std::array<float, 3> scale{ 1.0f, 1.0f, 1.0f };
    };

    inline constexpr PostProcessExposureMode kDefaultPostProcessExposureMode = PostProcessExposureMode::Auto;
    inline constexpr float kDefaultPostProcessExposure = 0.0f;
    inline constexpr float kDefaultPostProcessAutoExposureMinEv = -8.0f;
    inline constexpr float kDefaultPostProcessAutoExposureMaxEv = 8.0f;
    inline constexpr float kDefaultPostProcessAutoExposureCompensation = 0.0f;
    inline constexpr float kDefaultPostProcessAutoExposureSpeedToBright = 1.5f;
    inline constexpr float kDefaultPostProcessAutoExposureSpeedToDark = 3.0f;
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
    // Returns a row-major 3x3 Bradford chromatic-adaptation matrix padded to
    // three float4 rows for direct root-constant upload. The selected
    // illuminant is adapted into the renderer's linear Rec.709 D65 working
    // white; 6500 K / zero tint is exactly identity.
    std::array<float, 12> CalculateWhiteBalanceMatrix(float temperatureKelvin, float tint);
    PostProcessVolumeState EvaluatePostProcessSettings(
        const std::array<float, 3>& cameraPosition,
        const std::vector<PostProcessVolumeItem>& volumes,
        bool* hasActiveVolume = nullptr);
    const char* SmaaPresetLabel(SmaaPreset preset);
    const char* PostProcessExposureModeLabel(PostProcessExposureMode mode);
    const char* PostProcessVolumeLabel();
}
