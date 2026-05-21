#include "SmaaShaderConfig.h"

#include <algorithm>
#include <cstdio>

namespace Neo::Engine::Internal
{
    std::string BuildSmaaVariantKey(const ProjectSettingsState& settings)
    {
        if (settings.smaaPreset != SmaaPreset::Custom)
        {
            return std::string("preset:") + SmaaPresetLabel(settings.smaaPreset);
        }

        char buffer[256];
        std::snprintf(
            buffer,
            sizeof(buffer),
            "custom:%.6f,%d,%d,%d",
            settings.smaaThreshold,
            settings.smaaMaxSearchSteps,
            settings.smaaMaxSearchStepsDiag,
            settings.smaaCornerRounding);
        return buffer;
    }

    std::string BuildSmaaDefineBlock(ProjectSettingsState settings)
    {
        ClampSmaaSettings(settings);

        std::string defines;
        defines.reserve(192);
        switch (settings.smaaPreset)
        {
        case SmaaPreset::Low:
            defines += "#define SMAA_PRESET_LOW\n";
            break;
        case SmaaPreset::Medium:
            defines += "#define SMAA_PRESET_MEDIUM\n";
            break;
        case SmaaPreset::High:
            defines += "#define SMAA_PRESET_HIGH\n";
            break;
        case SmaaPreset::Ultra:
            defines += "#define SMAA_PRESET_ULTRA\n";
            break;
        case SmaaPreset::Custom:
        default:
        {
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "#define SMAA_THRESHOLD %.6f\n", settings.smaaThreshold);
            defines += buffer;
            std::snprintf(buffer, sizeof(buffer), "#define SMAA_MAX_SEARCH_STEPS %d\n", std::max(1, settings.smaaMaxSearchSteps));
            defines += buffer;
            if (settings.smaaMaxSearchStepsDiag > 0)
            {
                std::snprintf(buffer, sizeof(buffer), "#define SMAA_MAX_SEARCH_STEPS_DIAG %d\n", settings.smaaMaxSearchStepsDiag);
            }
            else
            {
                std::snprintf(buffer, sizeof(buffer), "%s", "#define SMAA_DISABLE_DIAG_DETECTION\n");
            }
            defines += buffer;
            if (settings.smaaCornerRounding > 0)
            {
                std::snprintf(buffer, sizeof(buffer), "#define SMAA_CORNER_ROUNDING %d\n", settings.smaaCornerRounding);
            }
            else
            {
                std::snprintf(buffer, sizeof(buffer), "%s", "#define SMAA_DISABLE_CORNER_DETECTION\n");
            }
            defines += buffer;
            break;
        }
        }

        return defines;
    }
}
