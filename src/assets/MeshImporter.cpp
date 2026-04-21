#include "neo/assets/MeshImporter.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <string>

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/material.h>

namespace Neo::Assets
{
    namespace
    {
        constexpr char kNativeMeshMagic[8] = { 'N', 'E', 'O', 'M', 'E', 'S', 'H', '1' };

        constexpr unsigned int kImportFlags =
            aiProcess_Triangulate |
            aiProcess_GenSmoothNormals |
            aiProcess_CalcTangentSpace |
            aiProcess_ImproveCacheLocality |
            aiProcess_JoinIdenticalVertices |
            aiProcess_PreTransformVertices |
            aiProcess_SortByPType;

        std::filesystem::path ResolveReferencedPath(const std::filesystem::path& modelPath, const aiString& value)
        {
            if (value.length == 0)
            {
                return {};
            }

            std::filesystem::path candidate = std::filesystem::path(value.C_Str());
            if (candidate.is_absolute())
            {
                return candidate;
            }

            return std::filesystem::weakly_canonical(modelPath.parent_path() / candidate);
        }

        std::filesystem::path ReadTexturePath(const aiMaterial& material, aiTextureType type, const std::filesystem::path& modelPath)
        {
            aiString texturePath;
            if (material.GetTextureCount(type) == 0)
            {
                return {};
            }

            if (material.GetTexture(type, 0, &texturePath) != AI_SUCCESS)
            {
                return {};
            }

            return ResolveReferencedPath(modelPath, texturePath);
        }

        void ReadMaterialFactor(const aiMaterial& material, const char* key, unsigned int type, unsigned int index, float& outValue)
        {
            float value = outValue;
            if (material.Get(key, type, index, value) == AI_SUCCESS)
            {
                outValue = value;
            }
        }

        void ReadMaterialColor(const aiMaterial& material, const char* key, unsigned int type, unsigned int index, std::array<float, 4>& outValue)
        {
            aiColor4D value;
            if (material.Get(key, type, index, value) == AI_SUCCESS)
            {
                outValue = { value.r, value.g, value.b, value.a };
            }
        }

        ImportedMaterial ConvertMaterial(const aiMaterial& material, const std::filesystem::path& modelPath)
        {
            ImportedMaterial result{};

            aiString materialName;
            if (material.Get(AI_MATKEY_NAME, materialName) == AI_SUCCESS)
            {
                result.name = materialName.C_Str();
            }

            if (result.name.empty())
            {
                result.name = "Material";
            }

            ReadMaterialColor(material, AI_MATKEY_BASE_COLOR, result.baseColorFactor);
            if (result.baseColorFactor == std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f })
            {
                ReadMaterialColor(material, AI_MATKEY_COLOR_DIFFUSE, result.baseColorFactor);
            }

            ReadMaterialFactor(material, AI_MATKEY_METALLIC_FACTOR, result.metallicFactor);
            ReadMaterialFactor(material, AI_MATKEY_ROUGHNESS_FACTOR, result.roughnessFactor);
            ReadMaterialFactor(material, AI_MATKEY_SPECULAR_FACTOR, result.specularFactor);

            result.textures.baseColor = ReadTexturePath(material, aiTextureType_BASE_COLOR, modelPath);
            if (result.textures.baseColor.empty())
            {
                result.textures.baseColor = ReadTexturePath(material, aiTextureType_DIFFUSE, modelPath);
            }
            result.textures.normal = ReadTexturePath(material, aiTextureType_NORMAL_CAMERA, modelPath);
            if (result.textures.normal.empty())
            {
                result.textures.normal = ReadTexturePath(material, aiTextureType_NORMALS, modelPath);
            }
            result.textures.metallic = ReadTexturePath(material, aiTextureType_METALNESS, modelPath);
            result.textures.roughness = ReadTexturePath(material, aiTextureType_DIFFUSE_ROUGHNESS, modelPath);
            result.textures.specular = ReadTexturePath(material, aiTextureType_SPECULAR, modelPath);
            return result;
        }

        ImportedSubmesh ConvertMesh(const aiMesh& mesh)
        {
            ImportedSubmesh result{};
            result.materialIndex = mesh.mMaterialIndex;
            result.vertices.reserve(mesh.mNumVertices);

            for (unsigned int vertexIndex = 0; vertexIndex < mesh.mNumVertices; ++vertexIndex)
            {
                ImportedVertex vertex{};
                const aiVector3D& position = mesh.mVertices[vertexIndex];
                vertex.position = { position.x, position.y, position.z };

                if (mesh.HasNormals())
                {
                    const aiVector3D& normal = mesh.mNormals[vertexIndex];
                    vertex.normal = { normal.x, normal.y, normal.z };
                }

                if (mesh.HasTangentsAndBitangents())
                {
                    const aiVector3D& tangent = mesh.mTangents[vertexIndex];
                    float handedness = 1.0f;
                    if (mesh.mBitangents != nullptr)
                    {
                        const aiVector3D& bitangent = mesh.mBitangents[vertexIndex];
                        const aiVector3D cross = mesh.mNormals[vertexIndex] ^ tangent;
                        handedness = ((cross * bitangent) < 0.0f) ? -1.0f : 1.0f;
                    }
                    vertex.tangent = { tangent.x, tangent.y, tangent.z, handedness };
                }
                else
                {
                    vertex.tangent = { 1.0f, 0.0f, 0.0f, 1.0f };
                }

                if (mesh.HasTextureCoords(0))
                {
                    const aiVector3D& uv = mesh.mTextureCoords[0][vertexIndex];
                    vertex.uv = { uv.x, uv.y };
                }

                result.vertices.push_back(vertex);
            }

            result.indices.reserve(static_cast<std::size_t>(mesh.mNumFaces) * 3);
            for (unsigned int faceIndex = 0; faceIndex < mesh.mNumFaces; ++faceIndex)
            {
                const aiFace& face = mesh.mFaces[faceIndex];
                if (face.mNumIndices != 3)
                {
                    continue;
                }

                result.indices.push_back(face.mIndices[0]);
                result.indices.push_back(face.mIndices[1]);
                result.indices.push_back(face.mIndices[2]);
            }

            return result;
        }

        bool IsNativeMeshPath(const std::filesystem::path& path)
        {
            std::string extension = path.extension().generic_string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch)
                {
                    return static_cast<char>(std::tolower(ch));
                });
            return extension == ".neo-mesh";
        }

        void WriteU64(std::ofstream& file, std::uint64_t value)
        {
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }

        void WriteU32(std::ofstream& file, std::uint32_t value)
        {
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }

        void WriteFloat(std::ofstream& file, float value)
        {
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }

        void WriteString(std::ofstream& file, const std::string& value)
        {
            WriteU64(file, static_cast<std::uint64_t>(value.size()));
            file.write(value.data(), static_cast<std::streamsize>(value.size()));
        }

        void WritePath(std::ofstream& file, const std::filesystem::path& path)
        {
            WriteString(file, path.generic_string());
        }

        bool ReadU64(std::ifstream& file, std::uint64_t& value)
        {
            file.read(reinterpret_cast<char*>(&value), sizeof(value));
            return static_cast<bool>(file);
        }

        bool ReadU32(std::ifstream& file, std::uint32_t& value)
        {
            file.read(reinterpret_cast<char*>(&value), sizeof(value));
            return static_cast<bool>(file);
        }

        bool ReadFloat(std::ifstream& file, float& value)
        {
            file.read(reinterpret_cast<char*>(&value), sizeof(value));
            return static_cast<bool>(file);
        }

        bool ReadString(std::ifstream& file, std::string& value)
        {
            std::uint64_t size = 0;
            if (!ReadU64(file, size) || size > 1024ull * 1024ull)
            {
                return false;
            }

            value.assign(static_cast<std::size_t>(size), '\0');
            if (size > 0)
            {
                file.read(value.data(), static_cast<std::streamsize>(size));
            }
            return static_cast<bool>(file);
        }

        bool ReadPath(std::ifstream& file, std::filesystem::path& path)
        {
            std::string value;
            if (!ReadString(file, value))
            {
                return false;
            }

            path = std::filesystem::path(value);
            return true;
        }

        bool LoadNativeModel(const std::filesystem::path& sourcePath, ImportedModel& outModel, std::string& outError)
        {
            std::ifstream file(sourcePath, std::ios::binary);
            if (!file)
            {
                outError = "Failed to open native mesh: " + sourcePath.generic_string();
                return false;
            }

            char magic[8]{};
            file.read(magic, sizeof(magic));
            if (!file || std::memcmp(magic, kNativeMeshMagic, sizeof(kNativeMeshMagic)) != 0)
            {
                outError = "Invalid native mesh: " + sourcePath.generic_string();
                return false;
            }

            ImportedModel model{};
            std::uint64_t materialCount = 0;
            std::uint64_t submeshCount = 0;
            if (!ReadU64(file, materialCount) || !ReadU64(file, submeshCount)
                || materialCount > 4096ull || submeshCount > 4096ull)
            {
                outError = "Corrupt native mesh header: " + sourcePath.generic_string();
                return false;
            }

            model.materials.resize(static_cast<std::size_t>(materialCount));
            for (ImportedMaterial& material : model.materials)
            {
                if (!ReadString(file, material.name))
                {
                    outError = "Corrupt native mesh material: " + sourcePath.generic_string();
                    return false;
                }
                for (float& channel : material.baseColorFactor)
                {
                    if (!ReadFloat(file, channel)) { outError = "Corrupt native mesh material."; return false; }
                }
                if (!ReadFloat(file, material.metallicFactor)
                    || !ReadFloat(file, material.roughnessFactor)
                    || !ReadFloat(file, material.specularFactor)
                    || !ReadPath(file, material.textures.baseColor)
                    || !ReadPath(file, material.textures.normal)
                    || !ReadPath(file, material.textures.metallic)
                    || !ReadPath(file, material.textures.roughness)
                    || !ReadPath(file, material.textures.specular))
                {
                    outError = "Corrupt native mesh material: " + sourcePath.generic_string();
                    return false;
                }
            }

            model.submeshes.resize(static_cast<std::size_t>(submeshCount));
            for (ImportedSubmesh& submesh : model.submeshes)
            {
                std::uint64_t vertexCount = 0;
                std::uint64_t indexCount = 0;
                std::uint64_t materialIndex = 0;
                if (!ReadU64(file, materialIndex) || !ReadU64(file, vertexCount) || !ReadU64(file, indexCount)
                    || vertexCount > 100000000ull || indexCount > 300000000ull)
                {
                    outError = "Corrupt native mesh submesh: " + sourcePath.generic_string();
                    return false;
                }

                submesh.materialIndex = static_cast<std::size_t>(materialIndex);
                submesh.vertices.resize(static_cast<std::size_t>(vertexCount));
                submesh.indices.resize(static_cast<std::size_t>(indexCount));
                for (ImportedVertex& vertex : submesh.vertices)
                {
                    for (float& value : vertex.position) { if (!ReadFloat(file, value)) { outError = "Corrupt native mesh vertex."; return false; } }
                    for (float& value : vertex.normal) { if (!ReadFloat(file, value)) { outError = "Corrupt native mesh vertex."; return false; } }
                    for (float& value : vertex.tangent) { if (!ReadFloat(file, value)) { outError = "Corrupt native mesh vertex."; return false; } }
                    for (float& value : vertex.uv) { if (!ReadFloat(file, value)) { outError = "Corrupt native mesh vertex."; return false; } }
                }
                for (std::uint32_t& index : submesh.indices)
                {
                    if (!ReadU32(file, index))
                    {
                        outError = "Corrupt native mesh indices: " + sourcePath.generic_string();
                        return false;
                    }
                }
            }

            if (model.submeshes.empty())
            {
                outError = "Native mesh contains no submeshes.";
                return false;
            }

            outModel = std::move(model);
            return true;
        }
    }

    bool LoadModel(const std::filesystem::path& sourcePath, ImportedModel& outModel, std::string& outError)
    {
        if (IsNativeMeshPath(sourcePath))
        {
            return LoadNativeModel(sourcePath, outModel, outError);
        }

        Assimp::Importer importer;
        const aiScene* scene = importer.ReadFile(sourcePath.string(), kImportFlags);
        if (scene == nullptr || scene->mRootNode == nullptr)
        {
            outError = importer.GetErrorString();
            return false;
        }

        outModel = ImportedModel{};
        outModel.materials.reserve(scene->mNumMaterials);
        outModel.submeshes.reserve(scene->mNumMeshes);

        for (unsigned int materialIndex = 0; materialIndex < scene->mNumMaterials; ++materialIndex)
        {
            outModel.materials.push_back(ConvertMaterial(*scene->mMaterials[materialIndex], sourcePath));
        }

        for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex)
        {
            const aiMesh* mesh = scene->mMeshes[meshIndex];
            if (mesh == nullptr || mesh->mNumVertices == 0 || mesh->mNumFaces == 0)
            {
                continue;
            }

            outModel.submeshes.push_back(ConvertMesh(*mesh));
        }

        if (outModel.submeshes.empty())
        {
            outError = "Imported scene contains no triangle meshes.";
            return false;
        }

        return true;
    }

    bool SaveNativeModel(const std::filesystem::path& destinationPath, const ImportedModel& model, std::string& outError)
    {
        if (model.submeshes.empty())
        {
            outError = "Cannot save an empty native mesh.";
            return false;
        }

        std::ofstream file(destinationPath, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            outError = "Failed to create native mesh: " + destinationPath.generic_string();
            return false;
        }

        file.write(kNativeMeshMagic, sizeof(kNativeMeshMagic));
        WriteU64(file, static_cast<std::uint64_t>(model.materials.size()));
        WriteU64(file, static_cast<std::uint64_t>(model.submeshes.size()));

        for (const ImportedMaterial& material : model.materials)
        {
            WriteString(file, material.name);
            for (float value : material.baseColorFactor) { WriteFloat(file, value); }
            WriteFloat(file, material.metallicFactor);
            WriteFloat(file, material.roughnessFactor);
            WriteFloat(file, material.specularFactor);
            WritePath(file, material.textures.baseColor);
            WritePath(file, material.textures.normal);
            WritePath(file, material.textures.metallic);
            WritePath(file, material.textures.roughness);
            WritePath(file, material.textures.specular);
        }

        for (const ImportedSubmesh& submesh : model.submeshes)
        {
            WriteU64(file, static_cast<std::uint64_t>(submesh.materialIndex));
            WriteU64(file, static_cast<std::uint64_t>(submesh.vertices.size()));
            WriteU64(file, static_cast<std::uint64_t>(submesh.indices.size()));
            for (const ImportedVertex& vertex : submesh.vertices)
            {
                for (float value : vertex.position) { WriteFloat(file, value); }
                for (float value : vertex.normal) { WriteFloat(file, value); }
                for (float value : vertex.tangent) { WriteFloat(file, value); }
                for (float value : vertex.uv) { WriteFloat(file, value); }
            }
            for (std::uint32_t index : submesh.indices)
            {
                WriteU32(file, index);
            }
        }

        if (!file)
        {
            outError = "Failed while writing native mesh: " + destinationPath.generic_string();
            return false;
        }

        return true;
    }

    bool ConvertToNativeModel(const std::filesystem::path& sourcePath, const std::filesystem::path& destinationPath, std::string& outError)
    {
        ImportedModel model;
        if (!LoadModel(sourcePath, model, outError))
        {
            return false;
        }

        return SaveNativeModel(destinationPath, model, outError);
    }

    std::vector<std::filesystem::path> CollectReferencedTexturePaths(const std::filesystem::path& sourcePath, std::string& outError)
    {
        ImportedModel model;
        if (!LoadModel(sourcePath, model, outError))
        {
            return {};
        }

        std::vector<std::filesystem::path> dependencies;
        for (const ImportedMaterial& material : model.materials)
        {
            const std::filesystem::path candidates[] =
            {
                material.textures.baseColor,
                material.textures.normal,
                material.textures.metallic,
                material.textures.roughness,
                material.textures.specular
            };

            for (const std::filesystem::path& path : candidates)
            {
                if (path.empty())
                {
                    continue;
                }

                if (std::find(dependencies.begin(), dependencies.end(), path) == dependencies.end())
                {
                    dependencies.push_back(path);
                }
            }
        }

        return dependencies;
    }
}
