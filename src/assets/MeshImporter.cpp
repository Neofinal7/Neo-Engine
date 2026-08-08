#include "neo/assets/MeshImporter.h"
#include "neo/core/Log.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/material.h>

namespace Neo::Assets
{
    namespace
    {
        constexpr char kNativeMeshMagic[8] = { 'N', 'E', 'O', 'M', 'E', 'S', 'H', '2' };
        constexpr std::uint64_t kMaxNativeMaterialCount = 4096;
        constexpr std::uint64_t kMaxNativeSubmeshCount = 4096;
        constexpr std::uint64_t kMaxNativeVertexCount = 100000000;
        constexpr std::uint64_t kMaxNativeIndexCount = 300000000;
        constexpr std::uint64_t kMaxNativeSubmeshPayloadBytes = 512ull * 1024ull * 1024ull;
        constexpr std::uint64_t kMaxNativeModelPayloadBytes = 1024ull * 1024ull * 1024ull;
        constexpr std::uintmax_t kMaxNativeFileBytes = 1024ull * 1024ull * 1024ull;
        constexpr std::uint64_t kMaxSerializedStringBytes = 1024ull * 1024ull;

        constexpr unsigned int kImportFlags =
            aiProcess_Triangulate |
            aiProcess_GenSmoothNormals |
            aiProcess_CalcTangentSpace |
            aiProcess_ImproveCacheLocality |
            aiProcess_JoinIdenticalVertices |
            aiProcess_FindDegenerates |
            aiProcess_FindInvalidData |
            aiProcess_OptimizeMeshes |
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

            std::error_code ec;
            const std::filesystem::path canonicalPath = std::filesystem::weakly_canonical(
                modelPath.parent_path() / candidate,
                ec);
            return ec ? (modelPath.parent_path() / candidate).lexically_normal() : canonicalPath;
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

                if (mesh.HasTangentsAndBitangents() && mesh.HasNormals())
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

        bool ReadNativeMaterials(
            std::ifstream& file,
            const std::filesystem::path& sourcePath,
            std::uint64_t materialCount,
            std::vector<ImportedMaterial>& outMaterials,
            std::string& outError)
        {
            std::uint64_t serializedStringBytes = 0;
            auto readSerializedString = [&](std::string& value)
            {
                if (!ReadString(file, value)
                    || value.size() > kMaxSerializedStringBytes
                    || serializedStringBytes > kMaxNativeModelPayloadBytes - value.size())
                {
                    return false;
                }

                serializedStringBytes += value.size();
                return true;
            };
            auto readSerializedPath = [&](std::filesystem::path& path)
            {
                std::string value;
                if (!readSerializedString(value))
                {
                    return false;
                }

                path = std::filesystem::path(std::move(value));
                return true;
            };

            outMaterials.resize(static_cast<std::size_t>(materialCount));
            for (ImportedMaterial& material : outMaterials)
            {
                if (!readSerializedString(material.name))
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
                    || !readSerializedPath(material.textures.baseColor)
                    || !readSerializedPath(material.textures.normal)
                    || !readSerializedPath(material.textures.metallic)
                    || !readSerializedPath(material.textures.roughness)
                    || !readSerializedPath(material.textures.specular))
                {
                    outError = "Corrupt native mesh material: " + sourcePath.generic_string();
                    return false;
                }
            }

            return true;
        }

        bool ReadNativeHeader(
            std::ifstream& file,
            const std::filesystem::path& sourcePath,
            std::uint64_t& outMaterialCount,
            std::uint64_t& outSubmeshCount,
            std::string& outError)
        {
            if (!ReadU64(file, outMaterialCount) || !ReadU64(file, outSubmeshCount)
                || outMaterialCount > kMaxNativeMaterialCount || outSubmeshCount > kMaxNativeSubmeshCount)
            {
                outError = "Corrupt native mesh header: " + sourcePath.generic_string();
                return false;
            }
            return true;
        }

        bool IsFiniteVertex(const ImportedVertex& vertex)
        {
            for (const float value : vertex.position)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
            for (const float value : vertex.normal)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
            for (const float value : vertex.tangent)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
            for (const float value : vertex.uv)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
            return true;
        }

        bool IsFiniteMaterial(const ImportedMaterial& material)
        {
            for (const float value : material.baseColorFactor)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
            return std::isfinite(material.metallicFactor)
                && std::isfinite(material.roughnessFactor)
                && std::isfinite(material.specularFactor);
        }

        bool ValidateSerializedString(const std::string& value)
        {
            return value.size() <= kMaxSerializedStringBytes;
        }

        bool ValidateModel(const ImportedModel& model, const std::filesystem::path& sourcePath, std::string& outError)
        {
            if (model.materials.empty())
            {
                outError = "Mesh contains no materials: " + sourcePath.generic_string();
                return false;
            }
            if (model.materials.size() > kMaxNativeMaterialCount)
            {
                outError = "Mesh contains too many materials: " + sourcePath.generic_string();
                return false;
            }
            if (model.submeshes.empty())
            {
                outError = "Mesh contains no submeshes: " + sourcePath.generic_string();
                return false;
            }
            if (model.submeshes.size() > kMaxNativeSubmeshCount)
            {
                outError = "Mesh contains too many submeshes: " + sourcePath.generic_string();
                return false;
            }

            std::uint64_t serializedStringBytes = 0;
            auto addSerializedStringBytes = [&serializedStringBytes](std::string_view value)
            {
                if (value.size() > kMaxSerializedStringBytes
                    || serializedStringBytes > kMaxNativeModelPayloadBytes - value.size())
                {
                    return false;
                }
                serializedStringBytes += value.size();
                return true;
            };

            for (const ImportedMaterial& material : model.materials)
            {
                if (!IsFiniteMaterial(material)
                    || !addSerializedStringBytes(material.name)
                    || !addSerializedStringBytes(material.textures.baseColor.generic_string())
                    || !addSerializedStringBytes(material.textures.normal.generic_string())
                    || !addSerializedStringBytes(material.textures.metallic.generic_string())
                    || !addSerializedStringBytes(material.textures.roughness.generic_string())
                    || !addSerializedStringBytes(material.textures.specular.generic_string()))
                {
                    outError = "Mesh contains invalid material data: " + sourcePath.generic_string();
                    return false;
                }
            }

            std::uint64_t totalPayloadBytes = 0;
            for (const ImportedSubmesh& submesh : model.submeshes)
            {
                if (submesh.materialIndex >= model.materials.size())
                {
                    outError = "Mesh submesh references an invalid material: " + sourcePath.generic_string();
                    return false;
                }
                if (submesh.vertices.empty() || submesh.vertices.size() > kMaxNativeVertexCount)
                {
                    outError = "Mesh submesh has an invalid vertex count: " + sourcePath.generic_string();
                    return false;
                }
                if (submesh.indices.empty()
                    || submesh.indices.size() > kMaxNativeIndexCount
                    || (submesh.indices.size() % 3) != 0)
                {
                    outError = "Mesh submesh does not contain a valid triangle index buffer: "
                        + sourcePath.generic_string();
                    return false;
                }

                const std::uint64_t vertexBytes = static_cast<std::uint64_t>(submesh.vertices.size())
                    * static_cast<std::uint64_t>(sizeof(ImportedVertex));
                const std::uint64_t indexBytes = static_cast<std::uint64_t>(submesh.indices.size())
                    * static_cast<std::uint64_t>(sizeof(std::uint32_t));
                if (vertexBytes > kMaxNativeSubmeshPayloadBytes
                    || indexBytes > kMaxNativeSubmeshPayloadBytes
                    || vertexBytes > kMaxNativeSubmeshPayloadBytes - indexBytes
                    || vertexBytes + indexBytes > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()))
                {
                    outError = "Mesh submesh payload is too large: " + sourcePath.generic_string();
                    return false;
                }
                if (totalPayloadBytes > kMaxNativeModelPayloadBytes - (vertexBytes + indexBytes))
                {
                    outError = "Mesh model payload is too large: " + sourcePath.generic_string();
                    return false;
                }
                totalPayloadBytes += vertexBytes + indexBytes;

                for (const ImportedVertex& vertex : submesh.vertices)
                {
                    if (!IsFiniteVertex(vertex))
                    {
                        outError = "Mesh contains a non-finite vertex: " + sourcePath.generic_string();
                        return false;
                    }
                }
                for (const std::uint32_t index : submesh.indices)
                {
                    if (static_cast<std::size_t>(index) >= submesh.vertices.size())
                    {
                        outError = "Mesh submesh contains an out-of-range index: " + sourcePath.generic_string();
                        return false;
                    }
                }
            }

            return true;
        }

        bool LoadOptimizedNativeModel(std::ifstream& file, const std::filesystem::path& sourcePath, ImportedModel& outModel, std::string& outError)
        {
            ImportedModel model{};
            std::uint64_t materialCount = 0;
            std::uint64_t submeshCount = 0;
            if (!ReadNativeHeader(file, sourcePath, materialCount, submeshCount, outError)
                || !ReadNativeMaterials(file, sourcePath, materialCount, model.materials, outError))
            {
                return false;
            }

            std::error_code fileSizeError;
            const std::uintmax_t sourceFileSize = std::filesystem::file_size(sourcePath, fileSizeError);
            const bool sourceFileSizeKnown = !fileSizeError;
            std::uint64_t totalPayloadBytes = 0;

            model.submeshes.resize(static_cast<std::size_t>(submeshCount));
            for (ImportedSubmesh& submesh : model.submeshes)
            {
                std::uint64_t vertexCount = 0;
                std::uint64_t indexCount = 0;
                std::uint64_t materialIndex = 0;
                std::uint32_t vertexStride = 0;
                std::uint32_t indexStride = 0;
                if (!ReadU64(file, materialIndex)
                    || !ReadU64(file, vertexCount)
                    || !ReadU64(file, indexCount)
                    || !ReadU32(file, vertexStride)
                    || !ReadU32(file, indexStride)
                    || materialIndex >= materialCount
                    || vertexCount == 0
                    || vertexCount > kMaxNativeVertexCount
                    || indexCount == 0
                    || indexCount > kMaxNativeIndexCount
                    || (indexCount % 3) != 0
                    || vertexStride != sizeof(ImportedVertex)
                    || indexStride != sizeof(std::uint32_t))
                {
                    outError = "Corrupt optimized native mesh submesh: " + sourcePath.generic_string();
                    return false;
                }

                const std::uint64_t vertexBytes = vertexCount * static_cast<std::uint64_t>(sizeof(ImportedVertex));
                const std::uint64_t indexBytes = indexCount * static_cast<std::uint64_t>(sizeof(std::uint32_t));
                if ((vertexCount != 0 && vertexBytes / vertexCount != sizeof(ImportedVertex))
                    || (indexCount != 0 && indexBytes / indexCount != sizeof(std::uint32_t))
                    || vertexBytes > kMaxNativeSubmeshPayloadBytes
                    || indexBytes > kMaxNativeSubmeshPayloadBytes
                    || vertexBytes > kMaxNativeSubmeshPayloadBytes - indexBytes
                    || vertexBytes + indexBytes > kMaxNativeSubmeshPayloadBytes
                    || vertexBytes > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())
                    || indexBytes > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()))
                {
                    outError = "Optimized native mesh submesh is too large: " + sourcePath.generic_string();
                    return false;
                }

                const std::uint64_t submeshPayloadBytes = vertexBytes + indexBytes;
                if (totalPayloadBytes > kMaxNativeModelPayloadBytes - submeshPayloadBytes)
                {
                    outError = "Optimized native mesh model payload is too large: " + sourcePath.generic_string();
                    return false;
                }
                totalPayloadBytes += submeshPayloadBytes;

                const std::streampos payloadPosition = file.tellg();
                if (sourceFileSizeKnown
                    && (payloadPosition < std::streampos(0)
                        || static_cast<std::uintmax_t>(payloadPosition) > sourceFileSize
                        || vertexBytes + indexBytes > sourceFileSize - static_cast<std::uintmax_t>(payloadPosition)))
                {
                    outError = "Optimized native mesh payload is truncated: " + sourcePath.generic_string();
                    return false;
                }

                submesh.materialIndex = static_cast<std::size_t>(materialIndex);
                submesh.vertices.resize(static_cast<std::size_t>(vertexCount));
                submesh.indices.resize(static_cast<std::size_t>(indexCount));
                if (vertexBytes > 0)
                {
                    file.read(reinterpret_cast<char*>(submesh.vertices.data()), static_cast<std::streamsize>(vertexBytes));
                }
                if (indexBytes > 0)
                {
                    file.read(reinterpret_cast<char*>(submesh.indices.data()), static_cast<std::streamsize>(indexBytes));
                }
                if (!file)
                {
                    outError = "Corrupt optimized native mesh payload: " + sourcePath.generic_string();
                    return false;
                }
            }

            if (model.submeshes.empty())
            {
                outError = "Native mesh contains no submeshes.";
                return false;
            }

            if (!ValidateModel(model, sourcePath, outError))
            {
                return false;
            }

            outModel = std::move(model);
            return true;
        }

        bool LoadNativeModel(const std::filesystem::path& sourcePath, ImportedModel& outModel, std::string& outError)
        {
            std::error_code fileSizeError;
            const std::uintmax_t sourceFileSize = std::filesystem::file_size(sourcePath, fileSizeError);
            if (fileSizeError || sourceFileSize > kMaxNativeFileBytes)
            {
                outError = "Native mesh file is missing or too large: " + sourcePath.generic_string();
                return false;
            }

            std::ifstream file(sourcePath, std::ios::binary);
            if (!file)
            {
                outError = "Failed to open native mesh: " + sourcePath.generic_string();
                return false;
            }

            char magic[8]{};
            file.read(magic, sizeof(magic));
            if (!file)
            {
                outError = "Invalid native mesh: " + sourcePath.generic_string();
                return false;
            }

            if (std::memcmp(magic, kNativeMeshMagic, sizeof(kNativeMeshMagic)) == 0)
            {
                return LoadOptimizedNativeModel(file, sourcePath, outModel, outError);
            }

            outError = "Unsupported native mesh format: " + sourcePath.generic_string();
            return false;
        }
    }

    bool LoadModel(const std::filesystem::path& sourcePath, ImportedModel& outModel, std::string& outError)
    {
        outModel = {};
        outError.clear();

        NEO_LOG_INFOF("Mesh", "Loading mesh: %s.", sourcePath.generic_string().c_str());

        try
        {
            if (IsNativeMeshPath(sourcePath))
            {
                const bool loaded = LoadNativeModel(sourcePath, outModel, outError);
                if (loaded)
                {
                    NEO_LOG_INFOF("Mesh", "Loaded native mesh: %s (materials=%zu submeshes=%zu).", sourcePath.generic_string().c_str(), outModel.materials.size(), outModel.submeshes.size());
                }
                else
                {
                    NEO_LOG_ERRORF("Mesh", "Native mesh load failed: %s. Error=%s.", sourcePath.generic_string().c_str(), outError.c_str());
                }
                return loaded;
            }

            std::error_code sourceError;
            if (!std::filesystem::is_regular_file(sourcePath, sourceError) || sourceError)
            {
                outError = "Mesh source is not a regular file: " + sourcePath.generic_string();
                NEO_LOG_ERROR("Mesh", outError);
                return false;
            }
            const std::uintmax_t sourceFileSize = std::filesystem::file_size(sourcePath, sourceError);
            if (sourceError || sourceFileSize > kMaxNativeFileBytes)
            {
                outError = "Mesh source file is too large: " + sourcePath.generic_string();
                NEO_LOG_ERROR("Mesh", outError);
                return false;
            }

            Assimp::Importer importer;
            const aiScene* scene = importer.ReadFile(sourcePath.string(), kImportFlags);
            if (scene == nullptr || scene->mRootNode == nullptr)
            {
                outError = importer.GetErrorString();
                NEO_LOG_ERRORF("Mesh", "Assimp could not import %s: %s.", sourcePath.generic_string().c_str(), outError.c_str());
                return false;
            }

            if (scene->mNumMaterials == 0
                || scene->mMaterials == nullptr
                || scene->mNumMaterials > kMaxNativeMaterialCount
                || scene->mNumMeshes == 0
                || scene->mMeshes == nullptr
                || scene->mNumMeshes > kMaxNativeSubmeshCount)
            {
                outError = "Imported scene contains too many materials or meshes.";
                NEO_LOG_ERROR("Mesh", outError);
                return false;
            }

            outModel.materials.reserve(scene->mNumMaterials);
            outModel.submeshes.reserve(scene->mNumMeshes);

            for (unsigned int materialIndex = 0; materialIndex < scene->mNumMaterials; ++materialIndex)
            {
                if (scene->mMaterials[materialIndex] == nullptr)
                {
                    outError = "Imported scene contains a null material.";
                    NEO_LOG_ERROR("Mesh", outError);
                    return false;
                }
                outModel.materials.push_back(ConvertMaterial(*scene->mMaterials[materialIndex], sourcePath));
            }

            for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex)
            {
                const aiMesh* mesh = scene->mMeshes[meshIndex];
                if (mesh == nullptr || mesh->mNumVertices == 0 || mesh->mNumFaces == 0)
                {
                    continue;
                }

                if (mesh->mNumVertices > kMaxNativeVertexCount
                    || mesh->mNumFaces > kMaxNativeIndexCount / 3u
                    || mesh->mVertices == nullptr
                    || mesh->mFaces == nullptr
                    || mesh->mMaterialIndex >= scene->mNumMaterials
                    || (mesh->HasNormals() && mesh->mNormals == nullptr)
                    || (mesh->HasTangentsAndBitangents() && (mesh->mTangents == nullptr || mesh->mBitangents == nullptr)))
                {
                    outError = "Imported scene contains an invalid or oversized mesh.";
                    NEO_LOG_ERROR("Mesh", outError);
                    return false;
                }

                if (mesh->HasTextureCoords(0) && mesh->mTextureCoords[0] == nullptr)
                {
                    outError = "Imported scene contains an invalid texture coordinate channel.";
                    NEO_LOG_ERROR("Mesh", outError);
                    return false;
                }
                for (unsigned int faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex)
                {
                    const aiFace& face = mesh->mFaces[faceIndex];
                    if (face.mNumIndices != 3 || face.mIndices == nullptr)
                    {
                        outError = "Imported scene contains a non-triangle or invalid face.";
                        NEO_LOG_ERROR("Mesh", outError);
                        return false;
                    }
                }

                outModel.submeshes.push_back(ConvertMesh(*mesh));
            }

            if (outModel.submeshes.empty())
            {
                outError = "Imported scene contains no triangle meshes.";
                NEO_LOG_ERROR("Mesh", outError);
                return false;
            }

            const bool valid = ValidateModel(outModel, sourcePath, outError);
            if (valid)
            {
                NEO_LOG_INFOF("Mesh", "Imported mesh successfully: %s (materials=%zu submeshes=%zu).", sourcePath.generic_string().c_str(), outModel.materials.size(), outModel.submeshes.size());
            }
            else
            {
                NEO_LOG_ERRORF("Mesh", "Imported mesh validation failed: %s. Error=%s.", sourcePath.generic_string().c_str(), outError.c_str());
            }
            return valid;
        }
        catch (const std::exception& exception)
        {
            outModel = {};
            outError = std::string("Mesh import failed: ") + exception.what();
            NEO_LOG_ERROR("Mesh", outError);
            return false;
        }
        catch (...)
        {
            outModel = {};
            outError = "Mesh import failed with an unknown error.";
            NEO_LOG_ERROR("Mesh", outError);
            return false;
        }
    }

    bool SaveNativeModel(const std::filesystem::path& destinationPath, const ImportedModel& model, std::string& outError)
    {
        NEO_LOG_INFOF("Mesh", "Saving native mesh: %s.", destinationPath.generic_string().c_str());
        if (!ValidateModel(model, destinationPath, outError))
        {
            NEO_LOG_ERRORF("Mesh", "Native mesh validation failed before save: %s.", outError.c_str());
            return false;
        }

        std::ofstream file(destinationPath, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            outError = "Failed to create native mesh: " + destinationPath.generic_string();
            NEO_LOG_ERROR("Mesh", outError);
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
            WriteU32(file, static_cast<std::uint32_t>(sizeof(ImportedVertex)));
            WriteU32(file, static_cast<std::uint32_t>(sizeof(std::uint32_t)));
            if (!submesh.vertices.empty())
            {
                file.write(
                    reinterpret_cast<const char*>(submesh.vertices.data()),
                    static_cast<std::streamsize>(submesh.vertices.size() * sizeof(ImportedVertex)));
            }
            if (!submesh.indices.empty())
            {
                file.write(
                    reinterpret_cast<const char*>(submesh.indices.data()),
                    static_cast<std::streamsize>(submesh.indices.size() * sizeof(std::uint32_t)));
            }
        }

        if (!file)
        {
            outError = "Failed while writing native mesh: " + destinationPath.generic_string();
            NEO_LOG_ERROR("Mesh", outError);
            return false;
        }

        NEO_LOG_INFOF("Mesh", "Native mesh saved: %s.", destinationPath.generic_string().c_str());
        return true;
    }

    bool ConvertToNativeModel(const std::filesystem::path& sourcePath, const std::filesystem::path& destinationPath, std::string& outError)
    {
        NEO_LOG_INFOF("Mesh", "Converting mesh %s -> %s.", sourcePath.generic_string().c_str(), destinationPath.generic_string().c_str());
        ImportedModel model;
        if (!LoadModel(sourcePath, model, outError))
        {
            NEO_LOG_ERROR("Mesh", outError);
            return false;
        }

        const bool converted = SaveNativeModel(destinationPath, model, outError);
        if (!converted)
        {
            NEO_LOG_ERROR("Mesh", outError);
        }
        return converted;
    }

    bool IsOptimizedNativeModel(const std::filesystem::path& sourcePath)
    {
        std::ifstream file(sourcePath, std::ios::binary);
        if (!file)
        {
            return false;
        }

        char magic[8]{};
        file.read(magic, sizeof(magic));
        return file && std::memcmp(magic, kNativeMeshMagic, sizeof(kNativeMeshMagic)) == 0;
    }

    std::vector<std::filesystem::path> CollectReferencedTexturePaths(const std::filesystem::path& sourcePath, std::string& outError)
    {
        NEO_LOG_DEBUGF("Mesh", "Collecting referenced textures from mesh: %s.", sourcePath.generic_string().c_str());
        ImportedModel model;
        if (!LoadModel(sourcePath, model, outError))
        {
            NEO_LOG_ERROR("Mesh", outError);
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

        NEO_LOG_DEBUGF("Mesh", "Collected %zu referenced texture(s) from %s.", dependencies.size(), sourcePath.generic_string().c_str());
        return dependencies;
    }
}
