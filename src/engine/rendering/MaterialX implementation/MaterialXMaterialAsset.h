#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>

namespace Neo::MaterialXAsset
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

        if (sanitized.empty())
        {
            sanitized = "Material";
        }

        return sanitized;
    }

    inline MaterialParameters DefaultParameters(std::string_view name = "DefaultPbr")
    {
        MaterialParameters parameters{};
        parameters.name = SanitizeName(name);
        return parameters;
    }

    inline std::string EscapeXmlAttribute(std::string_view value)
    {
        std::string escaped;
        escaped.reserve(value.size());
        for (char ch : value)
        {
            switch (ch)
            {
            case '&':
                escaped += "&amp;";
                break;
            case '"':
                escaped += "&quot;";
                break;
            case '\'':
                escaped += "&apos;";
                break;
            case '<':
                escaped += "&lt;";
                break;
            case '>':
                escaped += "&gt;";
                break;
            default:
                escaped.push_back(ch);
                break;
            }
        }
        return escaped;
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

    inline bool ParseFloat(std::string_view text, float& outValue)
    {
        std::string buffer(text);
        const char* begin = buffer.c_str();
        const char* end = begin + buffer.size();
        auto [ptr, ec] = std::from_chars(begin, end, outValue);
        return ec == std::errc{} && ptr != begin;
    }

    inline std::string_view ExtractAttributeValue(std::string_view text, std::string_view attributeName)
    {
        const std::string token = std::string(attributeName) + "=\"";
        const std::size_t start = text.find(token);
        if (start == std::string_view::npos)
        {
            return {};
        }

        const std::size_t valueStart = start + token.size();
        const std::size_t valueEnd = text.find('"', valueStart);
        if (valueEnd == std::string_view::npos || valueEnd < valueStart)
        {
            return {};
        }

        return text.substr(valueStart, valueEnd - valueStart);
    }

    inline bool ParseVec3(std::string_view text, std::array<float, 3>& outValue)
    {
        std::size_t firstComma = text.find(',');
        if (firstComma == std::string_view::npos)
        {
            return false;
        }
        std::size_t secondComma = text.find(',', firstComma + 1);
        if (secondComma == std::string_view::npos)
        {
            return false;
        }

        const std::string_view first = text.substr(0, firstComma);
        const std::string_view second = text.substr(firstComma + 1, secondComma - firstComma - 1);
        const std::string_view third = text.substr(secondComma + 1);

        return ParseFloat(first, outValue[0])
            && ParseFloat(second, outValue[1])
            && ParseFloat(third, outValue[2]);
    }

    inline bool LoadDocument(const std::filesystem::path& path, MaterialParameters& outParameters, std::string* outError)
    {
        std::ifstream file(path);
        if (!file)
        {
            if (outError != nullptr)
            {
                *outError = "Failed to open MaterialX material: " + path.generic_string();
            }
            return false;
        }

        const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (content.empty())
        {
            if (outError != nullptr)
            {
                *outError = "MaterialX material is empty: " + path.generic_string();
            }
            return false;
        }

        outParameters = DefaultParameters(path.stem().generic_string());
        outParameters.name = SanitizeName(path.stem().generic_string());

        auto parseInput = [&](std::string_view inputName, auto&& setter)
            {
                const std::string needle = "<input name=\"" + std::string(inputName) + "\"";
                const std::size_t position = content.find(needle);
                if (position == std::string::npos)
                {
                    return;
                }
                const std::size_t end = content.find('>', position);
                if (end == std::string::npos)
                {
                    return;
                }
                const std::string_view element(content.data() + position, end - position + 1);
                const std::string_view value = ExtractAttributeValue(element, "value");
                if (!value.empty())
                {
                    setter(value);
                }
            };

        parseInput("base", [&](std::string_view value)
            {
                ParseFloat(value, outParameters.base);
            });
        parseInput("base_color", [&](std::string_view value)
            {
                ParseVec3(value, outParameters.baseColor);
            });
        parseInput("metalness", [&](std::string_view value)
            {
                ParseFloat(value, outParameters.metallic);
            });
        parseInput("specular", [&](std::string_view value)
            {
                ParseFloat(value, outParameters.specular);
            });
        parseInput("specular_IOR", [&](std::string_view value)
            {
                ParseFloat(value, outParameters.specularIor);
            });
        parseInput("specular_roughness", [&](std::string_view value)
            {
                ParseFloat(value, outParameters.roughness);
            });
        parseInput("opacity", [&](std::string_view value)
            {
                std::array<float, 3> opacity{};
                if (ParseVec3(value, opacity))
                {
                    outParameters.opacity = opacity[0];
                }
                else
                {
                    ParseFloat(value, outParameters.opacity);
                }
            });
        parseInput("thin_walled", [&](std::string_view value)
            {
                const std::string lowered(value);
                outParameters.thinWalled = lowered == "true" || lowered == "1";
            });

        if (outError != nullptr)
        {
            outError->clear();
        }
        return true;
    }

    inline std::string BuildDocument(const MaterialParameters& parameters)
    {
        const std::string safeName = SanitizeName(parameters.name);
        const std::string surfaceName = "SR_" + safeName;
        const std::string graphName = "NG_" + safeName;
        const std::string materialName = "M_" + safeName;

        std::ostringstream out;
        out << "<?xml version=\"1.0\"?>\n";
        out << "<materialx version=\"1.39\">\n";
        out << "  <nodegraph name=\"" << EscapeXmlAttribute(graphName) << "\">\n";
        out << "    <standard_surface name=\"" << EscapeXmlAttribute(surfaceName) << "\" type=\"surfaceshader\">\n";
        out << "      <input name=\"base\" type=\"float\" value=\"" << FormatFloat(parameters.base) << "\" />\n";
        out << "      <input name=\"base_color\" type=\"color3\" value=\"" << FormatVec3(parameters.baseColor) << "\" />\n";
        out << "      <input name=\"metalness\" type=\"float\" value=\"" << FormatFloat(parameters.metallic) << "\" />\n";
        out << "      <input name=\"specular\" type=\"float\" value=\"" << FormatFloat(parameters.specular) << "\" />\n";
        out << "      <input name=\"specular_IOR\" type=\"float\" value=\"" << FormatFloat(parameters.specularIor) << "\" />\n";
        out << "      <input name=\"specular_roughness\" type=\"float\" value=\"" << FormatFloat(parameters.roughness) << "\" />\n";
        out << "      <input name=\"opacity\" type=\"color3\" value=\"" << FormatFloat(parameters.opacity) << ", " << FormatFloat(parameters.opacity) << ", " << FormatFloat(parameters.opacity) << "\" />\n";
        out << "      <input name=\"thin_walled\" type=\"boolean\" value=\"" << (parameters.thinWalled ? "true" : "false") << "\" />\n";
        out << "    </standard_surface>\n";
        out << "    <output name=\"out\" type=\"surfaceshader\" nodename=\"" << EscapeXmlAttribute(surfaceName) << "\" />\n";
        out << "  </nodegraph>\n";
        out << "  <surfacematerial name=\"" << EscapeXmlAttribute(materialName) << "\" type=\"material\">\n";
        out << "    <input name=\"surfaceshader\" type=\"surfaceshader\" nodegraph=\"" << EscapeXmlAttribute(graphName) << "\" output=\"out\" />\n";
        out << "  </surfacematerial>\n";
        out << "</materialx>\n";
        return out.str();
    }

    inline std::string BuildShaderSource(const MaterialParameters& parameters)
    {
        const std::string safeName = SanitizeName(parameters.name);
        std::ostringstream out;
        out << "// MaterialX generated material: " << safeName << "\n";
        out << "MaterialSurface EvaluateMaterial(MaterialInput input)\n";
        out << "{\n";
        out << "    MaterialSurface surface;\n";
        out << "    float4 baseColorSample = SampleBaseColorTexture(input.uv);\n";
        out << "    float3 normalSample = SampleNormalTexture(input.uv).xyz * 2.0 - 1.0;\n";
        out << "    float metallicSample = SampleMetallicTexture(input.uv).r;\n";
        out << "    float roughnessSample = SampleRoughnessTexture(input.uv).r;\n";
        out << "    float specularSample = SampleSpecularTexture(input.uv).r;\n";
        out << "    float3x3 tangentBasis = BuildTangentBasis(normalize(input.worldNormal), normalize(input.worldTangent), input.tangentSign);\n";
        out << "    const float3 materialBaseColor = float3(" << FormatVec3(parameters.baseColor) << ");\n";
        out << "    float3 baseColor = baseColorSample.rgb;\n";
        out << "    if (all(baseColor >= 0.999.xxx))\n";
        out << "    {\n";
        out << "        baseColor = materialBaseColor;\n";
        out << "    }\n";
        out << "    else\n";
        out << "    {\n";
        out << "        baseColor *= materialBaseColor;\n";
        out << "    }\n";
        out << "    surface.baseColor = baseColor * " << FormatFloat(parameters.base) << " * " << FormatFloat(parameters.opacity) << ";\n";
        out << "    surface.normal = normalize(mul(normalSample, tangentBasis));\n";
        out << "    surface.metallic = saturate(metallicSample <= 0.001 ? " << FormatFloat(parameters.metallic) << " : metallicSample);\n";
        out << "    surface.roughness = clamp(roughnessSample >= 0.999 ? " << FormatFloat(parameters.roughness) << " : roughnessSample, 0.04, 1.0);\n";
        out << "    surface.specular = saturate(specularSample >= 0.999 ? " << FormatFloat(parameters.specular) << " : specularSample);\n";
        out << "    if (" << (parameters.thinWalled ? "true" : "false") << ")\n";
        out << "    {\n";
        out << "        surface.roughness = min(surface.roughness, 0.999f);\n";
        out << "    }\n";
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
            if (outError != nullptr)
            {
                *outError = "Failed to create material folder: " + path.parent_path().generic_string();
            }
            return false;
        }

        std::ofstream file(path, std::ios::trunc);
        if (!file)
        {
            if (outError != nullptr)
            {
                *outError = "Failed to write MaterialX material: " + path.generic_string();
            }
            return false;
        }

        file << BuildDocument(parameters);
        if (!file && outError != nullptr)
        {
            *outError = "Failed to finalize MaterialX material: " + path.generic_string();
        }
        return static_cast<bool>(file);
    }

    inline bool EnsureDocument(const std::filesystem::path& path, const MaterialParameters& parameters, std::string* outError)
    {
        std::error_code ec;
        if (std::filesystem::exists(path, ec) && !ec)
        {
            return true;
        }
        return WriteDocument(path, parameters, outError);
    }
}
