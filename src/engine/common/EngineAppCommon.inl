    constexpr UINT kFrameCount = 3;
    constexpr UINT kRtvDescriptorCount = kFrameCount;
    constexpr UINT kImGuiDescriptorCount = 32;
    constexpr UINT kSceneSrvDescriptorCount = 8192;
    constexpr UINT kBindlessTextureDescriptorCount = kSceneSrvDescriptorCount;
    constexpr UINT kSceneRtvDescriptorCount = 8;
    constexpr DXGI_FORMAT kSceneColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    constexpr DXGI_FORMAT kScenePresentationFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    constexpr DXGI_FORMAT kSceneTemporalFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    constexpr DXGI_FORMAT kSceneVelocityFormat = DXGI_FORMAT_R32_UINT;
    constexpr DXGI_FORMAT kSceneLinearDepthFormat = DXGI_FORMAT_R16_UNORM;
    constexpr UINT kSceneVertexCapacity = 8192;
    constexpr std::size_t kMaxSelectionMeshOutlinePoints = 96;
    constexpr UINT kTextureArrayBatchTargetBytes = 64u * 1024u * 1024u;
    constexpr UINT kTextureArrayBatchMaxSlices = 256;
    constexpr UINT kMaxDirectionalLights = 4;
    constexpr UINT kMaxPointLights = 64;
    constexpr UINT kMaxReflectionCaptures = 16;
    constexpr float kSidebarSplitterWidth = 6.0f;
    constexpr float kPhysicsFixedDelta = 1.0f / 60.0f;
    constexpr float kPhysicsPi = 3.14159265358979323846f;
    constexpr int kPhysicsMaxSubsteps = 8;
    constexpr uint32_t kPhysicsMaxBodies = 1024;
    constexpr uint32_t kPhysicsMaxBodyPairs = 1024;
    constexpr uint32_t kPhysicsMaxContactConstraints = 1024;
    constexpr uint32_t kPhysicsBodyMutexes = 0;

    void ThrowIfFailed(HRESULT hr, const char* message)
    {
        if (FAILED(hr))
        {
            throw std::runtime_error(message);
        }
    }

    std::wstring Utf8ToWide(std::string_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int wideLength = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (wideLength <= 0)
        {
            return std::wstring(text.begin(), text.end());
        }

        std::wstring wideText(static_cast<std::size_t>(wideLength), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wideText.data(), wideLength);
        return wideText;
    }

    D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
    {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        barrier.Transition.pResource = resource;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        return barrier;
    }

    D3D12_RESOURCE_BARRIER TransitionBarrierSubresource(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after, UINT subresource)
    {
        D3D12_RESOURCE_BARRIER barrier = TransitionBarrier(resource, before, after);
        barrier.Transition.Subresource = subresource;
        return barrier;
    }

    constexpr UINT CalcSubresourceIndex(UINT mipSlice, UINT arraySlice, UINT planeSlice, UINT mipLevels, UINT arraySize)
    {
        return mipSlice + (arraySlice * mipLevels) + (planeSlice * mipLevels * arraySize);
    }

    void TraceImpl(const char* fmt, ...)
    {
        char buffer[1024];
        va_list list;
        va_start(list, fmt);
        vsnprintf(buffer, sizeof(buffer), fmt, list);
        va_end(list);

        OutputDebugStringA(buffer);
        OutputDebugStringA("\n");
    }

    std::string ToLowerAsciiCopy(std::string_view text)
    {
        std::string lowered(text);
        std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
        return lowered;
    }

    bool EqualsAsciiIgnoreCase(std::string_view left, std::string_view right)
    {
        if (left.size() != right.size())
        {
            return false;
        }

        for (std::size_t index = 0; index < left.size(); ++index)
        {
            const unsigned char lhs = static_cast<unsigned char>(left[index]);
            const unsigned char rhs = static_cast<unsigned char>(right[index]);
            if (std::tolower(lhs) != std::tolower(rhs))
            {
                return false;
            }
        }
        return true;
    }

    template <std::size_t N>
    bool PathExtensionIsAny(const std::filesystem::path& path, const std::array<std::string_view, N>& extensions)
    {
        const std::string extension = path.extension().generic_string();
        return std::any_of(extensions.begin(), extensions.end(),
            [&](std::string_view candidate)
            {
                return EqualsAsciiIgnoreCase(extension, candidate);
            });
    }

    bool PickFolderDialog(HWND owner, std::filesystem::path& outPath)
    {
        struct ComScope
        {
            HRESULT hr = E_FAIL;
            bool active = false;

            ComScope()
            {
                hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                active = SUCCEEDED(hr);
            }

            ~ComScope()
            {
                if (active)
                {
                    CoUninitialize();
                }
            }
        };

        ComScope com;
        if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE)
        {
            return false;
        }

        ComPtr<IFileDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        {
            return false;
        }

        DWORD options = 0;
        if (FAILED(dialog->GetOptions(&options)))
        {
            return false;
        }

        options |= FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
        if (FAILED(dialog->SetOptions(options)))
        {
            return false;
        }

        if (FAILED(dialog->Show(owner)))
        {
            return false;
        }

        ComPtr<IShellItem> result;
        if (FAILED(dialog->GetResult(&result)))
        {
            return false;
        }

        PWSTR path = nullptr;
        if (FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        {
            return false;
        }

        outPath = path;
        CoTaskMemFree(path);
        return true;
    }

    bool PickFilesDialog(HWND owner, std::vector<std::filesystem::path>& outPaths)
    {
        struct ComScope
        {
            HRESULT hr = E_FAIL;
            bool active = false;

            ComScope()
            {
                hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                active = SUCCEEDED(hr);
            }

            ~ComScope()
            {
                if (active)
                {
                    CoUninitialize();
                }
            }
        };

        ComScope com;
        if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE)
        {
            return false;
        }

        ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        {
            return false;
        }

        DWORD options = 0;
        if (FAILED(dialog->GetOptions(&options)))
        {
            return false;
        }

        options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_ALLOWMULTISELECT;
        if (FAILED(dialog->SetOptions(options)))
        {
            return false;
        }

        if (FAILED(dialog->Show(owner)))
        {
            return false;
        }

        ComPtr<IShellItemArray> results;
        if (FAILED(dialog->GetResults(&results)))
        {
            return false;
        }

        DWORD count = 0;
        if (FAILED(results->GetCount(&count)))
        {
            return false;
        }

        outPaths.clear();
        outPaths.reserve(count);
        for (DWORD i = 0; i < count; ++i)
        {
            ComPtr<IShellItem> item;
            if (FAILED(results->GetItemAt(i, &item)))
            {
                continue;
            }

            PWSTR path = nullptr;
            if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            {
                continue;
            }

            outPaths.emplace_back(path);
            CoTaskMemFree(path);
        }

        return !outPaths.empty();
    }

    std::filesystem::path MakeUniquePath(const std::filesystem::path& directory, const std::filesystem::path& fileName)
    {
        std::error_code ec;
        std::unordered_set<std::string> existingNames;
        bool directoryEnumerated = false;
        if (std::filesystem::exists(directory, ec) && !ec && std::filesystem::is_directory(directory, ec) && !ec)
        {
            directoryEnumerated = true;
            for (std::filesystem::directory_iterator it(directory, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                existingNames.insert(ToLowerAsciiCopy(it->path().filename().generic_string()));
            }
        }
        else
        {
            ec.clear();
        }

        auto nameExists = [&](const std::filesystem::path& name)
            {
                if (directoryEnumerated)
                {
                    return existingNames.find(ToLowerAsciiCopy(name.generic_string())) != existingNames.end();
                }

                ec.clear();
                return std::filesystem::exists(directory / name, ec) && !ec;
            };

        std::filesystem::path candidate = fileName;
        if (!nameExists(candidate))
        {
            return directory / candidate;
        }

        const std::filesystem::path stem = fileName.stem();
        const std::filesystem::path extension = fileName.extension();
        for (int index = 1; index < 1000; ++index)
        {
            std::filesystem::path suffix = stem;
            suffix += "_" + std::to_string(index);
            suffix += extension;
            candidate = suffix;
            if (!nameExists(candidate))
            {
                return directory / candidate;
            }
        }

        return directory / (stem.string() + "_copy" + extension.string());
    }

    std::string SanitizeAssetName(std::string name, std::string_view fallback)
    {
        for (char& ch : name)
        {
            if (!(std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_' || ch == '-' || ch == ' '))
            {
                ch = '_';
            }
        }

        const auto first = std::find_if_not(name.begin(), name.end(), [](char ch)
            {
                return std::isspace(static_cast<unsigned char>(ch)) != 0;
            });
        const auto last = std::find_if_not(name.rbegin(), name.rend(), [](char ch)
            {
                return std::isspace(static_cast<unsigned char>(ch)) != 0;
            }).base();

        if (first >= last)
        {
            return std::string(fallback);
        }

        return std::string(first, last);
    }

