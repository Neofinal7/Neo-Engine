#include "EngineAppCommon.h"

#include <neo/core/Log.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <unordered_set>

#include <shobjidl.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace Neo::Engine::Internal
{
    void ThrowIfFailed(HRESULT hr, const char* message)
    {
        if (FAILED(hr))
        {
            std::ostringstream stream;
            stream << (message != nullptr ? message : "Operation failed.")
                << " HRESULT=0x"
                << std::hex
                << std::uppercase
                << static_cast<unsigned long>(hr);
            const std::string errorMessage = stream.str();
            NEO_LOG_ERROR("D3D12", errorMessage);
            throw std::runtime_error(errorMessage);
        }
    }

    std::wstring Utf8ToWide(std::string_view text)
    {
        if (text.empty())
        {
            return {};
        }

        if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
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

    D3D12_RESOURCE_BARRIER UavBarrier(ID3D12Resource* resource)
    {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        barrier.UAV.pResource = resource;
        return barrier;
    }

    void TraceImpl(const char* fmt, ...)
    {
        char buffer[1024];
        va_list list;
        va_start(list, fmt);
        vsnprintf(buffer, sizeof(buffer), fmt, list);
        va_end(list);

        NEO_LOG_TRACE("Physics", buffer);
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
            for (std::filesystem::directory_iterator it(directory, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                existingNames.insert(ToLowerAsciiCopy(it->path().filename().generic_string()));
            }
            directoryEnumerated = !ec;
            if (!directoryEnumerated)
            {
                existingNames.clear();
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

        std::filesystem::path fallback = stem;
        fallback += "_copy";
        fallback += extension;
        if (!nameExists(fallback))
        {
            return directory / fallback;
        }

        for (int index = 1; index < 100000; ++index)
        {
            std::filesystem::path collisionFallback = stem;
            collisionFallback += "_copy_" + std::to_string(index);
            collisionFallback += extension;
            if (!nameExists(collisionFallback))
            {
                return directory / collisionFallback;
            }
        }

        return directory / (stem.string() + "_" + std::to_string(::GetTickCount64()) + extension.string());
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
            name = std::string(fallback);
            if (name.empty())
            {
                name = "Asset";
            }
        }
        else
        {
            name = std::string(first, last);
        }

        while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
        {
            name.back() = '_';
        }

        std::string comparison = name;
        std::transform(comparison.begin(), comparison.end(), comparison.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
        const std::size_t extensionSeparator = comparison.find('.');
        const std::string deviceName = comparison.substr(0, extensionSeparator);
        if (deviceName == "con" || deviceName == "prn" || deviceName == "aux" || deviceName == "nul"
            || (deviceName.size() == 4
                && (deviceName.starts_with("com") || deviceName.starts_with("lpt"))
                && deviceName.back() >= '1'
                && deviceName.back() <= '9'))
        {
            name.insert(name.begin(), '_');
        }

        return name;
    }
}
