#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace Neo::Engine::Internal
{
    std::string BuildMaterialPixelShaderSourceText(std::string_view userShaderSource, std::uint32_t bindlessTextureDescriptorCount);
}
