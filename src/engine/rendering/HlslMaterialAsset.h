#pragma once

#include "neo/core/Log.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace Neo::HlslMaterialAsset
{
    struct MaterialParameters
    {
        std::string name{};
        std::array<float, 3> baseColor{ 0.8f, 0.8f, 0.8f };
        float base = 1.0f;
        float metallic = 0.0f;
        float roughness = 0.5f;
        float specular = 0.5f;
        float specularIor = 1.5f;
        float opacity = 1.0f;
        bool thinWalled = false;
    };

    inline std::string SanitizeName(std::string_view name)
    {
        std::string sanitized(name);
        for (char& ch : sanitized)
        {
            if (!(std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_' || ch == '-'))
            {
                ch = '_';
            }
        }
        return sanitized.empty() ? "Material" : sanitized;
    }

    inline MaterialParameters DefaultParameters(std::string_view name = "DefaultPbr")
    {
        MaterialParameters parameters{};
        parameters.name = SanitizeName(name);
        return parameters;
    }

    inline std::string FormatFloat(float value)
    {
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "%.6g", static_cast<double>(value));
        return buffer;
    }

    inline std::string FormatVec3(const std::array<float, 3>& value)
    {
        return FormatFloat(value[0]) + ", " + FormatFloat(value[1]) + ", " + FormatFloat(value[2]);
    }

    inline std::string BuildShaderSource(const MaterialParameters& parameters)
    {
        const std::string safeName = SanitizeName(parameters.name);
        std::ostringstream out;
        out << "// HLSL material: " << safeName << "\n";
        out << "MaterialSurface EvaluateMaterial(MaterialInput input)\n";
        out << "{\n";
        out << "    MaterialSurface surface = DefaultMaterialSurface(input);\n";
        out << "    const float3 materialBaseColor = float3(" << FormatVec3(parameters.baseColor) << ");\n";
        out << "    surface.baseColor *= materialBaseColor * " << FormatFloat(parameters.base) << " * " << FormatFloat(parameters.opacity) << ";\n";
        out << "    surface.metallic = saturate(surface.metallic <= 0.001 ? " << FormatFloat(parameters.metallic) << " : surface.metallic);\n";
        out << "    surface.roughness = clamp(surface.roughness >= 0.999 ? " << FormatFloat(parameters.roughness) << " : surface.roughness, 0.04, 1.0);\n";
        out << "    surface.specular = saturate(surface.specular >= 0.999 ? " << FormatFloat(parameters.specular) << " : surface.specular);\n";
        out << "    return surface;\n";
        out << "}\n";
        return out.str();
    }

    inline bool WriteDocument(const std::filesystem::path& path, const MaterialParameters& parameters, std::string* outError)
    {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec)
        {
            NEO_LOG_ERRORF("Shader", "Failed to create material folder: %s.", path.parent_path().generic_string().c_str());
            if (outError != nullptr)
            {
                *outError = "Failed to create material folder: " + path.parent_path().generic_string();
            }
            return false;
        }

        std::ofstream file(path, std::ios::trunc);
        if (!file)
        {
            NEO_LOG_ERRORF("Shader", "Failed to open HLSL material for writing: %s.", path.generic_string().c_str());
            if (outError != nullptr)
            {
                *outError = "Failed to write HLSL material: " + path.generic_string();
            }
            return false;
        }

        file << BuildShaderSource(parameters);
        if (!file)
        {
            NEO_LOG_ERRORF("Shader", "Failed while writing HLSL material: %s.", path.generic_string().c_str());
            if (outError != nullptr)
            {
                *outError = "Failed while writing HLSL material: " + path.generic_string();
            }
            return false;
        }

        NEO_LOG_INFOF("Shader", "Wrote HLSL material source: %s.", path.generic_string().c_str());
        return true;
    }

    inline bool EnsureDocument(const std::filesystem::path& path, const MaterialParameters& parameters, std::string* outError)
    {
        std::error_code ec;
        if (std::filesystem::exists(path, ec) && !ec)
        {
            if (std::filesystem::is_regular_file(path, ec) && !ec)
            {
                NEO_LOG_DEBUGF("Shader", "HLSL material already exists: %s.", path.generic_string().c_str());
                return true;
            }

            NEO_LOG_ERRORF("Shader", "Material path is not a regular file: %s.", path.generic_string().c_str());
            if (outError != nullptr)
            {
                *outError = "Material path is not a regular file: " + path.generic_string();
            }
            return false;
        }
        return WriteDocument(path, parameters, outError);
    }

    inline bool LoadDocument(const std::filesystem::path& path, MaterialParameters& outParameters, std::string* outError)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            NEO_LOG_ERRORF("Shader", "Failed to open HLSL material: %s.", path.generic_string().c_str());
            if (outError != nullptr)
            {
                *outError = "Failed to open HLSL material: " + path.generic_string();
            }
            return false;
        }

        outParameters = DefaultParameters(path.stem().generic_string());
        NEO_LOG_DEBUGF("Shader", "Loaded HLSL material document: %s.", path.generic_string().c_str());
        return true;
    }

    inline std::optional<std::string> ResolveTexturePath(const std::filesystem::path&, std::string_view)
    {
        return std::nullopt;
    }
}
