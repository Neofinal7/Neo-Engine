        void EnsureDefaultTextures()
        {
            if (defaultWhiteTexture_.Get() != nullptr
                && defaultBlackTexture_.Get() != nullptr
                && defaultNormalTexture_.Get() != nullptr)
            {
                return;
            }

            CreateSolidColorTexture({ 255, 255, 255, 255 }, defaultWhiteTexture_, defaultWhiteTextureSrvCpu_, defaultWhiteTextureSrv_, true);
            CreateSolidColorTexture({ 0, 0, 0, 255 }, defaultBlackTexture_, defaultBlackTextureSrvCpu_, defaultBlackTextureSrv_, false);
            CreateSolidColorTexture({ 128, 128, 255, 255 }, defaultNormalTexture_, defaultNormalTextureSrvCpu_, defaultNormalTextureSrv_, false);
            RegisterSceneDependencyChange();
        }

        bool CreateBufferResource(
            const void* sourceData,
            UINT64 sizeBytes,
            D3D12_RESOURCE_STATES finalState,
            ComPtr<ID3D12Resource>& outResource)
        {
            if (sourceData == nullptr || sizeBytes == 0)
            {
                return false;
            }

            D3D12_HEAP_PROPERTIES defaultHeap{};
            defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC defaultDesc{};
            defaultDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            defaultDesc.Width = sizeBytes;
            defaultDesc.Height = 1;
            defaultDesc.DepthOrArraySize = 1;
            defaultDesc.MipLevels = 1;
            defaultDesc.SampleDesc.Count = 1;
            defaultDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &defaultHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &defaultDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&outResource)),
                "Failed to create GPU buffer.");

            D3D12_HEAP_PROPERTIES uploadHeap{};
            uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

            ComPtr<ID3D12Resource> uploadResource;
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &uploadHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &defaultDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(&uploadResource)),
                "Failed to create upload buffer.");

            std::uint8_t* mapped = nullptr;
            ThrowIfFailed(uploadResource->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Failed to map upload buffer.");
            std::memcpy(mapped, sourceData, static_cast<std::size_t>(sizeBytes));
            uploadResource->Unmap(0, nullptr);

            commandList_->CopyBufferRegion(outResource.Get(), 0, uploadResource.Get(), 0, sizeBytes);
            const D3D12_RESOURCE_BARRIER barrier = TransitionBarrier(outResource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
            commandList_->ResourceBarrier(1, &barrier);
            frameUploadGarbage_[frameIndex_].push_back(uploadResource);
            return true;
        }

        void EnsureBuiltInMeshes()
        {
            if (cubeMesh_.indexCount > 0)
            {
                return;
            }

            static constexpr std::array<std::array<float, 2>, 4> faceUvs
            {
                std::array<float, 2>{ 0.0f, 1.0f },
                std::array<float, 2>{ 0.0f, 0.0f },
                std::array<float, 2>{ 1.0f, 0.0f },
                std::array<float, 2>{ 1.0f, 1.0f }
            };

            static constexpr std::array<Vec3f, 6> faceTangents
            {
                Vec3f{ 1.0f, 0.0f, 0.0f },
                Vec3f{ -1.0f, 0.0f, 0.0f },
                Vec3f{ 0.0f, 0.0f, 1.0f },
                Vec3f{ 0.0f, 0.0f, -1.0f },
                Vec3f{ 1.0f, 0.0f, 0.0f },
                Vec3f{ 1.0f, 0.0f, 0.0f }
            };

            std::vector<GpuMeshVertex> vertices;
            std::vector<std::uint32_t> indices;
            vertices.reserve(24);
            indices.reserve(36);

            cubeMeshBounds_ = Bounds3f{};
            for (std::size_t faceIndex = 0; faceIndex < kCubeFaces.size(); ++faceIndex)
            {
                const auto& face = kCubeFaces[faceIndex];
                const Vec3f faceNormal = kCubeFaceNormals[faceIndex];
                const Vec3f faceTangent = faceTangents[faceIndex];
                const std::uint32_t baseVertex = static_cast<std::uint32_t>(vertices.size());

                for (std::size_t cornerIndex = 0; cornerIndex < face.size(); ++cornerIndex)
                {
                    const Vec3f position = kUnitCubeCorners[static_cast<std::size_t>(face[cornerIndex])];
                    ExpandBounds(cubeMeshBounds_, position);

                    GpuMeshVertex vertex{};
                    vertex.position = { position.x, position.y, position.z };
                    vertex.normal = { faceNormal.x, faceNormal.y, faceNormal.z };
                    vertex.tangent = { faceTangent.x, faceTangent.y, faceTangent.z, 1.0f };
                    vertex.uv = faceUvs[cornerIndex];
                    vertices.push_back(vertex);
                }

                indices.push_back(baseVertex + 0);
                indices.push_back(baseVertex + 1);
                indices.push_back(baseVertex + 2);
                indices.push_back(baseVertex + 0);
                indices.push_back(baseVertex + 2);
                indices.push_back(baseVertex + 3);
            }

            CreateBufferResource(vertices.data(), static_cast<UINT64>(vertices.size()) * sizeof(GpuMeshVertex), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, cubeMesh_.vertexBuffer);
            CreateBufferResource(indices.data(), static_cast<UINT64>(indices.size()) * sizeof(std::uint32_t), D3D12_RESOURCE_STATE_INDEX_BUFFER, cubeMesh_.indexBuffer);
            cubeMesh_.vertexBufferView.BufferLocation = cubeMesh_.vertexBuffer->GetGPUVirtualAddress();
            cubeMesh_.vertexBufferView.StrideInBytes = sizeof(GpuMeshVertex);
            cubeMesh_.vertexBufferView.SizeInBytes = static_cast<UINT>(vertices.size() * sizeof(GpuMeshVertex));
            cubeMesh_.indexBufferView.BufferLocation = cubeMesh_.indexBuffer->GetGPUVirtualAddress();
            cubeMesh_.indexBufferView.Format = DXGI_FORMAT_R32_UINT;
            cubeMesh_.indexBufferView.SizeInBytes = static_cast<UINT>(indices.size() * sizeof(std::uint32_t));
            cubeMesh_.indexCount = static_cast<UINT>(indices.size());
            cubeMesh_.materialIndex = 0;
            cubeMesh_.localBounds = cubeMeshBounds_;
            RegisterSceneDependencyChange();
        }

        std::filesystem::path ResolveImportedTexturePath(
            const std::filesystem::path& contentRoot,
            const std::filesystem::path& meshPath,
            const std::filesystem::path& candidate) const
        {
            if (candidate.empty())
            {
                return {};
            }

            std::error_code ec;
            if (std::filesystem::exists(candidate, ec) && !ec)
            {
                return candidate.lexically_normal();
            }

            const std::filesystem::path meshSibling = meshPath.parent_path() / candidate;
            ec.clear();
            if (std::filesystem::exists(meshSibling, ec) && !ec)
            {
                return meshSibling.lexically_normal();
            }

            const std::filesystem::path meshSiblingByFileName = meshPath.parent_path() / candidate.filename();
            ec.clear();
            if (std::filesystem::exists(meshSiblingByFileName, ec) && !ec)
            {
                return meshSiblingByFileName.lexically_normal();
            }

            const std::filesystem::path contentCandidate = contentRoot / candidate.filename();
            ec.clear();
            if (!contentRoot.empty() && std::filesystem::exists(contentCandidate, ec) && !ec)
            {
                return contentCandidate.lexically_normal();
            }

            return {};
        }

        bool EnsureTextureLoaded(const std::filesystem::path& texturePath, bool srgb)
        {
            if (texturePath.empty())
            {
                return false;
            }

            const std::filesystem::path loadPath = ResolveOptimizedTexturePath(texturePath);

            const std::string key = NormalizeAssetKey(loadPath) + (srgb ? "|srgb" : "|linear");
            TextureCacheEntry& entry = textureCache_[key];
            if (entry.loaded
                && entry.hasTimestamp
                && !entry.dirty)
            {
                entry.lastUsedFrame = textureStreamingFrame_;
                entry.lastUsedTickMs = textureStreamingTickMs_;
                return true;
            }
            if (!entry.dirty && !entry.loaded)
            {
                return false;
            }

            std::error_code ec;
            const std::filesystem::file_time_type lastWriteTime = std::filesystem::last_write_time(loadPath, ec);
            if (ec)
            {
                entry.dirty = false;
                entry.error = "Failed to stat texture: " + loadPath.generic_string();
                return false;
            }

            if (entry.loaded && entry.hasTimestamp && entry.lastWriteTime == lastWriteTime)
            {
                entry.lastUsedFrame = textureStreamingFrame_;
                entry.lastUsedTickMs = textureStreamingTickMs_;
                entry.lastValidatedFrame = textureStreamingTickMs_;
                entry.dirty = false;
                return true;
            }

            std::vector<std::uint8_t> pixels;
            UINT width = 0;
            UINT height = 0;
            std::string errorMessage;

            if (!entry.descriptorAllocated)
            {
                sceneDescriptorAllocator_.Allocate(&entry.srvCpu, &entry.srvGpu);
                entry.descriptorAllocated = true;
            }

            static constexpr std::array<std::string_view, 1> kDdsExtension{ ".dds" };
            if (PathExtensionIsAny(loadPath, kDdsExtension))
            {
                DdsTextureData ddsTexture;
                if (!LoadDdsDxt1(loadPath, srgb, ddsTexture, errorMessage)
                    || !CreateCompressedTexture(ddsTexture, entry.resource, entry.srvCpu, errorMessage))
                {
                    entry.loaded = false;
                    entry.dirty = false;
                    entry.error = errorMessage;
                    return false;
                }
                width = ddsTexture.width;
                height = ddsTexture.height;
                entry.mipCount = static_cast<UINT>(ddsTexture.mips.size());
                entry.format = ddsTexture.format;
                entry.estimatedBytes = 0;
                for (const DdsTextureData::Mip& mip : ddsTexture.mips)
                {
                    entry.estimatedBytes += static_cast<std::uint64_t>(mip.blocks.size());
                }
            }
            else if (!LoadImageRgba8(loadPath, pixels, width, height, errorMessage)
                || !CreateTextureFromPixels(pixels.data(), width, height, srgb, entry.resource, entry.srvCpu, errorMessage))
            {
                ReleaseTextureCacheEntryAllocation(entry);
                entry.loaded = false;
                entry.dirty = false;
                entry.error = errorMessage;
                return false;
            }
            else
            {
                entry.mipCount = 1;
                entry.format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
                entry.estimatedBytes = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ull;
            }

            entry.absolutePath = loadPath;
            entry.lastWriteTime = lastWriteTime;
            entry.hasTimestamp = true;
            entry.loaded = true;
            entry.width = width;
            entry.height = height;
            entry.lastUsedFrame = textureStreamingFrame_;
            entry.lastUsedTickMs = textureStreamingTickMs_;
            entry.lastValidatedFrame = textureStreamingTickMs_;
            entry.dirty = false;
            entry.srgb = srgb;
            entry.error.clear();
            textureAssetValidationDirty_ = false;
            RegisterSceneDependencyChange();
            return true;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE DefaultTextureForSemantic(TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
            case TextureSemantic::Roughness:
            case TextureSemantic::Specular:
                return defaultWhiteTextureSrv_;
            case TextureSemantic::Normal:
                return defaultNormalTextureSrv_;
            case TextureSemantic::Metallic:
            default:
                return defaultBlackTextureSrv_;
            }
        }

        const std::string& MaterialTexturePathForSemantic(const MaterialState& material, TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                return material.baseColorTexture;
            case TextureSemantic::Normal:
                return material.normalTexture;
            case TextureSemantic::Metallic:
                return material.metallicTexture;
            case TextureSemantic::Roughness:
                return material.roughnessTexture;
            case TextureSemantic::Specular:
            default:
                return material.specularTexture;
            }
        }

        D3D12_GPU_DESCRIPTOR_HANDLE ResolveMaterialTexture(
            const std::filesystem::path& contentRoot,
            const std::filesystem::path& meshPath,
            const CachedMeshMaterial* material,
            TextureSemantic semantic,
            bool srgb)
        {
            if (material == nullptr)
            {
                return DefaultTextureForSemantic(semantic);
            }

            std::filesystem::path candidate;
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                candidate = material->baseColorTexture;
                break;
            case TextureSemantic::Normal:
                candidate = material->normalTexture;
                break;
            case TextureSemantic::Metallic:
                candidate = material->metallicTexture;
                break;
            case TextureSemantic::Roughness:
                candidate = material->roughnessTexture;
                break;
            case TextureSemantic::Specular:
                candidate = material->specularTexture;
                break;
            }

            const std::filesystem::path resolvedPath = ResolveImportedTexturePath(contentRoot, meshPath, candidate);
            if (resolvedPath.empty() || !EnsureTextureLoaded(resolvedPath, srgb))
            {
                return DefaultTextureForSemantic(semantic);
            }

            const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(resolvedPath);
            const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
            const auto it = textureCache_.find(key);
            if (it == textureCache_.end())
            {
                return DefaultTextureForSemantic(semantic);
            }

            return it->second.srvGpu;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE ResolveExplicitMaterialTexture(
            const std::filesystem::path& contentRoot,
            const MaterialState& material,
            TextureSemantic semantic,
            bool srgb)
        {
            const std::string& texturePath = MaterialTexturePathForSemantic(material, semantic);
            if (texturePath.empty())
            {
                return {};
            }

            const std::filesystem::path resolvedPath = ResolveProjectAssetPath(contentRoot, texturePath);
            if (resolvedPath.empty() || !EnsureTextureLoaded(resolvedPath, srgb))
            {
                return {};
            }

            const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(resolvedPath);
            const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
            const auto it = textureCache_.find(key);
            return it != textureCache_.end() ? it->second.srvGpu : D3D12_GPU_DESCRIPTOR_HANDLE{};
        }

        D3D12_GPU_DESCRIPTOR_HANDLE ResolveNodeTexture(
            const std::filesystem::path& contentRoot,
            const std::filesystem::path& meshPath,
            const CachedMeshMaterial* meshMaterial,
            const MaterialState& material,
            TextureSemantic semantic,
            bool srgb)
        {
            if (!material.shaderPath.empty())
            {
                D3D12_GPU_DESCRIPTOR_HANDLE shaderHandle = ResolveShaderTextureOverride(contentRoot, material.shaderPath, semantic, srgb);
                if (shaderHandle.ptr != 0)
                {
                    return shaderHandle;
                }

                return DefaultTextureForSemantic(semantic);
            }

            D3D12_GPU_DESCRIPTOR_HANDLE handle = ResolveExplicitMaterialTexture(contentRoot, material, semantic, srgb);
            if (handle.ptr != 0)
            {
                return handle;
            }

            if (meshMaterial != nullptr)
            {
                return ResolveMaterialTexture(contentRoot, meshPath, meshMaterial, semantic, srgb);
            }

            return DefaultTextureForSemantic(semantic);
        }

        const char* TextureSemanticSearchNeedle(TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                return "basecolor";
            case TextureSemantic::Normal:
                return "normal";
            case TextureSemantic::Metallic:
                return "metal";
            case TextureSemantic::Roughness:
                return "rough";
            case TextureSemantic::Specular:
                return "specular";
            default:
                return "";
            }
        }

        std::string MaterialTextureFolderNameFromShader(const std::string& shaderPath) const
        {
            std::string stem = std::filesystem::path(shaderPath).stem().generic_string();
            const std::string lowered = ToLowerAsciiCopy(stem);
            if (lowered.rfind("m_", 0) == 0 && stem.size() > 2)
            {
                stem = stem.substr(2);
            }
            else if (lowered.rfind("mat_", 0) == 0 && stem.size() > 4)
            {
                stem = stem.substr(4);
            }
            return stem;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE ResolveShaderTextureOverride(
            const std::filesystem::path& contentRoot,
            const std::string& shaderPath,
            TextureSemantic semantic,
            bool srgb)
        {
            if (contentRoot.empty() || shaderPath.empty())
            {
                return {};
            }

            const std::string textureFolderName = MaterialTextureFolderNameFromShader(shaderPath);
            if (textureFolderName.empty())
            {
                return {};
            }

            const std::filesystem::path textureDirectory = contentRoot / "Textures" / textureFolderName;
            const std::string needle = TextureSemanticSearchNeedle(semantic);
            if (needle.empty())
            {
                return {};
            }

            constexpr std::uint64_t kOverrideValidationIntervalMs = 1000u;
            const std::string overrideCacheKey = NormalizeAssetKey(textureDirectory) + "|" + needle;
            auto overrideCacheIt = shaderTextureOverrideCache_.find(overrideCacheKey);
            if (overrideCacheIt != shaderTextureOverrideCache_.end()
                && overrideCacheIt->second.lastValidatedFrame + kOverrideValidationIntervalMs > textureStreamingTickMs_)
            {
                if (!overrideCacheIt->second.found)
                {
                    return {};
                }

                // The override cache confirmed this path is valid within the current
                // validation window. The texture is already resident â€” look it up
                // directly rather than calling EnsureTextureLoaded (which would stat
                // the file again, defeating the purpose of the validation window).
                const std::filesystem::path& cachedPath = overrideCacheIt->second.resolvedPath;
                const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(cachedPath);
                const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
                const auto cacheIt = textureCache_.find(key);
                if (cacheIt != textureCache_.end() && cacheIt->second.loaded)
                {
                    return cacheIt->second.srvGpu;
                }
                // Texture was evicted from the streaming cache; fall through to
                // re-resolve so it gets reloaded this frame.
            }

            std::error_code ec;
            if (!std::filesystem::exists(textureDirectory, ec) || !std::filesystem::is_directory(textureDirectory, ec))
            {
                shaderTextureOverrideCache_[overrideCacheKey] = ShaderTextureOverrideCacheEntry{ {}, {}, false, false, textureStreamingTickMs_ };
                return {};
            }

            ec.clear();
            std::filesystem::file_time_type directoryWriteTime = std::filesystem::last_write_time(textureDirectory, ec);
            const bool hasDirectoryTimestamp = !ec;
            if (ec)
            {
                ec.clear();
            }

            if (overrideCacheIt != shaderTextureOverrideCache_.end()
                && overrideCacheIt->second.hasDirectoryTimestamp == hasDirectoryTimestamp
                && (!hasDirectoryTimestamp || overrideCacheIt->second.directoryWriteTime == directoryWriteTime))
            {
                overrideCacheIt->second.lastValidatedFrame = textureStreamingTickMs_;
                if (!overrideCacheIt->second.found)
                {
                    return {};
                }

                // Directory has not changed â€” texture path is still valid. Look up
                // directly in the texture cache instead of calling EnsureTextureLoaded.
                const std::filesystem::path& cachedPath = overrideCacheIt->second.resolvedPath;
                const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(cachedPath);
                const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
                const auto cacheIt = textureCache_.find(key);
                if (cacheIt != textureCache_.end() && cacheIt->second.loaded)
                {
                    return cacheIt->second.srvGpu;
                }
                // Texture evicted; fall through to reload it.
                if (!EnsureTextureLoaded(cachedPath, srgb))
                {
                    return {};
                }
                const auto reloadedIt = textureCache_.find(key);
                return reloadedIt != textureCache_.end() ? reloadedIt->second.srvGpu : D3D12_GPU_DESCRIPTOR_HANDLE{};
            }

            std::vector<std::filesystem::path> candidates;
            for (std::filesystem::directory_iterator it(textureDirectory, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                const std::filesystem::directory_entry& entry = *it;
                if (!entry.is_regular_file(ec) || ec)
                {
                    ec.clear();
                    continue;
                }

                const std::string extension = ToLowerAsciiCopy(entry.path().extension().generic_string());
                if (extension != ".png" && extension != ".jpg" && extension != ".jpeg" && extension != ".tga" && extension != ".dds")
                {
                    continue;
                }

                const std::string fileName = ToLowerAsciiCopy(entry.path().filename().generic_string());
                if (fileName.find(needle) != std::string::npos)
                {
                    candidates.push_back(entry.path().lexically_normal());
                }
            }

            if (candidates.empty())
            {
                shaderTextureOverrideCache_[overrideCacheKey] = ShaderTextureOverrideCacheEntry{ {}, directoryWriteTime, hasDirectoryTimestamp, false, textureStreamingTickMs_ };
                return {};
            }

            std::sort(candidates.begin(), candidates.end());
            const std::filesystem::path& resolvedPath = candidates.front();
            shaderTextureOverrideCache_[overrideCacheKey] = ShaderTextureOverrideCacheEntry{ resolvedPath, directoryWriteTime, hasDirectoryTimestamp, true, textureStreamingTickMs_ };
            if (!EnsureTextureLoaded(resolvedPath, srgb))
            {
                return {};
            }

            const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(resolvedPath);
            const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
            const auto cacheIt = textureCache_.find(key);
            return cacheIt != textureCache_.end() ? cacheIt->second.srvGpu : D3D12_GPU_DESCRIPTOR_HANDLE{};
        }

        bool EnsureMeshLoaded(const std::filesystem::path& meshPath)
        {
            if (meshPath.empty())
            {
                return false;
            }

            // Same pattern as EnsureTextureLoaded: check the validation window before
            // touching the filesystem so we don't stat the file every frame.
            constexpr std::uint64_t kMeshValidationIntervalMs = 1000u;
            MeshCacheEntry& entry = meshCache_[NormalizeAssetKey(meshPath)];
            if (entry.loaded
                && entry.hasTimestamp
                && entry.lastValidatedFrame + kMeshValidationIntervalMs > textureStreamingTickMs_)
            {
                return true;
            }

            std::error_code ec;
            const std::filesystem::file_time_type lastWriteTime = std::filesystem::last_write_time(meshPath, ec);
            if (ec)
            {
                return false;
            }

            if (entry.loaded && entry.hasTimestamp && entry.lastWriteTime == lastWriteTime)
            {
                entry.lastValidatedFrame = textureStreamingTickMs_;
                return true;
            }

            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (!Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                entry.loaded = false;
                entry.error = errorMessage;
                return false;
            }

            entry.absolutePath = meshPath;
            entry.lastWriteTime = lastWriteTime;
            entry.hasTimestamp = true;
            entry.lastValidatedFrame = textureStreamingTickMs_;
            entry.error.clear();
            entry.loaded = true;
            entry.localBounds = Bounds3f{};
            entry.materials.clear();
            entry.submeshes.clear();
            entry.pickSubmeshes.clear();
            entry.selectionOutlinePoints.clear();
            entry.materials.reserve(importedModel.materials.size());
            entry.submeshes.reserve(importedModel.submeshes.size());
            entry.pickSubmeshes.reserve(importedModel.submeshes.size());
            entry.selectionOutlinePoints.reserve(kMaxSelectionMeshOutlinePoints);

            for (const Neo::Assets::ImportedMaterial& importedMaterial : importedModel.materials)
            {
                CachedMeshMaterial material{};
                material.baseColorTexture = importedMaterial.textures.baseColor;
                material.normalTexture = importedMaterial.textures.normal;
                material.metallicTexture = importedMaterial.textures.metallic;
                material.roughnessTexture = importedMaterial.textures.roughness;
                material.specularTexture = importedMaterial.textures.specular;
                entry.materials.push_back(std::move(material));
            }

            for (const Neo::Assets::ImportedSubmesh& importedSubmesh : importedModel.submeshes)
            {
                if (importedSubmesh.vertices.empty() || importedSubmesh.indices.empty())
                {
                    continue;
                }

                std::vector<std::uint32_t> indices = importedSubmesh.indices;

                GpuSubmesh gpuSubmesh{};
                gpuSubmesh.materialIndex = importedSubmesh.materialIndex;
                gpuSubmesh.localBounds = Bounds3f{};

                CpuPickSubmesh pickSubmesh{};
                pickSubmesh.positions.reserve(importedSubmesh.vertices.size());

                for (const Neo::Assets::ImportedVertex& importedVertex : importedSubmesh.vertices)
                {
                    const Vec3f position{ importedVertex.position[0], importedVertex.position[1], importedVertex.position[2] };
                    ExpandBounds(gpuSubmesh.localBounds, position);
                    ExpandBounds(pickSubmesh.localBounds, position);
                    ExpandBounds(entry.localBounds, position);
                    pickSubmesh.positions.push_back(position);
                }

                const std::size_t remainingOutlinePoints = kMaxSelectionMeshOutlinePoints > entry.selectionOutlinePoints.size()
                    ? kMaxSelectionMeshOutlinePoints - entry.selectionOutlinePoints.size()
                    : 0;
                if (remainingOutlinePoints > 0 && !importedSubmesh.vertices.empty())
                {
                    const std::size_t pointStride = std::max<std::size_t>(1, importedSubmesh.vertices.size() / remainingOutlinePoints);
                    for (std::size_t vertexIndex = 0;
                        vertexIndex < importedSubmesh.vertices.size() && entry.selectionOutlinePoints.size() < kMaxSelectionMeshOutlinePoints;
                        vertexIndex += pointStride)
                    {
                        const Neo::Assets::ImportedVertex& vertex = importedSubmesh.vertices[vertexIndex];
                        entry.selectionOutlinePoints.push_back(Vec3f{
                            vertex.position[0],
                            vertex.position[1],
                            vertex.position[2] });
                    }
                }

                CreateBufferResource(importedSubmesh.vertices.data(), static_cast<UINT64>(importedSubmesh.vertices.size()) * sizeof(Neo::Assets::ImportedVertex), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, gpuSubmesh.vertexBuffer);
                CreateBufferResource(indices.data(), static_cast<UINT64>(indices.size()) * sizeof(std::uint32_t), D3D12_RESOURCE_STATE_INDEX_BUFFER, gpuSubmesh.indexBuffer);
                gpuSubmesh.vertexBufferView.BufferLocation = gpuSubmesh.vertexBuffer->GetGPUVirtualAddress();
                gpuSubmesh.vertexBufferView.StrideInBytes = sizeof(Neo::Assets::ImportedVertex);
                gpuSubmesh.vertexBufferView.SizeInBytes = static_cast<UINT>(importedSubmesh.vertices.size() * sizeof(Neo::Assets::ImportedVertex));
                gpuSubmesh.indexBufferView.BufferLocation = gpuSubmesh.indexBuffer->GetGPUVirtualAddress();
                gpuSubmesh.indexBufferView.Format = DXGI_FORMAT_R32_UINT;
                gpuSubmesh.indexBufferView.SizeInBytes = static_cast<UINT>(indices.size() * sizeof(std::uint32_t));
                gpuSubmesh.indexCount = static_cast<UINT>(indices.size());
                pickSubmesh.indices = std::move(indices);
                entry.pickSubmeshes.push_back(std::move(pickSubmesh));
                entry.submeshes.push_back(std::move(gpuSubmesh));
            }

            RegisterSceneDependencyChange();
            return !entry.submeshes.empty();
        }

        std::string BuildMaterialPixelShaderSource(std::string_view userShaderSource) const
        {
            std::string upgradedUserShader(userShaderSource);
            auto replaceAll = [](std::string& text, std::string_view from, std::string_view to)
                {
                    std::size_t position = 0;
                    while ((position = text.find(from, position)) != std::string::npos)
                    {
                        text.replace(position, from.size(), to);
                        position += to.size();
                    }
                };

            // Keep existing material shaders usable when they still call `fooTexture.Sample(materialSampler, uv)`.
            replaceAll(upgradedUserShader, "baseColorTexture.Sample(materialSampler,", "SampleBaseColorTexture(");
            replaceAll(upgradedUserShader, "baseColorTexture.Sample(materialSampler, ", "SampleBaseColorTexture(");
            replaceAll(upgradedUserShader, "normalTexture.Sample(materialSampler,", "SampleNormalTexture(");
            replaceAll(upgradedUserShader, "normalTexture.Sample(materialSampler, ", "SampleNormalTexture(");
            replaceAll(upgradedUserShader, "metallicTexture.Sample(materialSampler,", "SampleMetallicTexture(");
            replaceAll(upgradedUserShader, "metallicTexture.Sample(materialSampler, ", "SampleMetallicTexture(");
            replaceAll(upgradedUserShader, "roughnessTexture.Sample(materialSampler,", "SampleRoughnessTexture(");
            replaceAll(upgradedUserShader, "roughnessTexture.Sample(materialSampler, ", "SampleRoughnessTexture(");
            replaceAll(upgradedUserShader, "specularTexture.Sample(materialSampler,", "SampleSpecularTexture(");
            replaceAll(upgradedUserShader, "specularTexture.Sample(materialSampler, ", "SampleSpecularTexture(");

            std::string source = R"(
cbuffer SceneFrameConstants : register(b0)
{
    float4x4 viewProj;
    float4 cameraPosition;
    float4x4 prevViewProj;
    float4 viewportSize;
    float4 postProcess;
};

cbuffer ObjectConstants : register(b1)
{
    float4x4 model;
    float4x4 prevModel;
    float4x4 normalMatrix;
    uint4 textureDescriptorIndices0;
    uint4 textureDescriptorIndices1;
};

Texture2D materialTextures[)";
            source += std::to_string(kBindlessTextureDescriptorCount);
            source += R"(] : register(t0);
SamplerState materialSampler : register(s0);

uint ClampTextureDescriptorIndex(uint index)
{
    return min(index, )";
            source += std::to_string(kBindlessTextureDescriptorCount - 1);
            source += R"(u);
}

float4 SampleMaterialTexture(uint descriptorIndex, float2 uv)
{
    return materialTextures[ClampTextureDescriptorIndex(descriptorIndex)].Sample(materialSampler, uv);
}

float4 SampleBaseColorTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.x, uv);
}

float4 SampleNormalTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.y, uv);
}

float4 SampleMetallicTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.z, uv);
}

float4 SampleRoughnessTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.w, uv);
}

float4 SampleSpecularTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices1.x, uv);
}

struct VSOutput
{
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float4 worldTangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 currentClipPosition : TEXCOORD4;
    float4 previousClipPosition : TEXCOORD5;
};

struct MaterialInput
{
    float3 worldPosition;
    float3 worldNormal;
    float3 worldTangent;
    float tangentSign;
    float2 uv;
};

struct MaterialSurface
{
    float3 baseColor;
    float3 normal;
    float roughness;
    float metallic;
    float specular;
};

float3x3 BuildTangentBasis(float3 normal, float3 tangent, float tangentSign)
{
    float3 safeTangent = normalize(tangent - normal * dot(normal, tangent));
    float3 bitangent = normalize(cross(normal, safeTangent)) * tangentSign;
    return float3x3(safeTangent, bitangent, normal);
}

MaterialSurface DefaultMaterialSurface(MaterialInput input)
{
    MaterialSurface surface;
    float4 baseColorSample = SampleBaseColorTexture(input.uv);
    float3 normalSample = SampleNormalTexture(input.uv).xyz * 2.0 - 1.0;
    float metallicSample = SampleMetallicTexture(input.uv).r;
    float roughnessSample = SampleRoughnessTexture(input.uv).r;
    float specularSample = SampleSpecularTexture(input.uv).r;

    float3x3 tangentBasis = BuildTangentBasis(normalize(input.worldNormal), normalize(input.worldTangent), input.tangentSign);
    surface.baseColor = baseColorSample.rgb;
    surface.normal = normalize(mul(normalSample, tangentBasis));
    surface.roughness = roughnessSample;
    surface.metallic = metallicSample;
    surface.specular = specularSample;
    return surface;
}

uint PackXY(float x)
{
    uint signbit = asuint(x) >> 31;
    x = clamp(abs(x / 32768.0), 0, asfloat(0x3BFFE000));
    return (f32tof16(x) + 8) >> 4 | signbit << 9;
}

uint PackZ(float x)
{
    uint signbit = asuint(x) >> 31;
    x = clamp(abs(x / 128.0), 0, asfloat(0x3BFFE000));
    return (f32tof16(x) + 2) >> 2 | signbit << 11;
}

uint PackVelocity(float3 velocity)
{
    return PackXY(velocity.x) | PackXY(velocity.y) << 10 | PackZ(velocity.z) << 20;
}

float LinearDepthFromClip(float4 clipPosition)
{
    const float depth = saturate(clipPosition.z / clipPosition.w);
    return 1.0 / (4999.0 * depth + 1.0);
}

float2 PixelFromClip(float4 clipPosition)
{
    const float2 ndc = clipPosition.xy / clipPosition.w;
    return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * viewportSize.xy;
}

)";
            source += upgradedUserShader;
            source += R"(

struct PSOutput
{
    float4 albedo : SV_Target0;
    float4 normalRoughness : SV_Target1;
    float4 material : SV_Target2;
    uint velocity : SV_Target3;
};

PSOutput main(VSOutput input)
{
    MaterialInput materialInput;
    materialInput.worldPosition = input.worldPosition;
    materialInput.worldNormal = normalize(input.worldNormal);
    materialInput.worldTangent = normalize(input.worldTangent.xyz);
    materialInput.tangentSign = input.worldTangent.w;
    materialInput.uv = input.uv;

    MaterialSurface surface = EvaluateMaterial(materialInput);
    surface.baseColor = saturate(surface.baseColor);
    surface.normal = normalize(surface.normal);
    surface.roughness = clamp(surface.roughness, 0.04, 1.0);
    surface.metallic = saturate(surface.metallic);
    surface.specular = saturate(surface.specular);

    PSOutput output;
    output.albedo = float4(surface.baseColor, 1.0);
    output.normalRoughness = float4(surface.normal * 0.5 + 0.5, surface.roughness);
    output.material = float4(surface.metallic, surface.specular, 0.0, 1.0);
    const float2 currentPixel = PixelFromClip(input.currentClipPosition);
    const float2 previousPixel = PixelFromClip(input.previousClipPosition);
    const float currentDepth = LinearDepthFromClip(input.currentClipPosition);
    const float previousDepth = LinearDepthFromClip(input.previousClipPosition);
    output.velocity = PackVelocity(float3(previousPixel - currentPixel, previousDepth - currentDepth));
    return output;
}
)";
            return source;
        }

        std::filesystem::path ResolveThirdPartyTaaShaderPath(const char* fileName) const
        {
            const std::filesystem::path relativePath = std::filesystem::path("third_party") / "TAA" / "MiniEngine" / "Core" / "Shaders" / fileName;
            std::error_code ec;

            const std::filesystem::path currentPathCandidate = std::filesystem::current_path(ec) / relativePath;
            if (!ec && std::filesystem::exists(currentPathCandidate, ec) && !ec)
            {
                return currentPathCandidate.lexically_normal();
            }

            wchar_t modulePathBuffer[MAX_PATH]{};
            const DWORD modulePathLength = GetModuleFileNameW(nullptr, modulePathBuffer, static_cast<DWORD>(std::size(modulePathBuffer)));
            if (modulePathLength > 0 && modulePathLength < std::size(modulePathBuffer))
            {
                const std::filesystem::path moduleCandidate = std::filesystem::path(modulePathBuffer).parent_path() / relativePath;
                ec.clear();
                if (std::filesystem::exists(moduleCandidate, ec) && !ec)
                {
                    return moduleCandidate.lexically_normal();
                }
            }

            return relativePath;
        }

        CompiledShader CompileShaderFileDxil(
            const std::filesystem::path& shaderPath,
            const char* entryPoint,
            const char* target,
            std::string* outError) const
        {
            std::ifstream file(shaderPath, std::ios::binary);
            if (!file)
            {
                if (outError != nullptr)
                {
                    *outError = "Failed to open shader file: " + shaderPath.generic_string();
                }
                return {};
            }

            const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            return CompileShaderDxil(source, shaderPath.generic_string().c_str(), entryPoint, target, outError);
        }

        CompiledShader CompileShaderDxil(
            std::string_view source,
            const char* sourceName,
            const char* entryPoint,
            const char* target,
            std::string* outError) const
        {
            auto fail = [&](std::string message) -> CompiledShader
            {
                if (outError != nullptr)
                {
                    *outError = std::move(message);
                }
                return {};
            };

            ComPtr<IDxcUtils> utils;
            HRESULT hr = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils));
            if (FAILED(hr))
            {
                return fail("Failed to create DXC utilities.");
            }

            ComPtr<IDxcCompiler3> compiler;
            hr = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler));
            if (FAILED(hr))
            {
                return fail("Failed to create DXC compiler.");
            }

            ComPtr<IDxcIncludeHandler> includeHandler;
            hr = utils->CreateDefaultIncludeHandler(&includeHandler);
            if (FAILED(hr))
            {
                return fail("Failed to create DXC include handler.");
            }

            const std::wstring wideSourceName = Utf8ToWide(sourceName != nullptr ? std::string_view(sourceName) : std::string_view("EmbeddedShader"));
            const std::wstring wideEntryPoint = Utf8ToWide(entryPoint != nullptr ? std::string_view(entryPoint) : std::string_view("main"));
            const std::wstring wideTarget = Utf8ToWide(target != nullptr ? std::string_view(target) : std::string_view("ps_6_6"));

            const std::string_view sourceNameView = sourceName != nullptr ? std::string_view(sourceName) : std::string_view{};
            const bool useLegacyHlslVersion =
                sourceNameView.find("third_party/TAA/") != std::string_view::npos
                || sourceNameView.find("third_party\\TAA\\") != std::string_view::npos;

            std::vector<LPCWSTR> compilerOptions
            {
                L"-HV", useLegacyHlslVersion ? L"2018" : L"2021",
                L"-Ges",
#if defined(_DEBUG)
                L"-Zi",
                L"-Qembed_debug",
                L"-Od",
#else
                L"-O3",
#endif
            };

            std::wstring includeDirectory;
            if (sourceName != nullptr && sourceName[0] != '\0')
            {
                const std::filesystem::path sourcePath = std::filesystem::path(Utf8ToWide(std::string_view(sourceName)));
                if (sourcePath.has_parent_path())
                {
                    includeDirectory = sourcePath.parent_path().wstring();
                    compilerOptions.push_back(L"-I");
                    compilerOptions.push_back(includeDirectory.c_str());
                }
            }

            ComPtr<IDxcCompilerArgs> compilerArgs;
            hr = utils->BuildArguments(
                wideSourceName.c_str(),
                wideEntryPoint.c_str(),
                wideTarget.c_str(),
                compilerOptions.data(),
                static_cast<UINT32>(compilerOptions.size()),
                nullptr,
                0,
                &compilerArgs);
            if (FAILED(hr))
            {
                return fail("Failed to build DXC compiler arguments.");
            }

            DxcBuffer sourceBuffer{};
            sourceBuffer.Ptr = source.data();
            sourceBuffer.Size = source.size();
            sourceBuffer.Encoding = DXC_CP_UTF8;

            ComPtr<IDxcResult> result;
            hr = compiler->Compile(
                &sourceBuffer,
                compilerArgs->GetArguments(),
                compilerArgs->GetCount(),
                includeHandler.Get(),
                IID_PPV_ARGS(&result));
            if (FAILED(hr))
            {
                return fail("DXC shader compilation invocation failed.");
            }

            ComPtr<IDxcBlobUtf8> errors;
            (void)result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
            std::string diagnostics;
            if (errors != nullptr && errors->GetStringLength() > 0)
            {
                diagnostics.assign(errors->GetStringPointer(), errors->GetStringLength());
            }

            HRESULT status = S_OK;
            hr = result->GetStatus(&status);
            if (FAILED(hr) || FAILED(status))
            {
                std::string message = "DXC shader compilation failed";
                if (sourceName != nullptr && sourceName[0] != '\0')
                {
                    message += " for ";
                    message += sourceName;
                }
                message += ".";
                if (!diagnostics.empty())
                {
                    message += " ";
                    message += diagnostics;
                }
                return fail(std::move(message));
            }

            if (!diagnostics.empty())
            {
                Neo::Core::Platform::DebugPrint(diagnostics);
                if (diagnostics.back() != '\n')
                {
                    Neo::Core::Platform::DebugPrint("\n");
                }
            }

            CompiledShader compiledShader{};
            compiledShader.sourceName = sourceName != nullptr ? sourceName : "";
            hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&compiledShader.bytecode), nullptr);
            if (FAILED(hr) || compiledShader.bytecode == nullptr)
            {
                return fail("DXC did not produce shader object code.");
            }

            ComPtr<IDxcBlob> reflectionBlob;
            hr = result->GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&reflectionBlob), nullptr);
            if (FAILED(hr) || reflectionBlob == nullptr)
            {
                return fail("DXC did not produce shader reflection data.");
            }

            DxcBuffer reflectionData{};
            reflectionData.Ptr = reflectionBlob->GetBufferPointer();
            reflectionData.Size = reflectionBlob->GetBufferSize();
            reflectionData.Encoding = 0;
            hr = utils->CreateReflection(&reflectionData, IID_PPV_ARGS(&compiledShader.reflection));
            if (FAILED(hr) || compiledShader.reflection == nullptr)
            {
                return fail("Failed to create DXC shader reflection interface.");
            }

            hr = compiledShader.reflection->GetDesc(&compiledShader.reflectionDesc);
            if (FAILED(hr))
            {
                return fail("Failed to read DXC shader reflection description.");
            }

            if (outError != nullptr)
            {
                outError->clear();
            }
            return compiledShader;
        }

        static const char* ShaderInputTypeName(D3D_SHADER_INPUT_TYPE type)
        {
            switch (type)
            {
            case D3D_SIT_CBUFFER:
                return "CBV";
            case D3D_SIT_TEXTURE:
                return "SRV texture";
            case D3D_SIT_SAMPLER:
                return "sampler";
            case D3D_SIT_STRUCTURED:
                return "SRV structured buffer";
            case D3D_SIT_BYTEADDRESS:
                return "SRV byte address buffer";
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                return "UAV";
            default:
                return "resource";
            }
        }

        static bool ShaderInputToDescriptorRangeType(D3D_SHADER_INPUT_TYPE inputType, D3D12_DESCRIPTOR_RANGE_TYPE& outRangeType)
        {
            switch (inputType)
            {
            case D3D_SIT_CBUFFER:
                outRangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
                return true;
            case D3D_SIT_TEXTURE:
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_BYTEADDRESS:
                outRangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                return true;
            case D3D_SIT_SAMPLER:
                outRangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                return true;
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                outRangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                return true;
            default:
                return false;
            }
        }

        static bool IsUavShaderInput(D3D_SHADER_INPUT_TYPE inputType)
        {
            switch (inputType)
            {
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                return true;
            default:
                return false;
            }
        }

        static bool RootVisibilityCoversShader(D3D12_SHADER_VISIBILITY rootVisibility, D3D12_SHADER_VISIBILITY shaderVisibility)
        {
            return rootVisibility == D3D12_SHADER_VISIBILITY_ALL || rootVisibility == shaderVisibility;
        }

        static bool RegisterRangeCovers(UINT rangeStart, UINT rangeCount, UINT bindPoint, UINT bindCount)
        {
            const UINT64 requiredStart = bindPoint;
            const UINT64 requiredEnd = requiredStart + std::max(1u, bindCount);
            const UINT64 candidateStart = rangeStart;
            const UINT64 candidateEnd = rangeCount == UINT_MAX ? UINT64_MAX : candidateStart + rangeCount;
            return requiredStart >= candidateStart && requiredEnd <= candidateEnd;
        }

        static bool RootDescriptorCoversBinding(
            const D3D12_ROOT_DESCRIPTOR& descriptor,
            D3D_SHADER_INPUT_TYPE inputType,
            const D3D12_SHADER_INPUT_BIND_DESC& binding)
        {
            if (descriptor.ShaderRegister != binding.BindPoint || descriptor.RegisterSpace != binding.Space)
            {
                return false;
            }

            switch (inputType)
            {
            case D3D_SIT_CBUFFER:
            case D3D_SIT_TEXTURE:
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_BYTEADDRESS:
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                return binding.BindCount <= 1;
            default:
                return false;
            }
        }

        static bool DescriptorTableCoversBinding(
            const D3D12_ROOT_DESCRIPTOR_TABLE& table,
            D3D_SHADER_INPUT_TYPE inputType,
            const D3D12_SHADER_INPUT_BIND_DESC& binding)
        {
            D3D12_DESCRIPTOR_RANGE_TYPE requiredRangeType{};
            if (!ShaderInputToDescriptorRangeType(inputType, requiredRangeType))
            {
                return false;
            }

            for (UINT rangeIndex = 0; rangeIndex < table.NumDescriptorRanges; ++rangeIndex)
            {
                const D3D12_DESCRIPTOR_RANGE& range = table.pDescriptorRanges[rangeIndex];
                if (range.RangeType == requiredRangeType
                    && range.RegisterSpace == binding.Space
                    && RegisterRangeCovers(range.BaseShaderRegister, range.NumDescriptors, binding.BindPoint, binding.BindCount))
                {
                    return true;
                }
            }

            return false;
        }

        static bool StaticSamplersCoverBinding(
            const D3D12_ROOT_SIGNATURE_DESC& rootSignatureDesc,
            D3D12_SHADER_VISIBILITY shaderVisibility,
            const D3D12_SHADER_INPUT_BIND_DESC& binding)
        {
            if (binding.Type != D3D_SIT_SAMPLER)
            {
                return false;
            }

            for (UINT samplerIndex = 0; samplerIndex < rootSignatureDesc.NumStaticSamplers; ++samplerIndex)
            {
                const D3D12_STATIC_SAMPLER_DESC& sampler = rootSignatureDesc.pStaticSamplers[samplerIndex];
                if (sampler.ShaderRegister == binding.BindPoint
                    && sampler.RegisterSpace == binding.Space
                    && RootVisibilityCoversShader(sampler.ShaderVisibility, shaderVisibility))
                {
                    return binding.BindCount <= 1;
                }
            }

            return false;
        }

        static bool RootParametersCoverBinding(
            const D3D12_ROOT_SIGNATURE_DESC& rootSignatureDesc,
            D3D12_SHADER_VISIBILITY shaderVisibility,
            const D3D12_SHADER_INPUT_BIND_DESC& binding)
        {
            for (UINT parameterIndex = 0; parameterIndex < rootSignatureDesc.NumParameters; ++parameterIndex)
            {
                const D3D12_ROOT_PARAMETER& parameter = rootSignatureDesc.pParameters[parameterIndex];
                if (!RootVisibilityCoversShader(parameter.ShaderVisibility, shaderVisibility))
                {
                    continue;
                }

                switch (parameter.ParameterType)
                {
                case D3D12_ROOT_PARAMETER_TYPE_CBV:
                    if (binding.Type == D3D_SIT_CBUFFER && RootDescriptorCoversBinding(parameter.Descriptor, binding.Type, binding))
                    {
                        return true;
                    }
                    break;
                case D3D12_ROOT_PARAMETER_TYPE_SRV:
                    if ((binding.Type == D3D_SIT_TEXTURE || binding.Type == D3D_SIT_STRUCTURED || binding.Type == D3D_SIT_BYTEADDRESS)
                        && RootDescriptorCoversBinding(parameter.Descriptor, binding.Type, binding))
                    {
                        return true;
                    }
                    break;
                case D3D12_ROOT_PARAMETER_TYPE_UAV:
                    if (IsUavShaderInput(binding.Type)
                        && RootDescriptorCoversBinding(parameter.Descriptor, binding.Type, binding))
                    {
                        return true;
                    }
                    break;
                case D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE:
                    if (DescriptorTableCoversBinding(parameter.DescriptorTable, binding.Type, binding))
                    {
                        return true;
                    }
                    break;
                case D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS:
                    if (binding.Type == D3D_SIT_CBUFFER
                        && parameter.Constants.ShaderRegister == binding.BindPoint
                        && parameter.Constants.RegisterSpace == binding.Space
                        && binding.BindCount <= 1)
                    {
                        return true;
                    }
                    break;
                default:
                    break;
                }
            }

            return false;
        }

        static void ValidateShaderRootSignature(
            const CompiledShader& shader,
            D3D12_SHADER_VISIBILITY shaderVisibility,
            const D3D12_ROOT_SIGNATURE_DESC& rootSignatureDesc,
            const char* rootSignatureLabel)
        {
            if (shader.reflection == nullptr)
            {
                throw std::runtime_error("Shader reflection is missing for " + shader.sourceName + ".");
            }

            for (UINT resourceIndex = 0; resourceIndex < shader.reflectionDesc.BoundResources; ++resourceIndex)
            {
                D3D12_SHADER_INPUT_BIND_DESC binding{};
                ThrowIfFailed(shader.reflection->GetResourceBindingDesc(resourceIndex, &binding),
                    "Failed to read DXC shader resource binding reflection.");

                D3D12_DESCRIPTOR_RANGE_TYPE ignoredRangeType{};
                if (!ShaderInputToDescriptorRangeType(binding.Type, ignoredRangeType))
                {
                    throw std::runtime_error(
                        "Unsupported shader resource binding in " + shader.sourceName + ": " +
                        (binding.Name != nullptr ? binding.Name : "<unnamed>") + ".");
                }

                const bool covered =
                    StaticSamplersCoverBinding(rootSignatureDesc, shaderVisibility, binding) ||
                    RootParametersCoverBinding(rootSignatureDesc, shaderVisibility, binding);
                if (!covered)
                {
                    std::string message = "DXC reflection found no matching ";
                    message += rootSignatureLabel;
                    message += " entry for ";
                    message += ShaderInputTypeName(binding.Type);
                    message += " '";
                    message += binding.Name != nullptr ? binding.Name : "<unnamed>";
                    message += "' at register ";
                    message += binding.Type == D3D_SIT_SAMPLER ? "s" :
                        binding.Type == D3D_SIT_CBUFFER ? "b" :
                        ignoredRangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV ? "u" : "t";
                    message += std::to_string(binding.BindPoint);
                    message += ", space ";
                    message += std::to_string(binding.Space);
                    message += " in ";
                    message += shader.sourceName;
                    message += ".";
                    throw std::runtime_error(message);
                }
            }
        }

        void ValidateGeometryPixelShaderRootBindings(const CompiledShader& pixelShader) const
        {
            D3D12_DESCRIPTOR_RANGE geometryTextureRange{};
            geometryTextureRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            geometryTextureRange.NumDescriptors = kBindlessTextureDescriptorCount;
            geometryTextureRange.BaseShaderRegister = 0;
            geometryTextureRange.OffsetInDescriptorsFromTableStart = 0;

            D3D12_ROOT_PARAMETER geometryRootParameters[3]{};
            geometryRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            geometryRootParameters[0].Descriptor.ShaderRegister = 0;
            geometryRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            geometryRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            geometryRootParameters[1].Descriptor.ShaderRegister = 1;
            geometryRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            geometryRootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            geometryRootParameters[2].DescriptorTable.NumDescriptorRanges = 1;
            geometryRootParameters[2].DescriptorTable.pDescriptorRanges = &geometryTextureRange;
            geometryRootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_STATIC_SAMPLER_DESC geometrySampler{};
            geometrySampler.ShaderRegister = 0;
            geometrySampler.RegisterSpace = 0;
            geometrySampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_ROOT_SIGNATURE_DESC geometryRootSignatureDesc{};
            geometryRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(geometryRootParameters));
            geometryRootSignatureDesc.pParameters = geometryRootParameters;
            geometryRootSignatureDesc.NumStaticSamplers = 1;
            geometryRootSignatureDesc.pStaticSamplers = &geometrySampler;

            ValidateShaderRootSignature(pixelShader, D3D12_SHADER_VISIBILITY_PIXEL, geometryRootSignatureDesc, "geometry pixel root signature");
        }

        ComPtr<ID3D12PipelineState> CreateGeometryPipelineState(const CompiledShader& pixelShader)
        {
            ValidateGeometryPixelShaderRootBindings(pixelShader);

            static constexpr D3D12_INPUT_ELEMENT_DESC kGeometryInputLayout[] =
            {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, sizeof(float) * 3, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, sizeof(float) * 6, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, sizeof(float) * 10, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            };

            D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
            psoDesc.pRootSignature = sceneGeometryRootSignature_.Get();
            psoDesc.VS = { sceneGeometryVertexShader_->GetBufferPointer(), sceneGeometryVertexShader_->GetBufferSize() };
            psoDesc.PS = { pixelShader.bytecode->GetBufferPointer(), pixelShader.bytecode->GetBufferSize() };
            psoDesc.BlendState = {};
            for (UINT index = 0; index < 3; ++index)
            {
                psoDesc.BlendState.RenderTarget[index].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            }
            psoDesc.BlendState.RenderTarget[3].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            psoDesc.SampleMask = UINT_MAX;
            psoDesc.RasterizerState = {};
            psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
            psoDesc.RasterizerState.DepthClipEnable = TRUE;
            psoDesc.DepthStencilState = {};
            psoDesc.DepthStencilState.DepthEnable = TRUE;
            psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            psoDesc.InputLayout = { kGeometryInputLayout, static_cast<UINT>(std::size(kGeometryInputLayout)) };
            psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            psoDesc.NumRenderTargets = 4;
            psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.RTVFormats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.RTVFormats[2] = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.RTVFormats[3] = kSceneVelocityFormat;
            psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            psoDesc.SampleDesc.Count = 1;

            ComPtr<ID3D12PipelineState> pipelineState;
            ThrowIfFailed(device_->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pipelineState)),
                "Failed to create geometry pipeline state.");
            return pipelineState;
        }

        ID3D12PipelineState* ResolveGeometryPipeline(const std::filesystem::path& contentRoot, const std::string& shaderPath)
        {
            const std::filesystem::path resolvedShaderPath = ResolveProjectAssetPath(contentRoot, shaderPath);
            if (resolvedShaderPath.empty())
            {
                return defaultGeometryPso_.Get();
            }

            ShaderCacheEntry& entry = shaderCache_[NormalizeAssetKey(resolvedShaderPath)];
            if (!entry.dirty)
            {
                return entry.pipelineState != nullptr ? entry.pipelineState.Get() : defaultGeometryPso_.Get();
            }

            std::error_code ec;
            const std::filesystem::file_time_type lastWriteTime = std::filesystem::last_write_time(resolvedShaderPath, ec);
            if (ec)
            {
                entry.dirty = false;
                entry.error = "Failed to stat shader: " + resolvedShaderPath.generic_string();
                return entry.pipelineState != nullptr ? entry.pipelineState.Get() : defaultGeometryPso_.Get();
            }

            if (entry.compiled && entry.hasTimestamp && entry.lastWriteTime == lastWriteTime && entry.pipelineState != nullptr)
            {
                entry.lastValidatedFrame = textureStreamingTickMs_;
                entry.dirty = false;
                return entry.pipelineState.Get();
            }

            std::ifstream file(resolvedShaderPath, std::ios::binary);
            if (!file)
            {
                entry.dirty = false;
                entry.error = "Failed to open shader: " + resolvedShaderPath.generic_string();
                return entry.pipelineState != nullptr ? entry.pipelineState.Get() : defaultGeometryPso_.Get();
            }

            std::string userShaderSource((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            const std::string fullShaderSource = BuildMaterialPixelShaderSource(userShaderSource);

            std::string errorMessage;
            const CompiledShader pixelShader = CompileShaderDxil(fullShaderSource, resolvedShaderPath.string().c_str(), "main", "ps_6_6", &errorMessage);
            if (pixelShader.bytecode == nullptr)
            {
                entry.absolutePath = resolvedShaderPath;
                entry.lastWriteTime = lastWriteTime;
                entry.hasTimestamp = true;
                entry.lastValidatedFrame = textureStreamingTickMs_;
                entry.dirty = false;
                entry.error = errorMessage;
                return entry.pipelineState != nullptr ? entry.pipelineState.Get() : defaultGeometryPso_.Get();
            }

            entry.absolutePath = resolvedShaderPath;
            entry.lastWriteTime = lastWriteTime;
            entry.hasTimestamp = true;
            entry.compiled = true;
            entry.lastValidatedFrame = textureStreamingTickMs_;
            entry.dirty = false;
            entry.error.clear();
            entry.pipelineState = CreateGeometryPipelineState(pixelShader);
            RegisterSceneDependencyChange();
            return entry.pipelineState.Get();
        }

        void EnsureSceneAssets(const std::vector<SceneNodeState>& sceneNodes, const std::filesystem::path& contentRoot)
        {
            const bool validateTextures = textureAssetValidationDirty_;
            for (const SceneNodeState& node : sceneNodes)
            {
                if (!IsMaterialMeshNodeKind(node.kind))
                {
                    continue;
                }

                ResolveGeometryPipeline(contentRoot, node.material.shaderPath);

                if (!validateTextures || node.kind != SceneNodeKind::StaticMesh)
                {
                    continue;
                }

                const std::filesystem::path meshPath = ResolveRuntimeMeshPath(contentRoot, node.assetPath);
                if (!EnsureMeshLoaded(meshPath))
                {
                    continue;
                }

                MeshCacheEntry* meshEntry = FindMeshCacheEntry(meshPath);
                if (meshEntry == nullptr || !meshEntry->loaded)
                {
                    continue;
                }

                for (const CachedMeshMaterial& material : meshEntry->materials)
                {
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::BaseColor, true);
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::Normal, false);
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::Metallic, false);
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::Roughness, false);
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::Specular, false);
                }
            }
            if (validateTextures)
            {
                textureAssetValidationDirty_ = false;
            }
        }

        void ResizeSceneVertexBuffer(
            ComPtr<ID3D12Resource>& resource,
            SceneVertex*& mappedVertices,
            UINT& capacity,
            UINT requiredCapacity)
        {
            if (requiredCapacity <= capacity && resource != nullptr && mappedVertices != nullptr)
            {
                return;
            }

            const UINT newCapacity = std::max(requiredCapacity, capacity == 0 ? kSceneVertexCapacity : capacity * 2);

            if (resource != nullptr)
            {
                resource.Reset();
                mappedVertices = nullptr;
            }

            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

            D3D12_RESOURCE_DESC resourceDesc{};
            resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resourceDesc.Width = static_cast<UINT64>(newCapacity) * static_cast<UINT64>(sizeof(SceneVertex));
            resourceDesc.Height = 1;
            resourceDesc.DepthOrArraySize = 1;
            resourceDesc.MipLevels = 1;
            resourceDesc.SampleDesc.Count = 1;
            resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &resourceDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(&resource)),
                "Failed to create scene upload buffer.");

            void* mapped = nullptr;
            ThrowIfFailed(resource->Map(0, nullptr, &mapped), "Failed to map scene upload buffer.");
            mappedVertices = static_cast<SceneVertex*>(mapped);
            capacity = newCapacity;
        }

        void UpdateCachedGeometryNodeState(const std::vector<SceneNodeState>& sceneNodes, const std::vector<TransformState>& renderTransforms)
        {
            const std::size_t previousSize = cachedGeometryNodeStates_.size();
            cachedGeometryNodeStates_.resize(sceneNodes.size());
            for (std::size_t index = 0; index < sceneNodes.size(); ++index)
            {
                const SceneNodeState& node = sceneNodes[index];
                const TransformState& renderTransform = index < renderTransforms.size() ? renderTransforms[index] : node.transform;
                CachedGeometryNodeState& cachedNode = cachedGeometryNodeStates_[index];
                cachedNode.kind = node.kind;
                cachedNode.previousTransform = index < previousSize ? cachedNode.transform : renderTransform;
                cachedNode.transform = renderTransform;
                cachedNode.assetPath = node.assetPath;
                cachedNode.shaderPath = node.material.shaderPath;
                cachedNode.baseColorTexture = node.material.baseColorTexture;
                cachedNode.normalTexture = node.material.normalTexture;
                cachedNode.metallicTexture = node.material.metallicTexture;
                cachedNode.roughnessTexture = node.material.roughnessTexture;
                cachedNode.specularTexture = node.material.specularTexture;
            }
        }

        void UpdateCachedGeometryNodeTransforms(const std::vector<SceneNodeState>& sceneNodes, const std::vector<TransformState>& renderTransforms)
        {
            if (cachedGeometryNodeStates_.size() != sceneNodes.size())
            {
                return;
            }

            for (std::size_t index = 0; index < sceneNodes.size(); ++index)
            {
                const TransformState& renderTransform = index < renderTransforms.size() ? renderTransforms[index] : sceneNodes[index].transform;
                cachedGeometryNodeStates_[index].previousTransform = cachedGeometryNodeStates_[index].transform;
                cachedGeometryNodeStates_[index].transform = renderTransform;
            }
        }

        static void AllocateImGuiDescriptor(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE* outGpuHandle)
        {
            auto* allocator = static_cast<DescriptorAllocator*>(info->UserData);
            allocator->Allocate(outCpuHandle, outGpuHandle);
        }

        static void FreeImGuiDescriptor(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE)
        {
            auto* allocator = static_cast<DescriptorAllocator*>(info->UserData);
            allocator->Free(cpuHandle);
        }

        void ApplyImGuiTheme()
        {
            ImGuiStyle& style = ImGui::GetStyle();
            style.WindowRounding = 6.0f;
            style.ChildRounding = 6.0f;
            style.FrameRounding = 5.0f;
            style.PopupRounding = 6.0f;
            style.ScrollbarRounding = 8.0f;
            style.GrabRounding = 5.0f;
            style.WindowBorderSize = 0.0f;
            style.FrameBorderSize = 0.0f;
            style.WindowPadding = ImVec2(12.0f, 12.0f);
            style.FramePadding = ImVec2(10.0f, 6.0f);
            style.ItemSpacing = ImVec2(8.0f, 6.0f);
            style.IndentSpacing = 18.0f;
            style.ScrollbarSize = 16.0f;

            const ImVec4 bg = ImVec4(0.05f, 0.10f, 0.07f, 1.0f);
            const ImVec4 panel = ImVec4(0.08f, 0.15f, 0.10f, 1.0f);
            const ImVec4 panelHover = ImVec4(0.12f, 0.22f, 0.15f, 1.0f);
            const ImVec4 accent = ImVec4(0.00f, 0.80f, 0.45f, 1.0f);
            const ImVec4 accentHot = ImVec4(0.20f, 0.92f, 0.55f, 1.0f);
            const ImVec4 textMuted = ImVec4(0.60f, 0.72f, 0.65f, 1.0f);

            style.Colors[ImGuiCol_Text] = ImVec4(0.92f, 0.94f, 0.96f, 1.0f);
            style.Colors[ImGuiCol_TextDisabled] = textMuted;
            style.Colors[ImGuiCol_WindowBg] = bg;
            style.Colors[ImGuiCol_ChildBg] = panel;
            style.Colors[ImGuiCol_PopupBg] = ImVec4(0.07f, 0.12f, 0.09f, 0.98f);
            style.Colors[ImGuiCol_Border] = ImVec4(0.15f, 0.22f, 0.17f, 0.65f);
            style.Colors[ImGuiCol_FrameBg] = panel;
            style.Colors[ImGuiCol_FrameBgHovered] = panelHover;
            style.Colors[ImGuiCol_FrameBgActive] = accent;
            style.Colors[ImGuiCol_TitleBg] = ImVec4(0.08f, 0.10f, 0.12f, 1.0f);
            style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.10f, 0.13f, 0.16f, 1.0f);
            style.Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.08f, 0.10f, 0.12f, 0.90f);
            style.Colors[ImGuiCol_Header] = ImVec4(0.16f, 0.20f, 0.25f, 1.0f);
            style.Colors[ImGuiCol_HeaderHovered] = panelHover;
            style.Colors[ImGuiCol_HeaderActive] = accent;
            style.Colors[ImGuiCol_Button] = ImVec4(0.16f, 0.19f, 0.23f, 1.0f);
            style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.29f, 0.36f, 1.0f);
            style.Colors[ImGuiCol_ButtonActive] = accent;
            style.Colors[ImGuiCol_Tab] = ImVec4(0.10f, 0.12f, 0.15f, 1.0f);
            style.Colors[ImGuiCol_TabHovered] = accentHot;
            style.Colors[ImGuiCol_TabActive] = accent;
            style.Colors[ImGuiCol_TabUnfocused] = ImVec4(0.08f, 0.10f, 0.12f, 1.0f);
            style.Colors[ImGuiCol_TabUnfocusedActive] = ImVec4(0.12f, 0.15f, 0.18f, 1.0f);
            style.Colors[ImGuiCol_Separator] = ImVec4(0.20f, 0.24f, 0.29f, 1.0f);
            style.Colors[ImGuiCol_SeparatorHovered] = accentHot;
            style.Colors[ImGuiCol_SeparatorActive] = accent;
            style.Colors[ImGuiCol_CheckMark] = accentHot;
            style.Colors[ImGuiCol_SliderGrab] = accent;
            style.Colors[ImGuiCol_SliderGrabActive] = accentHot;
            style.Colors[ImGuiCol_DockingPreview] = accent;
            style.Colors[ImGuiCol_NavHighlight] = accent;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE GetCurrentRtvHandle() const
        {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += static_cast<SIZE_T>(frameIndex_) * static_cast<SIZE_T>(rtvDescriptorSize_);
            return handle;
        }

        void BindCurrentBackBuffer()
        {
            const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = GetCurrentRtvHandle();
            commandList_->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
        }

        void WaitForCurrentFrame()
        {
            const UINT64 fenceValue = fenceValues_[frameIndex_];
            if (fenceValue == 0 || fence_->GetCompletedValue() >= fenceValue)
            {
                return;
            }

            ThrowIfFailed(fence_->SetEventOnCompletion(fenceValue, fenceEvent_),
                "Failed to set fence completion event.");
            WaitForSingleObject(fenceEvent_, INFINITE);
        }

        void WaitForGpu()
        {
            const UINT64 fenceValue = nextFenceValue_++;
            ThrowIfFailed(commandQueue_->Signal(fence_.Get(), fenceValue), "Failed to signal GPU fence.");
            ThrowIfFailed(fence_->SetEventOnCompletion(fenceValue, fenceEvent_), "Failed to set GPU fence event.");
            WaitForSingleObject(fenceEvent_, INFINITE);
        }

        struct CachedLineSceneNodeState
        {
            SceneNodeKind kind = SceneNodeKind::EditorCamera;
            TransformState transform{};
            std::string assetPath{};
            float lightRange = 0.0f;
        };

        struct CachedGeometryNodeState
        {
            SceneNodeKind kind = SceneNodeKind::EditorCamera;
            TransformState transform{};
            TransformState previousTransform{};
            std::string assetPath{};
            std::string shaderPath{};
            std::string baseColorTexture{};
            std::string normalTexture{};
            std::string metallicTexture{};
            std::string roughnessTexture{};
            std::string specularTexture{};
        };

        HWND hwnd_ = nullptr;
        UINT width_ = 0;
        UINT height_ = 0;
        bool initialized_ = false;

        ComPtr<IDXGIFactory6> factory_;
        ComPtr<ID3D12Device> device_;
        ComPtr<ID3D12CommandQueue> commandQueue_;
        ComPtr<IDXGISwapChain3> swapChain_;
        ComPtr<ID3D12DescriptorHeap> rtvHeap_;
        ComPtr<ID3D12DescriptorHeap> srvHeap_;
        std::array<ComPtr<ID3D12Resource>, kFrameCount> renderTargets_{};
        std::array<ComPtr<ID3D12CommandAllocator>, kFrameCount> commandAllocators_{};
        ComPtr<ID3D12GraphicsCommandList> commandList_;
        ComPtr<ID3D12Fence> fence_;
        HANDLE fenceEvent_ = nullptr;
        UINT rtvDescriptorSize_ = 0;
        UINT frameIndex_ = 0;
        UINT64 nextFenceValue_ = 1;
        std::array<UINT64, kFrameCount> fenceValues_{};
        std::array<float, 4> clearColor_{ 0.03f, 0.07f, 0.12f, 1.0f };
        std::array<float, 4> kClearNormal_{ 0.5f, 0.5f, 1.0f, 1.0f };
        std::array<float, 4> kClearMaterial_{ 0.0f, 0.5f, 0.0f, 1.0f };
        DescriptorAllocator descriptorAllocator_{};
        DescriptorAllocator sceneDescriptorAllocator_{};
        UINT sceneSrvDescriptorSize_ = 0;
        bool imguiContextCreated_ = false;
        bool imguiWin32Initialized_ = false;
        bool imguiDx12Initialized_ = false;
        bool allowTearing_ = false;
        bool sceneVrs1Supported_ = false;
        bool sceneVrs1AdditionalRatesSupported_ = false;
        bool sceneVrs1CanChange_ = false;
        ComPtr<ID3D12RootSignature> sceneGeometryRootSignature_;
        ComPtr<ID3D12RootSignature> sceneLightingRootSignature_;
        ComPtr<ID3D12RootSignature> sceneLineRootSignature_;
        ComPtr<ID3D12RootSignature> sceneTemporalRootSignature_;
        ComPtr<ID3D12RootSignature> sceneMotionBlurRootSignature_;
        ComPtr<ID3D12RootSignature> sceneSsaoRootSignature_;
        ComPtr<ID3D12PipelineState> defaultGeometryPso_;
        ComPtr<ID3D12PipelineState> sceneLightingPso_;
        ComPtr<ID3D12PipelineState> sceneLinePso_;
        ComPtr<ID3D12PipelineState> sceneOverlayLinePso_;
        ComPtr<ID3D12PipelineState> sceneTemporalPso_;
        ComPtr<ID3D12PipelineState> sceneTemporalSharpenPso_;
        ComPtr<ID3D12PipelineState> sceneTemporalResolvePso_;
        ComPtr<ID3D12PipelineState> sceneCameraVelocityPso_;
        ComPtr<ID3D12PipelineState> sceneLinearizeDepthPso_;
        ComPtr<IDxcBlob> sceneGeometryVertexShader_;
        ComPtr<ID3D12DescriptorHeap> sceneSrvHeap_;
        ComPtr<ID3D12DescriptorHeap> sceneRtvHeap_;
        ComPtr<ID3D12DescriptorHeap> sceneDsvHeap_;
        ComPtr<ID3D12Resource> sceneColorTexture_;
        ComPtr<ID3D12Resource> sceneDepthTexture_;
        std::array<ComPtr<ID3D12Resource>, 2> sceneLinearDepthTextures_{};
        ComPtr<ID3D12Resource> sceneGBufferAlbedoTexture_;
        ComPtr<ID3D12Resource> sceneGBufferNormalTexture_;
        ComPtr<ID3D12Resource> sceneGBufferMaterialTexture_;
        ComPtr<ID3D12Resource> sceneVelocityTexture_;
        std::array<ComPtr<ID3D12Resource>, 2> sceneTemporalTextures_{};
        ComPtr<ID3D12Resource> sceneFrameConstantBuffer_;
        ComPtr<ID3D12Resource> sceneObjectConstantBuffer_;
        ComPtr<ID3D12Resource> sceneLightingConstantBuffer_;
        ComPtr<ID3D12Resource> sceneTemporalConstantBuffer_;
        ComPtr<ID3D12Resource> sceneCameraVelocityConstantBuffer_;
        ComPtr<ID3D12Resource> defaultWhiteTexture_;
        ComPtr<ID3D12Resource> defaultBlackTexture_;
        ComPtr<ID3D12Resource> defaultNormalTexture_;
        ComPtr<ID3D12Resource> sceneLineVertexBuffer_;
        ComPtr<ID3D12Resource> sceneOverlayLineVertexBuffer_;
        std::uint8_t* sceneFrameConstantBufferMapped_ = nullptr;
        std::uint8_t* sceneObjectConstantBufferMapped_ = nullptr;
        std::uint8_t* sceneLightingConstantBufferMapped_ = nullptr;
        std::uint8_t* sceneTemporalConstantBufferMapped_ = nullptr;
        std::uint8_t* sceneCameraVelocityConstantBufferMapped_ = nullptr;
        SceneVertex* sceneLineMapped_ = nullptr;
        SceneVertex* sceneOverlayLineMapped_ = nullptr;
        UINT sceneRtvDescriptorSize_ = 0;
        UINT sceneFrameConstantBufferCapacity_ = 0;
        UINT sceneObjectConstantBufferCapacity_ = 0;
        UINT sceneLightingConstantBufferCapacity_ = 0;
        UINT sceneTemporalConstantBufferCapacity_ = 0;
        UINT sceneCameraVelocityConstantBufferCapacity_ = 0;
        UINT sceneLineVertexCapacity_ = 0;
        UINT sceneOverlayLineVertexCapacity_ = 0;
        D3D12_VERTEX_BUFFER_VIEW sceneLineVbv_{};
        D3D12_VERTEX_BUFFER_VIEW sceneOverlayLineVbv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneColorRtv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferAlbedoRtv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferNormalRtv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferMaterialRtv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneVelocityRtv_{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> sceneTemporalRtvs_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneDsvHandle_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneColorSceneSrvCpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneColorSceneSrvGpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferAlbedoSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferNormalSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferMaterialSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneDepthSrvCpu_{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> sceneLinearDepthSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneVelocitySrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneCameraVelocityUavTableCpu_{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> sceneCameraVelocityDepthSrvTableCpu_{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> sceneLinearizeDepthUavTableCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneLinearizeDepthSrvTableCpu_{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> sceneTemporalHistorySrvTableCpu_{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> sceneTemporalUavTableCpu_{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> sceneTemporalSharpenSrvTableCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneTemporalSceneColorUavTableCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE defaultWhiteTextureSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE defaultBlackTextureSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE defaultNormalTextureSrvCpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneGBufferAlbedoSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneGBufferNormalSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneGBufferMaterialSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSrvGpu_{};
        std::array<D3D12_GPU_DESCRIPTOR_HANDLE, 2> sceneLinearDepthSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneVelocitySrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneCameraVelocityUavTableGpu_{};
        std::array<D3D12_GPU_DESCRIPTOR_HANDLE, 2> sceneCameraVelocityDepthSrvTableGpu_{};
        std::array<D3D12_GPU_DESCRIPTOR_HANDLE, 2> sceneLinearizeDepthUavTableGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneLinearizeDepthSrvTableGpu_{};
        std::array<D3D12_GPU_DESCRIPTOR_HANDLE, 2> sceneTemporalHistorySrvTableGpu_{};
        std::array<D3D12_GPU_DESCRIPTOR_HANDLE, 2> sceneTemporalUavTableGpu_{};
        std::array<D3D12_GPU_DESCRIPTOR_HANDLE, 2> sceneTemporalSharpenSrvTableGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneTemporalSceneColorUavTableGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE defaultWhiteTextureSrv_{};
        D3D12_GPU_DESCRIPTOR_HANDLE defaultBlackTextureSrv_{};
        D3D12_GPU_DESCRIPTOR_HANDLE defaultNormalTextureSrv_{};
        bool sceneColorDisplaySrvAllocated_ = false;
        ImTextureID sceneTextureId_ = 0;
        UINT sceneWidth_ = 0;
        UINT sceneHeight_ = 0;
        std::vector<SceneVertex> sceneLineScratch_{};
        std::vector<SceneVertex> sceneOverlayLineScratch_{};
        std::vector<SceneVertex> cachedGridLineScratch_{};
        std::vector<SceneVertex> cachedSceneLineScratch_{};
        std::vector<SceneVertex> cachedSceneOverlayLineScratch_{};
        GpuSubmesh cubeMesh_{};
        Bounds3f cubeMeshBounds_{};
        std::array<std::vector<ComPtr<ID3D12Resource>>, kFrameCount> frameUploadGarbage_{};
        std::array<TextureUploadRing, kFrameCount> textureArrayUploadRings_{};
        std::unordered_map<std::string, MeshCacheEntry> meshCache_{};
        std::unordered_map<std::string, TextureCacheEntry> textureCache_{};
        std::vector<TextureArrayBatch> textureArrayBatches_{};
        std::unordered_map<std::string, std::vector<std::size_t>> textureArrayBatchLookup_{};
        std::unordered_map<std::string, ShaderTextureOverrideCacheEntry> shaderTextureOverrideCache_{};
        std::unordered_map<std::string, ShaderCacheEntry> shaderCache_{};
        std::uint64_t textureStreamingFrame_ = 0;
        std::uint64_t textureStreamingTickMs_ = 0;
        std::uint64_t nextSceneAssetRefreshTickMs_ = 0;
        std::uint64_t nextTextureBudgetEnforcementTickMs_ = 0;
        std::uint64_t textureStreamingResidentBytes_ = 0;
        std::uint64_t textureStreamingBudgetBytes_ = 96ull * 1024ull * 1024ull;
        bool textureAssetValidationDirty_ = true;
        ComPtr<IWICImagingFactory> wicFactory_;
        bool rendererComInitialized_ = false;
        std::uint64_t sceneDependencyEpoch_ = 1;
        std::uint64_t cachedSceneDependencyEpoch_ = 0;
        Mat4f cachedInverseViewProj_{};
        std::array<float, 3> cachedInverseViewProjCameraPosition_{};
        float cachedInverseViewProjYaw_ = 0.0f;
        float cachedInverseViewProjPitch_ = 0.0f;
        UINT cachedInverseViewProjWidth_ = 0;
        UINT cachedInverseViewProjHeight_ = 0;
        bool cachedInverseViewProjValid_ = false;
        Mat4f cachedViewProj_{};
        bool cachedViewProjValid_ = false;
        std::uint64_t taaFrameIndex_ = 0;
        bool taaHistoryValid_ = false;
        float taaJitterX_ = 0.5f;
        float taaJitterY_ = 0.5f;
        float taaJitterDeltaX_ = 0.0f;
        float taaJitterDeltaY_ = 0.0f;

        // Cached geometry draw items are rebuilt only when scene node assets
        // or material bindings change, not when transforms or the camera move.
        // This prevents
        // ResolveGeometryPipeline / ResolveNodeTexture (which allocate strings,
        // probe hash maps, and periodically issue filesystem syscalls) from
        // running on every frame during camera movement.
        std::vector<GeometryDrawItem> cachedGeometryDrawItems_{};
        std::uint64_t cachedGeometryDrawItemsEpoch_ = std::numeric_limits<std::uint64_t>::max();
        bool cachedGeometryDrawItemsValid_ = false;
        std::vector<CachedGeometryNodeState> cachedGeometryNodeStates_{};
        std::vector<CachedLineSceneNodeState> cachedLineScratchNodes_{};
        std::vector<bool> cachedLineScratchSelection_{};
        std::uint64_t cachedLineScratchEpoch_ = std::numeric_limits<std::uint64_t>::max();
        ViewportMode cachedLineScratchViewportMode_ = ViewportMode::Edit;
        bool cachedLineScratchShowEditorOverlays_ = true;
    };

