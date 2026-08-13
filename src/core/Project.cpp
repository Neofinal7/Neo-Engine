#include "neo/core/Project.h"
#include "neo/core/Log.h"

#include <algorithm>
#include <cstdint>
#include <cctype>
#include <functional>
#include <iomanip>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>
#include <utility>

namespace Neo::Core
{
    namespace
    {
        constexpr std::uintmax_t kMaximumProjectManifestBytes = 4ull * 1024ull * 1024ull;

        std::filesystem::path MakeDefaultManifestPath(const std::filesystem::path& rootPath, const std::string& projectName)
        {
            if (projectName.empty())
            {
                return rootPath / "NeoEngine.project";
            }

            return rootPath / (projectName + ".project");
        }

        bool IsProjectManifestPath(const std::filesystem::path& path)
        {
            std::string extension = path.extension().generic_string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
            return extension == ".project" || extension == ".neo-project";
        }

        std::map<std::string, std::string> ReadKeyValueFile(const std::filesystem::path& filePath)
        {
            std::ifstream file(filePath);
            std::map<std::string, std::string> values;
            if (!file)
            {
                return values;
            }

            std::string line;
            while (std::getline(file, line))
            {
                if (line.size() > kMaximumProjectManifestBytes)
                {
                    continue;
                }

                const std::size_t equals = line.find('=');
                if (equals == std::string::npos)
                {
                    continue;
                }

                std::string key = line.substr(0, equals);
                std::string value = line.substr(equals + 1);
                values.emplace(std::move(key), std::move(value));
            }

            return values;
        }

        bool WriteTextFile(const std::filesystem::path& filePath, const std::string& text, std::string* errorMessage)
        {
            std::ofstream file(filePath, std::ios::trunc);
            if (!file)
            {
                NEO_LOG_ERRORF("Project", "Failed to open file for writing: %s.", filePath.generic_string().c_str());
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Failed to open file for writing: " + filePath.generic_string();
                }
                return false;
            }

            file << text;
            if (!file)
            {
                NEO_LOG_ERRORF("Project", "Failed to write file: %s.", filePath.generic_string().c_str());
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Failed to write file: " + filePath.generic_string();
                }
                return false;
            }

            return true;
        }

        bool WriteTextFileIfMissing(const std::filesystem::path& filePath, const std::string& text, std::string* errorMessage)
        {
            std::error_code ec;
            const bool exists = std::filesystem::exists(filePath, ec);
            if (ec)
            {
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Failed to inspect project file: " + filePath.generic_string();
                }
                return false;
            }

            if (exists)
            {
                if (!std::filesystem::is_regular_file(filePath, ec) || ec)
                {
                    if (errorMessage != nullptr)
                    {
                        *errorMessage = "Project scaffold path is not a regular file: " + filePath.generic_string();
                    }
                    return false;
                }
                return true;
            }

            return WriteTextFile(filePath, text, errorMessage);
        }

        std::string EscapeXml(std::string_view value)
        {
            std::string escaped;
            escaped.reserve(value.size());
            for (const char ch : value)
            {
                switch (ch)
                {
                case '&':
                    escaped += "&amp;";
                    break;
                case '<':
                    escaped += "&lt;";
                    break;
                case '>':
                    escaped += "&gt;";
                    break;
                case '"':
                    escaped += "&quot;";
                    break;
                case '\'':
                    escaped += "&apos;";
                    break;
                default:
                    escaped.push_back(ch);
                    break;
                }
            }
            return escaped;
        }

        std::string MakeDeterministicGuid(std::string_view seed)
        {
            const std::uint64_t hashA = std::hash<std::string_view>{}(seed);
            const std::uint64_t hashB = std::hash<std::string_view>{}(std::string(seed) + "#neo");
            const std::uint32_t part0 = static_cast<std::uint32_t>(hashA >> 32);
            const std::uint32_t part1 = static_cast<std::uint32_t>(hashA & 0xFFFFFFFFull);
            const std::uint32_t part2 = static_cast<std::uint32_t>(hashB >> 32);
            const std::uint32_t part3 = static_cast<std::uint32_t>(hashB & 0xFFFFFFFFull);

            std::ostringstream stream;
            stream << '{'
                << std::hex << std::nouppercase << std::setfill('0')
                << std::setw(8) << part0 << '-'
                << std::setw(4) << static_cast<std::uint16_t>(part1 >> 16) << '-'
                << std::setw(4) << static_cast<std::uint16_t>(0x4000u | (part1 & 0x0FFFu)) << '-'
                << std::setw(4) << static_cast<std::uint16_t>(0x8000u | (part2 >> 16)) << '-'
                << std::setw(4) << static_cast<std::uint16_t>(part2 & 0xFFFFu)
                << std::setw(8) << part3
                << '}';
            return stream.str();
        }

        std::string MakeIdentifier(std::string_view text)
        {
            std::string result;
            result.reserve(text.size() + 8);
            for (char ch : text)
            {
                if (std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_')
                {
                    result.push_back(ch);
                }
                else
                {
                    result.push_back('_');
                }
            }

            if (result.empty())
            {
                result = "Project";
            }
            else if (std::isdigit(static_cast<unsigned char>(result.front())) != 0)
            {
                result.insert(result.begin(), '_');
            }

            return result;
        }

        std::string ProjectSourceTemplate(const ProjectInfo& info)
        {
            const std::string namespaceName = MakeIdentifier(info.name + "Project");
            std::ostringstream stream;
            stream << "// Project source stub for " << info.name << ".\n";
            stream << "// Add gameplay and utility classes here.\n\n";
            stream << "namespace " << namespaceName << "\n";
            stream << "{\n";
            stream << "    int BuildAnchor()\n";
            stream << "    {\n";
            stream << "        return 1;\n";
            stream << "    }\n";
            stream << "}\n";
            return stream.str();
        }

        std::string ProjectVcxprojTemplate(const ProjectInfo& info)
        {
            const std::string projectGuid = MakeDeterministicGuid(info.name + ".vcxproj");
            std::ostringstream stream;
            stream << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
            stream << "<Project DefaultTargets=\"Build\" ToolsVersion=\"18.0\" xmlns=\"http://schemas.microsoft.com/developer/msbuild/2003\">\n";
            stream << "  <PropertyGroup>\n";
            stream << "    <PreferredToolArchitecture>x64</PreferredToolArchitecture>\n";
            stream << "  </PropertyGroup>\n";
            stream << "  <ItemGroup Label=\"ProjectConfigurations\">\n";
            stream << "    <ProjectConfiguration Include=\"Debug|x64\"><Configuration>Debug</Configuration><Platform>x64</Platform></ProjectConfiguration>\n";
            stream << "    <ProjectConfiguration Include=\"Release|x64\"><Configuration>Release</Configuration><Platform>x64</Platform></ProjectConfiguration>\n";
            stream << "    <ProjectConfiguration Include=\"MinSizeRel|x64\"><Configuration>MinSizeRel</Configuration><Platform>x64</Platform></ProjectConfiguration>\n";
            stream << "    <ProjectConfiguration Include=\"RelWithDebInfo|x64\"><Configuration>RelWithDebInfo</Configuration><Platform>x64</Platform></ProjectConfiguration>\n";
            stream << "  </ItemGroup>\n";
            stream << "  <PropertyGroup Label=\"Globals\">\n";
            stream << "    <ProjectGuid>" << projectGuid << "</ProjectGuid>\n";
            stream << "    <Keyword>Win32Proj</Keyword>\n";
            stream << "    <WindowsTargetPlatformVersion>10.0.26100.0</WindowsTargetPlatformVersion>\n";
            stream << "    <Platform>x64</Platform>\n";
            stream << "    <ProjectName>" << EscapeXml(info.name) << "</ProjectName>\n";
            stream << "    <VCProjectUpgraderObjectName>NoUpgrade</VCProjectUpgraderObjectName>\n";
            stream << "  </PropertyGroup>\n";
            stream << "  <Import Project=\"$(VCTargetsPath)\\Microsoft.Cpp.Default.props\" />\n";
            stream << "  <PropertyGroup Condition=\"'$(Configuration)|$(Platform)'=='Debug|x64'\" Label=\"Configuration\">\n";
            stream << "    <ConfigurationType>StaticLibrary</ConfigurationType>\n";
            stream << "    <CharacterSet>Unicode</CharacterSet>\n";
            stream << "    <PlatformToolset>v145</PlatformToolset>\n";
            stream << "  </PropertyGroup>\n";
            stream << "  <PropertyGroup Condition=\"'$(Configuration)|$(Platform)'=='Release|x64'\" Label=\"Configuration\">\n";
            stream << "    <ConfigurationType>StaticLibrary</ConfigurationType>\n";
            stream << "    <CharacterSet>Unicode</CharacterSet>\n";
            stream << "    <PlatformToolset>v145</PlatformToolset>\n";
            stream << "    <WholeProgramOptimization>true</WholeProgramOptimization>\n";
            stream << "  </PropertyGroup>\n";
            stream << "  <PropertyGroup Condition=\"'$(Configuration)|$(Platform)'=='MinSizeRel|x64'\" Label=\"Configuration\">\n";
            stream << "    <ConfigurationType>StaticLibrary</ConfigurationType>\n";
            stream << "    <CharacterSet>Unicode</CharacterSet>\n";
            stream << "    <PlatformToolset>v145</PlatformToolset>\n";
            stream << "  </PropertyGroup>\n";
            stream << "  <PropertyGroup Condition=\"'$(Configuration)|$(Platform)'=='RelWithDebInfo|x64'\" Label=\"Configuration\">\n";
            stream << "    <ConfigurationType>StaticLibrary</ConfigurationType>\n";
            stream << "    <CharacterSet>Unicode</CharacterSet>\n";
            stream << "    <PlatformToolset>v145</PlatformToolset>\n";
            stream << "    <WholeProgramOptimization>true</WholeProgramOptimization>\n";
            stream << "  </PropertyGroup>\n";
            stream << "  <Import Project=\"$(VCTargetsPath)\\Microsoft.Cpp.props\" />\n";
            stream << "  <ImportGroup Label=\"ExtensionSettings\" />\n";
            stream << "  <ImportGroup Label=\"PropertySheets\">\n";
            stream << "    <Import Project=\"$(UserRootDir)\\Microsoft.Cpp.$(Platform).user.props\" Condition=\"exists('$(UserRootDir)\\Microsoft.Cpp.$(Platform).user.props')\" Label=\"LocalAppDataPlatform\" />\n";
            stream << "  </ImportGroup>\n";
            stream << "  <PropertyGroup Label=\"UserMacros\" />\n";
            stream << "  <PropertyGroup>\n";
            stream << "    <_ProjectFileVersion>10.0.20506.1</_ProjectFileVersion>\n";
            stream << "    <OutDir Condition=\"'$(Configuration)|$(Platform)'=='Debug|x64'\">$(ProjectDir)Build\\Debug\\</OutDir>\n";
            stream << "    <IntDir Condition=\"'$(Configuration)|$(Platform)'=='Debug|x64'\">$(ProjectDir)Build\\Debug\\Intermediate\\</IntDir>\n";
            stream << "    <TargetName Condition=\"'$(Configuration)|$(Platform)'=='Debug|x64'\">" << EscapeXml(info.name) << "</TargetName>\n";
            stream << "    <TargetExt Condition=\"'$(Configuration)|$(Platform)'=='Debug|x64'\">.lib</TargetExt>\n";
            stream << "    <OutDir Condition=\"'$(Configuration)|$(Platform)'=='Release|x64'\">$(ProjectDir)Build\\Release\\</OutDir>\n";
            stream << "    <IntDir Condition=\"'$(Configuration)|$(Platform)'=='Release|x64'\">$(ProjectDir)Build\\Release\\Intermediate\\</IntDir>\n";
            stream << "    <TargetName Condition=\"'$(Configuration)|$(Platform)'=='Release|x64'\">" << EscapeXml(info.name) << "</TargetName>\n";
            stream << "    <TargetExt Condition=\"'$(Configuration)|$(Platform)'=='Release|x64'\">.lib</TargetExt>\n";
            stream << "    <OutDir Condition=\"'$(Configuration)|$(Platform)'=='MinSizeRel|x64'\">$(ProjectDir)Build\\MinSizeRel\\</OutDir>\n";
            stream << "    <IntDir Condition=\"'$(Configuration)|$(Platform)'=='MinSizeRel|x64'\">$(ProjectDir)Build\\MinSizeRel\\Intermediate\\</IntDir>\n";
            stream << "    <TargetName Condition=\"'$(Configuration)|$(Platform)'=='MinSizeRel|x64'\">" << EscapeXml(info.name) << "</TargetName>\n";
            stream << "    <TargetExt Condition=\"'$(Configuration)|$(Platform)'=='MinSizeRel|x64'\">.lib</TargetExt>\n";
            stream << "    <OutDir Condition=\"'$(Configuration)|$(Platform)'=='RelWithDebInfo|x64'\">$(ProjectDir)Build\\RelWithDebInfo\\</OutDir>\n";
            stream << "    <IntDir Condition=\"'$(Configuration)|$(Platform)'=='RelWithDebInfo|x64'\">$(ProjectDir)Build\\RelWithDebInfo\\Intermediate\\</IntDir>\n";
            stream << "    <TargetName Condition=\"'$(Configuration)|$(Platform)'=='RelWithDebInfo|x64'\">" << EscapeXml(info.name) << "</TargetName>\n";
            stream << "    <TargetExt Condition=\"'$(Configuration)|$(Platform)'=='RelWithDebInfo|x64'\">.lib</TargetExt>\n";
            stream << "  </PropertyGroup>\n";
            stream << "  <ItemDefinitionGroup Condition=\"'$(Configuration)|$(Platform)'=='Debug|x64'\">\n";
            stream << "    <ClCompile>\n";
            stream << "      <AdditionalIncludeDirectories>$(ProjectDir)Source;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>\n";
            stream << "      <ConformanceMode>true</ConformanceMode>\n";
            stream << "      <LanguageStandard>stdcpp20</LanguageStandard>\n";
            stream << "      <PrecompiledHeader>NotUsing</PrecompiledHeader>\n";
            stream << "      <WarningLevel>Level4</WarningLevel>\n";
            stream << "      <ExceptionHandling>Sync</ExceptionHandling>\n";
            stream << "    </ClCompile>\n";
            stream << "    <Lib>\n";
            stream << "      <TargetMachine>MachineX64</TargetMachine>\n";
            stream << "    </Lib>\n";
            stream << "  </ItemDefinitionGroup>\n";
            stream << "  <ItemDefinitionGroup Condition=\"'$(Configuration)|$(Platform)'=='Release|x64'\">\n";
            stream << "    <ClCompile>\n";
            stream << "      <AdditionalIncludeDirectories>$(ProjectDir)Source;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>\n";
            stream << "      <ConformanceMode>true</ConformanceMode>\n";
            stream << "      <LanguageStandard>stdcpp20</LanguageStandard>\n";
            stream << "      <PrecompiledHeader>NotUsing</PrecompiledHeader>\n";
            stream << "      <WarningLevel>Level4</WarningLevel>\n";
            stream << "      <ExceptionHandling>Sync</ExceptionHandling>\n";
            stream << "    </ClCompile>\n";
            stream << "    <Lib>\n";
            stream << "      <TargetMachine>MachineX64</TargetMachine>\n";
            stream << "    </Lib>\n";
            stream << "  </ItemDefinitionGroup>\n";
            stream << "  <ItemDefinitionGroup Condition=\"'$(Configuration)|$(Platform)'=='MinSizeRel|x64'\">\n";
            stream << "    <ClCompile>\n";
            stream << "      <AdditionalIncludeDirectories>$(ProjectDir)Source;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>\n";
            stream << "      <ConformanceMode>true</ConformanceMode>\n";
            stream << "      <LanguageStandard>stdcpp20</LanguageStandard>\n";
            stream << "      <PrecompiledHeader>NotUsing</PrecompiledHeader>\n";
            stream << "      <WarningLevel>Level4</WarningLevel>\n";
            stream << "      <ExceptionHandling>Sync</ExceptionHandling>\n";
            stream << "    </ClCompile>\n";
            stream << "    <Lib>\n";
            stream << "      <TargetMachine>MachineX64</TargetMachine>\n";
            stream << "    </Lib>\n";
            stream << "  </ItemDefinitionGroup>\n";
            stream << "  <ItemDefinitionGroup Condition=\"'$(Configuration)|$(Platform)'=='RelWithDebInfo|x64'\">\n";
            stream << "    <ClCompile>\n";
            stream << "      <AdditionalIncludeDirectories>$(ProjectDir)Source;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>\n";
            stream << "      <ConformanceMode>true</ConformanceMode>\n";
            stream << "      <LanguageStandard>stdcpp20</LanguageStandard>\n";
            stream << "      <PrecompiledHeader>NotUsing</PrecompiledHeader>\n";
            stream << "      <WarningLevel>Level4</WarningLevel>\n";
            stream << "      <ExceptionHandling>Sync</ExceptionHandling>\n";
            stream << "    </ClCompile>\n";
            stream << "    <Lib>\n";
            stream << "      <TargetMachine>MachineX64</TargetMachine>\n";
            stream << "    </Lib>\n";
            stream << "  </ItemDefinitionGroup>\n";
            stream << "  <ItemGroup>\n";
            stream << "    <ClCompile Include=\"Source\\*.cpp\" />\n";
            stream << "  </ItemGroup>\n";
            stream << "  <Import Project=\"$(VCTargetsPath)\\Microsoft.Cpp.targets\" />\n";
            stream << "</Project>\n";
            return stream.str();
        }

        std::string ProjectSolutionTemplate(const ProjectInfo& info)
        {
            const std::string projectGuid = MakeDeterministicGuid(info.name + ".vcxproj");
            std::ostringstream stream;
            stream << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
            stream << "<Solution>\n";
            stream << "\t<Configurations>\n";
            stream << "\t\t<BuildType Name=\"Debug\"/>\n";
            stream << "\t\t<BuildType Name=\"Release\"/>\n";
            stream << "\t\t<BuildType Name=\"MinSizeRel\"/>\n";
            stream << "\t\t<BuildType Name=\"RelWithDebInfo\"/>\n";
            stream << "\t\t<Platform Name=\"x64\"/>\n";
            stream << "\t</Configurations>\n";
            stream << "\t<Project Path=\"" << EscapeXml(info.name) << ".vcxproj\" Type=\"8bc9ceb8-8b4a-11d0-8d11-00a0c91bc942\" Id=\"" << projectGuid << "\" DefaultStartup=\"true\"/>\n";
            stream << "</Solution>\n";
            return stream.str();
        }

        std::string ProjectAiGuideTemplate(const ProjectInfo& info)
        {
            std::ostringstream stream;
            stream << "# " << info.name << " - Project & Level Developer Guide\n\n";
            stream << "This document provides an overview for AI models, tools, and developers on how to inspect, query, and edit levels, settings, and assets in this Neo Engine project.\n\n";
            stream << "## 1. Project Structure\n\n";
            stream << "| Directory / File | Description |\n";
            stream << "|---|---|\n";
            stream << "| `" << info.name << ".project` | Project manifest (Engine link, Startup level, paths) |\n";
            stream << "| `Scenes/*.neo-level` | Plain-text key-value level definitions |\n";
            stream << "| `Content/` | Raw assets: Meshes (`.obj`, `.fbx`, `.gltf`), Materials (`.hlsl`), Textures, Collisions (`.collision`) |\n";
            stream << "| `Source/` | C++ gameplay classes and utilities |\n";
            stream << "| `Saved/` | Editor session state and cache |\n\n";
            stream << "## 2. Level Format (`.neo-level`)\n\n";
            stream << "Neo Engine levels use a simple, robust plain-text format that can be directly read or generated by AI models and scripts without complex parsers:\n\n";
            stream << "```ini\n";
            stream << "version=2\n";
            stream << "sceneCount=2\n";
            stream << "scene.0.kind=4\n";
            stream << "scene.0.name=Floor\n";
            stream << "scene.0.pos=0,-0.5,0\n";
            stream << "scene.0.rot=0,0,0\n";
            stream << "scene.0.scl=50,1,50\n";
            stream << "scene.0.materialBaseColorTint=0.2,0.3,0.4\n";
            stream << "scene.0.physicsSimulate=0\n";
            stream << "scene.1.kind=5\n";
            stream << "scene.1.name=DynamicMesh\n";
            stream << "scene.1.asset=Meshes/Sample.obj\n";
            stream << "scene.1.pos=0,5,0\n";
            stream << "scene.1.physicsSimulate=1\n";
            stream << "scene.1.materialBaseColorTint=0.8,0.2,0.1\n";
            stream << "```\n\n";
            stream << "## 3. AI-Native Semantic Property Paths\n\n";
            stream << "When interacting with the engine through programmatic reflection (`GetSceneNodeProperty` / `SetSceneNodeProperty`), use the following key paths:\n\n";
            stream << "- **Transform**: `transform.position` (`x,y,z`), `transform.rotation` (`pitch,yaw,roll`), `transform.scale` (`x,y,z`)\n";
            stream << "- **Material**: `material.shaderPath`, `material.baseColorTint` (`r,g,b`), `material.roughnessFactor` (`0.0..1.0`), `material.metallicFactor` (`0.0..1.0`), `material.baseColorTexture`\n";
            stream << "- **Physics**: `physics.simulate` (`true`/`false`), `physics.mass`, `physics.friction`, `physics.restitution`, `physics.keepUpright`, `physics.allowSleeping`, `physics.gravityFactor`\n";
            stream << "- **Lighting**: `light.color` (`r,g,b`), `light.intensity`, `light.range`, `directionalLight.color`, `directionalLight.intensity`\n";
            stream << "- **Post-Processing**: `postProcess.exposure`, `postProcess.brightness`, `postProcess.gamma`, `postProcess.contrast`\n\n";
            stream << "## 4. Programmatic Simulation Control\n\n";
            stream << "- `StartSimulation()`: Launches live physics and gameplay simulation in Play mode.\n";
            stream << "- `PauseSimulation()` / `ResumeSimulation()`: Pauses and resumes simulation time.\n";
            stream << "- `StepSimulation(deltaSeconds)`: Advances physics by a deterministic time step.\n";
            stream << "- `StopSimulation()`: Restores all objects to their initial editor poses.\n\n";
            stream << "## 5. Realtime Performance & Stats Queries\n\n";
            stream << "- `DumpEngineStatsMarkdown()`: Markdown table of live FPS, frame times, GPU culling metrics, physics steps, and GPU pass timings.\n";
            stream << "- `DumpEngineStatsJson()`: Machine-readable JSON object of all live metrics.\n";
            stream << "- `GetEngineStat(\"fps\")` / `GetEngineStat(\"physics.stepms\")` / `GetEngineStat(\"culling.visible\")`: Instant scalar queries.\n";
            return stream.str();
        }

        bool EnsureProjectWorkspaceScaffold(const ProjectInfo& info, std::string* errorMessage)
        {
            std::error_code ec;
            const std::filesystem::path sourceDirectory = info.rootPath / "Source";
            std::filesystem::create_directories(sourceDirectory, ec);
            if (ec)
            {
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Failed to create project Source folder: " + sourceDirectory.generic_string();
                }
                return false;
            }

            const std::filesystem::path sourceFile = sourceDirectory / (info.name + ".cpp");
            if (!WriteTextFileIfMissing(sourceFile, ProjectSourceTemplate(info), errorMessage))
            {
                return false;
            }

            const std::filesystem::path projectFile = info.rootPath / (info.name + ".vcxproj");
            if (!WriteTextFileIfMissing(projectFile, ProjectVcxprojTemplate(info), errorMessage))
            {
                return false;
            }

            const std::filesystem::path solutionFile = info.rootPath / (info.name + ".slnx");
            if (!WriteTextFileIfMissing(solutionFile, ProjectSolutionTemplate(info), errorMessage))
            {
                return false;
            }

            const std::filesystem::path aiGuideFile = info.rootPath / "AI_GUIDE.md";
            if (!WriteTextFileIfMissing(aiGuideFile, ProjectAiGuideTemplate(info), errorMessage))
            {
                return false;
            }

            return true;
        }

        bool CopyFileIfStale(const std::filesystem::path& sourcePath, const std::filesystem::path& destinationPath, std::string* errorMessage)
        {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(sourcePath, ec) || ec)
            {
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Project host executable not found: " + sourcePath.generic_string();
                }
                return false;
            }

            bool shouldCopy = true;
            ec.clear();
            if (std::filesystem::exists(destinationPath, ec) && !ec)
            {
                const auto sourceTime = std::filesystem::last_write_time(sourcePath, ec);
                if (!ec)
                {
                    ec.clear();
                    const auto destinationTime = std::filesystem::last_write_time(destinationPath, ec);
                    if (!ec)
                    {
                        shouldCopy = sourceTime > destinationTime;
                    }
                }
            }

            if (!shouldCopy)
            {
                return true;
            }

            ec.clear();
            std::filesystem::copy_file(sourcePath, destinationPath, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec)
            {
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Failed to copy project executable to: " + destinationPath.generic_string();
                }
                return false;
            }

            return true;
        }
    }

    std::string Project::SanitizeProjectName(std::string_view name)
    {
        std::string result(name);
        for (char& ch : result)
        {
            if (static_cast<unsigned char>(ch) < 0x20)
            {
                ch = '_';
                continue;
            }

            switch (ch)
            {
            case '<':
            case '>':
            case ':':
            case '"':
            case '/':
            case '\\':
            case '|':
            case '?':
            case '*':
                ch = '_';
                break;
            default:
                break;
            }
        }

        result.erase(std::remove_if(result.begin(), result.end(), [](unsigned char ch)
        {
            return std::isspace(static_cast<unsigned char>(ch)) != 0 && ch != ' ';
        }), result.end());

        while (!result.empty() && (result.back() == ' ' || result.back() == '.'))
        {
            result.pop_back();
        }

        std::string comparison = result;
        std::transform(comparison.begin(), comparison.end(), comparison.begin(), [](unsigned char ch)
        {
            return static_cast<char>(std::tolower(ch));
        });

        const std::size_t extensionSeparator = comparison.find('.');
        const std::string deviceName = comparison.substr(0, extensionSeparator);
        if (deviceName == "con" || deviceName == "prn" || deviceName == "aux" || deviceName == "nul"
            || (deviceName.size() == 4 && deviceName.starts_with("com")
                && deviceName.back() >= '1' && deviceName.back() <= '9')
            || (deviceName.size() == 4 && deviceName.starts_with("lpt")
                && deviceName.back() >= '1' && deviceName.back() <= '9'))
        {
            result.push_back('_');
        }

        return result;
    }

    void Project::UpdateDerivedPaths(ProjectInfo& info)
    {
        const std::filesystem::path normalizedRoot = info.rootPath.lexically_normal();
        const auto isWithinProjectRoot = [&](const std::filesystem::path& candidate)
        {
            const std::filesystem::path relative = candidate.lexically_relative(normalizedRoot);
            if (relative.empty() || relative.is_absolute())
            {
                return false;
            }

            const auto firstComponent = relative.begin();
            return firstComponent == relative.end() || *firstComponent != "..";
        };

        auto normalizeProjectPath = [&](std::filesystem::path& path, const std::filesystem::path& defaultRelativePath)
        {
            if (path.empty())
            {
                path = info.rootPath / defaultRelativePath;
                return;
            }

            if (path.is_relative())
            {
                path = info.rootPath / path;
            }

            path = path.lexically_normal();
            if (!isWithinProjectRoot(path))
            {
                path = info.rootPath / defaultRelativePath;
            }
        };

        normalizeProjectPath(info.contentPath, std::filesystem::path("Content"));
        normalizeProjectPath(info.scenesPath, std::filesystem::path("Scenes"));
        normalizeProjectPath(info.startupScenePath, std::filesystem::path("Scenes/Main.neo-level"));
        normalizeProjectPath(info.savedPath, std::filesystem::path("Saved"));
        if (info.projectFilePath.empty())
        {
            info.projectFilePath = MakeDefaultManifestPath(info.rootPath, info.name);
        }
        else
        {
            info.projectFilePath = info.projectFilePath.lexically_normal();
        }

        if (!info.engineRootPath.empty())
        {
            info.engineRootPath = info.engineRootPath.lexically_normal();
        }
    }

    bool Project::WriteManifest(const ProjectInfo& info, std::string* errorMessage)
    {
        std::ostringstream stream;
        stream << "version=1\n";
        stream << "name=" << info.name << "\n";
        stream << "root=" << info.rootPath.generic_string() << "\n";
        stream << "engine_root=" << info.engineRootPath.generic_string() << "\n";
        const auto makeRelativeToRoot = [&](const std::filesystem::path& path) -> std::filesystem::path
        {
            const std::filesystem::path relativePath = path.lexically_relative(info.rootPath);
            return relativePath.empty() ? path : relativePath;
        };

        stream << "content=" << makeRelativeToRoot(info.contentPath).generic_string() << "\n";
        stream << "scenes=" << makeRelativeToRoot(info.scenesPath).generic_string() << "\n";
        stream << "startup_scene=" << makeRelativeToRoot(info.startupScenePath).generic_string() << "\n";
        stream << "saved=" << makeRelativeToRoot(info.savedPath).generic_string() << "\n";
        if (info.startInPlayMode)
        {
            stream << "startup_mode=play\n";
        }
        if (info.physicsTestBalls)
        {
            stream << "physics_test=balls\n";
        }
        return WriteTextFile(info.projectFilePath, stream.str(), errorMessage);
    }

    bool Project::ReadManifest(const std::filesystem::path& manifestPath, ProjectInfo& info, std::string* errorMessage)
    {
        if (manifestPath.empty())
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project manifest path is empty.";
            }
            return false;
        }

        std::error_code ec;
        std::filesystem::path normalizedManifestPath = std::filesystem::absolute(manifestPath, ec);
        if (ec)
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to resolve project manifest path: " + manifestPath.generic_string();
            }
            return false;
        }
        normalizedManifestPath = normalizedManifestPath.lexically_normal();

        const std::uintmax_t manifestSize = std::filesystem::file_size(normalizedManifestPath, ec);
        if (ec || manifestSize > kMaximumProjectManifestBytes)
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project manifest is missing or too large: "
                    + normalizedManifestPath.generic_string();
            }
            return false;
        }

        if (!std::filesystem::exists(normalizedManifestPath, ec) || ec
            || !std::filesystem::is_regular_file(normalizedManifestPath, ec) || ec)
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project manifest is missing or is not a regular file: "
                    + normalizedManifestPath.generic_string();
            }
            return false;
        }

        const std::map<std::string, std::string> values = ReadKeyValueFile(normalizedManifestPath);
        if (values.empty())
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project manifest is empty: " + normalizedManifestPath.generic_string();
            }
            return false;
        }

        info = ProjectInfo{};
        info.projectFilePath = normalizedManifestPath;
        const auto rootIt = values.find("root");
        info.rootPath = rootIt != values.end() ? std::filesystem::path(rootIt->second) : normalizedManifestPath.parent_path();
        if (info.rootPath.empty())
        {
            info.rootPath = normalizedManifestPath.parent_path();
        }
        if (info.rootPath.is_relative())
        {
            info.rootPath = normalizedManifestPath.parent_path() / info.rootPath;
        }
        info.rootPath = info.rootPath.lexically_normal();

        const auto nameIt = values.find("name");
        info.name = nameIt != values.end() ? nameIt->second : info.rootPath.filename().generic_string();
        if (info.name.empty()
            || std::any_of(info.name.begin(), info.name.end(), [](unsigned char ch)
                {
                    return ch < 0x20 || ch == '\r' || ch == '\n';
                })
            || SanitizeProjectName(info.name) != info.name)
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project manifest contains an invalid project name.";
            }
            return false;
        }

        const auto contentIt = values.find("content");
        if (contentIt != values.end())
        {
            info.contentPath = std::filesystem::path(contentIt->second);
        }
        const auto scenesIt = values.find("scenes");
        if (scenesIt != values.end())
        {
            info.scenesPath = std::filesystem::path(scenesIt->second);
        }
        const auto startupSceneIt = values.find("startup_scene");
        if (startupSceneIt != values.end())
        {
            info.startupScenePath = std::filesystem::path(startupSceneIt->second);
        }
        const auto savedIt = values.find("saved");
        if (savedIt != values.end())
        {
            info.savedPath = std::filesystem::path(savedIt->second);
        }
        const auto engineRootIt = values.find("engine_root");
        if (engineRootIt != values.end())
        {
            info.engineRootPath = std::filesystem::path(engineRootIt->second);
            if (info.engineRootPath.is_relative())
            {
                info.engineRootPath = normalizedManifestPath.parent_path() / info.engineRootPath;
            }
        }
        const auto startupModeIt = values.find("startup_mode");
        if (startupModeIt != values.end())
        {
            std::string startupMode = startupModeIt->second;
            std::transform(startupMode.begin(), startupMode.end(), startupMode.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
            info.startInPlayMode = startupMode == "play" || startupMode == "simulation";
        }
        const auto physicsTestIt = values.find("physics_test");
        if (physicsTestIt != values.end())
        {
            std::string physicsTest = physicsTestIt->second;
            std::transform(physicsTest.begin(), physicsTest.end(), physicsTest.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
            info.physicsTestBalls = physicsTest == "balls" || physicsTest == "ball";
        }
        UpdateDerivedPaths(info);
        return true;
    }

    bool Project::Create(const std::filesystem::path& projectRoot, std::string_view name, std::string* errorMessage)
    {
        NEO_LOG_INFOF("Project", "Creating project. Parent=%s RequestedName=%.*s.", projectRoot.generic_string().c_str(), static_cast<int>(name.size()), name.data());
        const std::string sanitizedName = SanitizeProjectName(name);
        if (sanitizedName.empty())
        {
            NEO_LOG_ERROR("Project", "Project creation failed because the project name is empty after sanitization.");
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project name cannot be empty.";
            }
            return false;
        }

        if (projectRoot.empty())
        {
            NEO_LOG_ERROR("Project", "Project creation failed because the project location is empty.");
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project location cannot be empty.";
            }
            return false;
        }

        std::error_code ec;
        const std::filesystem::path absoluteParent = std::filesystem::absolute(projectRoot, ec);
        if (ec)
        {
            NEO_LOG_ERRORF("Project", "Could not resolve project location %s: %s.", projectRoot.generic_string().c_str(), ec.message().c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to resolve project location: " + projectRoot.generic_string();
            }
            return false;
        }

        ProjectInfo candidate{};
        candidate.name = sanitizedName;
            candidate.rootPath = (absoluteParent / sanitizedName).lexically_normal();
            candidate.projectFilePath = MakeDefaultManifestPath(candidate.rootPath, candidate.name);
            UpdateDerivedPaths(candidate);

            ec.clear();
            if (std::filesystem::exists(candidate.rootPath, ec))
            {
                NEO_LOG_ERRORF("Project", "Project root already exists or could not be inspected: %s.", candidate.rootPath.generic_string().c_str());
                if (errorMessage != nullptr)
                {
                    *errorMessage = ec
                        ? "Failed to inspect existing project root: " + candidate.rootPath.generic_string()
                        : "Project already exists: " + candidate.rootPath.generic_string();
                }
                return false;
            }
            if (ec)
            {
                NEO_LOG_ERRORF("Project", "Could not inspect project root %s: %s.", candidate.rootPath.generic_string().c_str(), ec.message().c_str());
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Failed to inspect project root: " + candidate.rootPath.generic_string();
                }
                return false;
            }

            std::filesystem::create_directories(candidate.rootPath, ec);
        if (ec)
        {
            NEO_LOG_ERRORF("Project", "Failed to create project root %s: %s.", candidate.rootPath.generic_string().c_str(), ec.message().c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to create project root: " + candidate.rootPath.generic_string();
            }
            return false;
        }

        ec.clear();
        std::filesystem::create_directories(candidate.contentPath, ec);
        if (ec)
        {
            NEO_LOG_ERRORF("Project", "Failed to create Content folder %s: %s.", candidate.contentPath.generic_string().c_str(), ec.message().c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to create Content folder: " + candidate.contentPath.generic_string();
            }
            return false;
        }

        ec.clear();
        std::filesystem::create_directories(candidate.scenesPath, ec);
        if (ec)
        {
            NEO_LOG_ERRORF("Project", "Failed to create Scenes folder %s: %s.", candidate.scenesPath.generic_string().c_str(), ec.message().c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to create Scenes folder: " + candidate.scenesPath.generic_string();
            }
            return false;
        }

        ec.clear();
        std::filesystem::create_directories(candidate.savedPath, ec);
        if (ec)
        {
            NEO_LOG_ERRORF("Project", "Failed to create Saved folder %s: %s.", candidate.savedPath.generic_string().c_str(), ec.message().c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to create Saved folder: " + candidate.savedPath.generic_string();
            }
            return false;
        }

        std::string scaffoldError;
        if (!EnsureProjectWorkspaceScaffold(candidate, &scaffoldError))
        {
            NEO_LOG_ERRORF("Project", "Failed to create project workspace scaffold for %s: %s.", candidate.rootPath.generic_string().c_str(), scaffoldError.c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = scaffoldError.empty()
                    ? "Failed to create the project workspace scaffold."
                    : std::move(scaffoldError);
            }
            return false;
        }

        if (!WriteManifest(candidate, errorMessage))
        {
            NEO_LOG_ERRORF("Project", "Failed to write project manifest %s: %s.", candidate.projectFilePath.generic_string().c_str(), errorMessage != nullptr ? errorMessage->c_str() : "unknown error");
            return false;
        }

        info_ = std::move(candidate);
        NEO_LOG_INFOF("Project", "Project created successfully. Name=%s Root=%s Manifest=%s.", info_.name.c_str(), info_.rootPath.generic_string().c_str(), info_.projectFilePath.generic_string().c_str());
        return true;
    }

    bool Project::Open(const std::filesystem::path& projectPath, std::string* errorMessage)
    {
        NEO_LOG_INFOF("Project", "Opening project entry: %s.", projectPath.empty() ? "<empty>" : projectPath.generic_string().c_str());
        if (projectPath.empty())
        {
            NEO_LOG_ERROR("Project", "Project open failed because the path is empty.");
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project path is empty.";
            }
            return false;
        }

        std::filesystem::path manifestPath = projectPath;
        std::error_code ec;
        const bool isDirectory = std::filesystem::is_directory(projectPath, ec);
        if (ec)
        {
            NEO_LOG_ERRORF("Project", "Could not inspect project path %s: %s.", projectPath.generic_string().c_str(), ec.message().c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to inspect project path: " + projectPath.generic_string();
            }
            return false;
        }

        if (isDirectory)
        {
            const std::filesystem::path preferredManifest = MakeDefaultManifestPath(projectPath, projectPath.filename().generic_string());
            ec.clear();
            if (std::filesystem::is_regular_file(preferredManifest, ec) && !ec)
            {
                manifestPath = preferredManifest;
            }
            else
            {
                const std::filesystem::path fallbackManifest = projectPath / "NeoEngine.neo-project";
                ec.clear();
                if (std::filesystem::is_regular_file(fallbackManifest, ec) && !ec)
                {
                    manifestPath = fallbackManifest;
                }
                else
                {
                    manifestPath.clear();
                    ec.clear();
                    std::filesystem::directory_iterator iterator(projectPath, ec);
                    const std::filesystem::directory_iterator end;
                    while (!ec && iterator != end)
                    {
                        std::error_code entryEc;
                        if (iterator->is_regular_file(entryEc) && !entryEc)
                        {
                            if (IsProjectManifestPath(iterator->path()))
                            {
                                manifestPath = iterator->path();
                                break;
                            }
                        }

                        iterator.increment(ec);
                    }

                    if (ec)
                    {
                        NEO_LOG_ERRORF("Project", "Could not enumerate project directory %s: %s.", projectPath.generic_string().c_str(), ec.message().c_str());
                        if (errorMessage != nullptr)
                        {
                            *errorMessage = "Failed to enumerate project directory: " + projectPath.generic_string();
                        }
                        return false;
                    }
                }
            }
        }

        if (manifestPath.empty())
        {
            NEO_LOG_ERRORF("Project", "No project manifest found for entry: %s.", projectPath.generic_string().c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = "No .project or .neo-project manifest was found in: " + projectPath.generic_string();
            }
            return false;
        }

        ProjectInfo loadedInfo{};
        if (!ReadManifest(manifestPath, loadedInfo, errorMessage))
        {
            NEO_LOG_ERRORF("Project", "Failed to read project manifest %s: %s.", manifestPath.generic_string().c_str(), errorMessage != nullptr ? errorMessage->c_str() : "unknown error");
            return false;
        }

        if (loadedInfo.rootPath.empty())
        {
            loadedInfo.rootPath = manifestPath.parent_path();
            UpdateDerivedPaths(loadedInfo);
        }

        std::string manifestExtension = loadedInfo.projectFilePath.extension().generic_string();
        std::transform(manifestExtension.begin(), manifestExtension.end(), manifestExtension.begin(), [](unsigned char ch)
        {
            return static_cast<char>(std::tolower(ch));
        });
        if (manifestExtension == ".neo-project")
        {
            loadedInfo.projectFilePath = MakeDefaultManifestPath(loadedInfo.rootPath, loadedInfo.name);
        }

        std::string scaffoldError;
        if (!EnsureProjectWorkspaceScaffold(loadedInfo, &scaffoldError))
        {
            NEO_LOG_ERRORF("Project", "Failed to repair project workspace scaffold for %s: %s.", loadedInfo.rootPath.generic_string().c_str(), scaffoldError.c_str());
            if (errorMessage != nullptr)
            {
                *errorMessage = scaffoldError.empty()
                    ? "Failed to repair the project workspace scaffold."
                    : std::move(scaffoldError);
            }
            return false;
        }

        info_ = std::move(loadedInfo);
        NEO_LOG_INFOF("Project", "Project opened successfully. Name=%s Root=%s.", info_.name.c_str(), info_.rootPath.generic_string().c_str());
        return true;
    }

    bool Project::SaveManifest(std::string* errorMessage) const
    {
        if (!IsValid())
        {
            NEO_LOG_ERROR("Project", "Cannot save project manifest because no project is loaded.");
            if (errorMessage != nullptr)
            {
                *errorMessage = "No project is currently loaded.";
            }
            return false;
        }

        const bool saved = WriteManifest(info_, errorMessage);
        if (saved)
        {
            NEO_LOG_INFOF("Project", "Project manifest saved: %s.", info_.projectFilePath.generic_string().c_str());
        }
        else
        {
            NEO_LOG_ERRORF("Project", "Project manifest save failed: %s.", errorMessage != nullptr ? errorMessage->c_str() : "unknown error");
        }
        return saved;
    }

    bool Project::SyncProjectExecutable(const std::filesystem::path& projectHostTemplatePath, std::string* errorMessage) const
    {
        if (!IsValid())
        {
            NEO_LOG_ERROR("Project", "Cannot sync project executable because no project is loaded.");
            if (errorMessage != nullptr)
            {
                *errorMessage = "No project is currently loaded.";
            }
            return false;
        }

        const bool synced = CopyFileIfStale(projectHostTemplatePath, ProjectExecutablePath(), errorMessage);
        if (synced)
        {
            NEO_LOG_INFOF("Project", "Project executable synchronized: %s.", ProjectExecutablePath().generic_string().c_str());
        }
        else
        {
            NEO_LOG_ERRORF("Project", "Project executable synchronization failed: %s.", errorMessage != nullptr ? errorMessage->c_str() : "unknown error");
        }
        return synced;
    }

    bool Project::IsValid() const noexcept
    {
        return !info_.rootPath.empty() && !info_.name.empty();
    }

    const ProjectInfo& Project::Info() const noexcept
    {
        return info_;
    }

    const std::filesystem::path& Project::RootPath() const noexcept
    {
        return info_.rootPath;
    }

    const std::filesystem::path& Project::ProjectFilePath() const noexcept
    {
        return info_.projectFilePath;
    }

    const std::filesystem::path& Project::EngineRootPath() const noexcept
    {
        return info_.engineRootPath;
    }

    const std::filesystem::path& Project::ContentPath() const noexcept
    {
        return info_.contentPath;
    }

    const std::filesystem::path& Project::ScenesPath() const noexcept
    {
        return info_.scenesPath;
    }

    const std::filesystem::path& Project::SavedPath() const noexcept
    {
        return info_.savedPath;
    }

    const std::filesystem::path& Project::StartupScenePath() const noexcept
    {
        return info_.startupScenePath;
    }

    void Project::SetEngineRootPath(const std::filesystem::path& engineRootPath)
    {
        info_.engineRootPath = engineRootPath;
    }

    void Project::SetStartupScenePath(const std::filesystem::path& startupScenePath)
    {
        info_.startupScenePath = startupScenePath;
        UpdateDerivedPaths(info_);
    }

    std::filesystem::path Project::EditorExecutablePath() const
    {
        return info_.engineRootPath / "NeoEngine.exe";
    }

    std::filesystem::path Project::ProjectExecutablePath() const
    {
        return info_.rootPath / (info_.name + ".exe");
    }

    std::filesystem::path Project::EditorStatePath() const
    {
        return info_.savedPath / "EditorState.neo";
    }

    bool Project::StartInPlayMode() const noexcept
    {
        return info_.startInPlayMode;
    }

    bool Project::PhysicsTestBalls() const noexcept
    {
        return info_.physicsTestBalls;
    }
}
