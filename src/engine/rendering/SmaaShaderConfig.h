#pragma once

#include <string>

#include "../common/ProjectSettings.h"

namespace Neo::Engine::Internal
{
    std::string BuildSmaaVariantKey(const ProjectSettingsState& settings);
    std::string BuildSmaaDefineBlock(ProjectSettingsState settings);
}
