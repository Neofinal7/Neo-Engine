#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <MaterialXCore/Material.h>
#include <MaterialXFormat/XmlIo.h>
#include <sstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mx = MaterialX;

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

    inline std::string_view Trim(std::string_view value)
    {
        std::size_t begin = 0;
        while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin])) != 0)
        {
            ++begin;
        }

        std::size_t end = value.size();
        while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0)
        {
            --end;
        }

        return value.substr(begin, end - begin);
    }

    inline bool ParseFloat(std::string_view text, float& outValue)
    {
        text = Trim(text);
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

    inline bool ParseBool(std::string_view text, bool& outValue)
    {
        text = Trim(text);
        std::string lowered(text);
        std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });

        if (lowered == "true" || lowered == "1")
        {
            outValue = true;
            return true;
        }
        if (lowered == "false" || lowered == "0")
        {
            outValue = false;
            return true;
        }
        return false;
    }

    inline bool ParseColor3(std::string_view text, std::array<float, 3>& outValue)
    {
        std::array<float, 3> parsed{};
        if (!ParseVec3(text, parsed))
        {
            return false;
        }

        const float maxComponent = std::max({ std::fabs(parsed[0]), std::fabs(parsed[1]), std::fabs(parsed[2]) });
        if (maxComponent > 1.0f && maxComponent <= 255.0f)
        {
            parsed[0] /= 255.0f;
            parsed[1] /= 255.0f;
            parsed[2] /= 255.0f;
        }

        outValue = parsed;
        return true;
    }

    inline std::optional<float> EvaluateFloatInput(const mx::InputPtr& input, int depth);
    inline std::optional<std::array<float, 3>> EvaluateColor3Input(const mx::InputPtr& input, int depth);
    inline std::optional<bool> EvaluateBoolInput(const mx::InputPtr& input, int depth);
    inline std::optional<std::string> EvaluateFilenameInput(const mx::InputPtr& input, int depth);

    inline std::optional<float> EvaluateFloatNode(const mx::NodePtr& node, int depth)
    {
        if (!node || depth > 32)
        {
            return std::nullopt;
        }

        const std::string category = node->getCategory();
        if (category == "constant")
        {
            return EvaluateFloatInput(node->getInput("value"), depth + 1);
        }
        if (category == "clamp")
        {
            const std::optional<float> value = EvaluateFloatInput(node->getInput("in"), depth + 1);
            const std::optional<float> low = EvaluateFloatInput(node->getInput("low"), depth + 1);
            const std::optional<float> high = EvaluateFloatInput(node->getInput("high"), depth + 1);
            if (value && low && high)
            {
                return std::clamp(*value, *low, *high);
            }
            return std::nullopt;
        }
        if (category == "add")
        {
            const std::optional<float> in1 = EvaluateFloatInput(node->getInput("in1"), depth + 1);
            const std::optional<float> in2 = EvaluateFloatInput(node->getInput("in2"), depth + 1);
            if (in1 && in2)
            {
                return *in1 + *in2;
            }
            return std::nullopt;
        }
        if (category == "multiply")
        {
            const std::optional<float> in1 = EvaluateFloatInput(node->getInput("in1"), depth + 1);
            const std::optional<float> in2 = EvaluateFloatInput(node->getInput("in2"), depth + 1);
            if (in1 && in2)
            {
                return *in1 * *in2;
            }
            return std::nullopt;
        }
        if (category == "mix")
        {
            const std::optional<float> fg = EvaluateFloatInput(node->getInput("fg"), depth + 1);
            const std::optional<float> bg = EvaluateFloatInput(node->getInput("bg"), depth + 1);
            const std::optional<float> mix = EvaluateFloatInput(node->getInput("mix"), depth + 1);
            if (fg && bg && mix)
            {
                return (*bg) + ((*fg) - (*bg)) * std::clamp(*mix, 0.0f, 1.0f);
            }
            return std::nullopt;
        }
        if (const mx::InputPtr valueInput = node->getInput("value"))
        {
            const std::optional<float> value = EvaluateFloatInput(valueInput, depth + 1);
            if (value)
            {
                return value;
            }
        }
        return std::nullopt;
    }

    inline std::optional<std::array<float, 3>> EvaluateColor3Node(const mx::NodePtr& node, int depth)
    {
        if (!node || depth > 32)
        {
            return std::nullopt;
        }

        const std::string category = node->getCategory();
        if (category == "constant")
        {
            return EvaluateColor3Input(node->getInput("value"), depth + 1);
        }
        if (category == "clamp")
        {
            const std::optional<std::array<float, 3>> value = EvaluateColor3Input(node->getInput("in"), depth + 1);
            const std::optional<std::array<float, 3>> low = EvaluateColor3Input(node->getInput("low"), depth + 1);
            const std::optional<std::array<float, 3>> high = EvaluateColor3Input(node->getInput("high"), depth + 1);
            if (value && low && high)
            {
                std::array<float, 3> result{};
                for (std::size_t i = 0; i < 3; ++i)
                {
                    result[i] = std::clamp((*value)[i], (*low)[i], (*high)[i]);
                }
                return result;
            }
            return std::nullopt;
        }
        if (category == "add")
        {
            const std::optional<std::array<float, 3>> in1 = EvaluateColor3Input(node->getInput("in1"), depth + 1);
            const std::optional<std::array<float, 3>> in2 = EvaluateColor3Input(node->getInput("in2"), depth + 1);
            if (in1 && in2)
            {
                return std::array<float, 3>{ (*in1)[0] + (*in2)[0], (*in1)[1] + (*in2)[1], (*in1)[2] + (*in2)[2] };
            }
            return std::nullopt;
        }
        if (category == "multiply")
        {
            const std::optional<std::array<float, 3>> in1 = EvaluateColor3Input(node->getInput("in1"), depth + 1);
            const std::optional<std::array<float, 3>> in2 = EvaluateColor3Input(node->getInput("in2"), depth + 1);
            if (in1 && in2)
            {
                return std::array<float, 3>{ (*in1)[0] * (*in2)[0], (*in1)[1] * (*in2)[1], (*in1)[2] * (*in2)[2] };
            }
            return std::nullopt;
        }
        if (category == "mix")
        {
            const std::optional<std::array<float, 3>> fg = EvaluateColor3Input(node->getInput("fg"), depth + 1);
            const std::optional<std::array<float, 3>> bg = EvaluateColor3Input(node->getInput("bg"), depth + 1);
            const std::optional<float> mix = EvaluateFloatInput(node->getInput("mix"), depth + 1);
            if (fg && bg && mix)
            {
                const float t = std::clamp(*mix, 0.0f, 1.0f);
                return std::array<float, 3>{
                    (*bg)[0] + ((*fg)[0] - (*bg)[0]) * t,
                    (*bg)[1] + ((*fg)[1] - (*bg)[1]) * t,
                    (*bg)[2] + ((*fg)[2] - (*bg)[2]) * t
                };
            }
            return std::nullopt;
        }
        if (const mx::InputPtr valueInput = node->getInput("value"))
        {
            const std::optional<std::array<float, 3>> value = EvaluateColor3Input(valueInput, depth + 1);
            if (value)
            {
                return value;
            }
        }
        return std::nullopt;
    }

    inline std::optional<bool> EvaluateBoolNode(const mx::NodePtr& node, int depth)
    {
        if (!node || depth > 32)
        {
            return std::nullopt;
        }

        if (node->getCategory() == "constant")
        {
            return EvaluateBoolInput(node->getInput("value"), depth + 1);
        }

        if (const mx::InputPtr valueInput = node->getInput("value"))
        {
            const std::optional<bool> value = EvaluateBoolInput(valueInput, depth + 1);
            if (value)
            {
                return value;
            }
        }
        return std::nullopt;
    }

    inline std::optional<float> EvaluateFloatInput(const mx::InputPtr& input, int depth)
    {
        if (!input || depth > 32)
        {
            return std::nullopt;
        }

        if (const mx::NodePtr upstream = input->getConnectedNode())
        {
            if (const std::optional<float> resolved = EvaluateFloatNode(upstream, depth + 1))
            {
                return resolved;
            }

            if (const std::optional<std::array<float, 3>> resolvedColor = EvaluateColor3Node(upstream, depth + 1))
            {
                return (*resolvedColor)[0];
            }
        }

        float value = 0.0f;
        if (ParseFloat(input->getValueString(), value))
        {
            return value;
        }
        return std::nullopt;
    }

    inline std::optional<std::array<float, 3>> EvaluateColor3Input(const mx::InputPtr& input, int depth)
    {
        if (!input || depth > 32)
        {
            return std::nullopt;
        }

        if (const mx::NodePtr upstream = input->getConnectedNode())
        {
            if (const std::optional<std::array<float, 3>> resolved = EvaluateColor3Node(upstream, depth + 1))
            {
                return resolved;
            }

            if (const std::optional<float> resolvedFloat = EvaluateFloatNode(upstream, depth + 1))
            {
                return std::array<float, 3>{ *resolvedFloat, *resolvedFloat, *resolvedFloat };
            }
        }

        std::array<float, 3> value{};
        if (ParseColor3(input->getValueString(), value))
        {
            return value;
        }

        float scalar = 0.0f;
        if (ParseFloat(input->getValueString(), scalar))
        {
            return std::array<float, 3>{ scalar, scalar, scalar };
        }
        return std::nullopt;
    }

    inline std::optional<bool> EvaluateBoolInput(const mx::InputPtr& input, int depth)
    {
        if (!input || depth > 32)
        {
            return std::nullopt;
        }

        if (const mx::NodePtr upstream = input->getConnectedNode())
        {
            if (const std::optional<bool> resolved = EvaluateBoolNode(upstream, depth + 1))
            {
                return resolved;
            }
        }

        bool value = false;
        if (ParseBool(input->getValueString(), value))
        {
            return value;
        }
        return std::nullopt;
    }

    inline bool IsImageLikeCategory(std::string_view category)
    {
        return category == "image"
            || category == "tiledimage";
    }

    inline std::optional<std::string> EvaluateFilenameOutput(const mx::OutputPtr& output, int depth);

    inline std::optional<std::string> EvaluateFilenameNode(const mx::NodePtr& node, int depth)
    {
        if (!node || depth > 32)
        {
            return std::nullopt;
        }

        const std::string category = node->getCategory();
        if (IsImageLikeCategory(category))
        {
            if (const mx::InputPtr fileInput = node->getInput("file"))
            {
                std::string file(Trim(fileInput->getResolvedValueString()));
                if (file.empty())
                {
                    file = std::string(Trim(fileInput->getValueString()));
                }

                if (!file.empty())
                {
                    return file;
                }
            }
        }

        for (const mx::InputPtr& input : node->getActiveInputs())
        {
            if (const std::optional<std::string> resolved = EvaluateFilenameInput(input, depth + 1))
            {
                return resolved;
            }
        }

        return std::nullopt;
    }

    inline std::optional<std::string> EvaluateFilenameOutput(const mx::OutputPtr& output, int depth)
    {
        if (!output || depth > 32)
        {
            return std::nullopt;
        }

        if (const mx::NodePtr connectedNode = output->getConnectedNode())
        {
            if (const std::optional<std::string> resolved = EvaluateFilenameNode(connectedNode, depth + 1))
            {
                return resolved;
            }
        }

        if (const mx::OutputPtr connectedOutput = output->getConnectedOutput())
        {
            if (connectedOutput != output)
            {
                if (const std::optional<std::string> resolved = EvaluateFilenameOutput(connectedOutput, depth + 1))
                {
                    return resolved;
                }
            }
        }

        return std::nullopt;
    }

    inline std::optional<std::string> EvaluateFilenameInput(const mx::InputPtr& input, int depth)
    {
        if (!input || depth > 32)
        {
            return std::nullopt;
        }

        if (const mx::NodePtr connectedNode = input->getConnectedNode())
        {
            if (const std::optional<std::string> resolved = EvaluateFilenameNode(connectedNode, depth + 1))
            {
                return resolved;
            }
        }

        if (const mx::OutputPtr connectedOutput = input->getConnectedOutput())
        {
            if (const std::optional<std::string> resolved = EvaluateFilenameOutput(connectedOutput, depth + 1))
            {
                return resolved;
            }
        }

        return std::nullopt;
    }

    inline std::optional<std::string> ResolveTexturePathFromShaderInput(const mx::NodePtr& shaderNode, std::string_view inputName)
    {
        if (!shaderNode)
        {
            return std::nullopt;
        }

        if (const mx::InputPtr input = shaderNode->getInput(std::string(inputName)))
        {
            return EvaluateFilenameInput(input, 0);
        }

        return std::nullopt;
    }

    inline std::optional<std::string> ResolveTexturePath(const std::filesystem::path& path, std::string_view shaderInputName)
    {
        try
        {
            mx::DocumentPtr doc = mx::createDocument();
            mx::FileSearchPath searchPath;
            if (path.has_parent_path())
            {
                searchPath.append(mx::FilePath(path.parent_path().generic_string()));
            }

            mx::XmlReadOptions readOptions;
            mx::readFromXmlFile(doc, mx::FilePath(path.generic_string()), searchPath, &readOptions);
            const std::vector<mx::NodePtr> materialNodes = doc->getMaterialNodes();
            for (const mx::NodePtr& materialNode : materialNodes)
            {
                const std::vector<mx::NodePtr> shaderNodes = mx::getShaderNodes(materialNode);
                for (const mx::NodePtr& shaderNode : shaderNodes)
                {
                    if (!shaderNode || shaderNode->getType() != "surfaceshader")
                    {
                        continue;
                    }

                    if (const std::optional<std::string> texturePath = ResolveTexturePathFromShaderInput(shaderNode, shaderInputName))
                    {
                        return texturePath;
                    }
                }
            }

            const std::vector<mx::NodePtr> shaderNodes = doc->getNodes("surfaceshader");
            for (const mx::NodePtr& shaderNode : shaderNodes)
            {
                if (!shaderNode)
                {
                    continue;
                }

                if (const std::optional<std::string> texturePath = ResolveTexturePathFromShaderInput(shaderNode, shaderInputName))
                {
                    return texturePath;
                }
            }
        }
        catch (const std::exception&)
        {
        }

        return std::nullopt;
    }

    inline bool PopulateParametersFromDocument(const mx::DocumentPtr& doc, const std::filesystem::path& path, MaterialParameters& outParameters)
    {
        if (!doc)
        {
            return false;
        }

        outParameters = DefaultParameters(path.stem().generic_string());
        outParameters.name = SanitizeName(path.stem().generic_string());

        const std::vector<mx::NodePtr> materialNodes = doc->getMaterialNodes();
        for (const mx::NodePtr& materialNode : materialNodes)
        {
            const std::vector<mx::NodePtr> shaderNodes = mx::getShaderNodes(materialNode);
            for (const mx::NodePtr& shaderNode : shaderNodes)
            {
                if (!shaderNode || shaderNode->getType() != "surfaceshader")
                {
                    continue;
                }

                if (const std::optional<float> base = EvaluateFloatInput(shaderNode->getInput("base"), 0))
                {
                    outParameters.base = *base;
                }
                if (const std::optional<std::array<float, 3>> baseColor = EvaluateColor3Input(shaderNode->getInput("base_color"), 0))
                {
                    outParameters.baseColor = *baseColor;
                }
                if (const std::optional<float> metallic = EvaluateFloatInput(shaderNode->getInput("metalness"), 0))
                {
                    outParameters.metallic = *metallic;
                }
                if (const std::optional<float> roughness = EvaluateFloatInput(shaderNode->getInput("specular_roughness"), 0))
                {
                    outParameters.roughness = *roughness;
                }
                if (const std::optional<float> specular = EvaluateFloatInput(shaderNode->getInput("specular"), 0))
                {
                    outParameters.specular = *specular;
                }
                if (const std::optional<float> specularIor = EvaluateFloatInput(shaderNode->getInput("specular_IOR"), 0))
                {
                    outParameters.specularIor = *specularIor;
                }
                if (const std::optional<bool> thinWalled = EvaluateBoolInput(shaderNode->getInput("thin_walled"), 0))
                {
                    outParameters.thinWalled = *thinWalled;
                }
                if (const std::optional<std::array<float, 3>> opacity = EvaluateColor3Input(shaderNode->getInput("opacity"), 0))
                {
                    outParameters.opacity = (*opacity)[0];
                }
                else if (const std::optional<float> opacityScalar = EvaluateFloatInput(shaderNode->getInput("opacity"), 0))
                {
                    outParameters.opacity = *opacityScalar;
                }

                return true;
            }
        }

        // Fallback for documents with a direct standard_surface node at the root.
        const std::vector<mx::NodePtr> shaderNodes = doc->getNodes("surfaceshader");
        for (const mx::NodePtr& shaderNode : shaderNodes)
        {
            if (!shaderNode)
            {
                continue;
            }

            if (const std::optional<float> base = EvaluateFloatInput(shaderNode->getInput("base"), 0))
            {
                outParameters.base = *base;
            }
            if (const std::optional<std::array<float, 3>> baseColor = EvaluateColor3Input(shaderNode->getInput("base_color"), 0))
            {
                outParameters.baseColor = *baseColor;
            }
            if (const std::optional<float> metallic = EvaluateFloatInput(shaderNode->getInput("metalness"), 0))
            {
                outParameters.metallic = *metallic;
            }
            if (const std::optional<float> roughness = EvaluateFloatInput(shaderNode->getInput("specular_roughness"), 0))
            {
                outParameters.roughness = *roughness;
            }
            if (const std::optional<float> specular = EvaluateFloatInput(shaderNode->getInput("specular"), 0))
            {
                outParameters.specular = *specular;
            }
            if (const std::optional<float> specularIor = EvaluateFloatInput(shaderNode->getInput("specular_IOR"), 0))
            {
                outParameters.specularIor = *specularIor;
            }
            if (const std::optional<bool> thinWalled = EvaluateBoolInput(shaderNode->getInput("thin_walled"), 0))
            {
                outParameters.thinWalled = *thinWalled;
            }
            if (const std::optional<std::array<float, 3>> opacity = EvaluateColor3Input(shaderNode->getInput("opacity"), 0))
            {
                outParameters.opacity = (*opacity)[0];
            }
            else if (const std::optional<float> opacityScalar = EvaluateFloatInput(shaderNode->getInput("opacity"), 0))
            {
                outParameters.opacity = *opacityScalar;
            }
            return true;
        }

        return false;
    }

    inline bool LoadDocument(const std::filesystem::path& path, MaterialParameters& outParameters, std::string* outError)
    {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec)
        {
            if (outError != nullptr)
            {
                *outError = "Failed to open MaterialX material: " + path.generic_string();
            }
            return false;
        }

        try
        {
            mx::DocumentPtr doc = mx::createDocument();
            mx::FileSearchPath searchPath;
            if (path.has_parent_path())
            {
                searchPath.append(mx::FilePath(path.parent_path().generic_string()));
            }

            mx::XmlReadOptions readOptions;
            mx::readFromXmlFile(doc, mx::FilePath(path.generic_string()), searchPath, &readOptions);
            if (PopulateParametersFromDocument(doc, path, outParameters))
            {
                if (outError != nullptr)
                {
                    outError->clear();
                }
                return true;
            }
        }
        catch (const std::exception&)
        {
            // Fall back to the legacy text parser below.
        }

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
                ParseBool(value, outParameters.thinWalled);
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
