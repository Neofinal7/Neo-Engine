#include "neo/assets/MeshImporter.h"

#include <algorithm>
#include <string>

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/material.h>

namespace Neo::Assets
{
    namespace
    {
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
    }

    bool LoadModel(const std::filesystem::path& sourcePath, ImportedModel& outModel, std::string& outError)
    {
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
