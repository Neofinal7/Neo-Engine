#include "neo/core/Assets.h"
#include "neo/core/TaskGraph.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <string_view>
#include <system_error>
#include <utility>

namespace Neo::Core
{
    namespace
    {
        std::string ToLowerCopy(std::string_view text)
        {
            std::string lowered(text);
            std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
            return lowered;
        }

        std::string FormatAssetSize(std::uintmax_t bytes)
        {
            constexpr std::array<const char*, 4> units{ "B", "KB", "MB", "GB" };
            double value = static_cast<double>(bytes);
            std::size_t unitIndex = 0;
            while (value >= 1024.0 && unitIndex + 1 < units.size())
            {
                value /= 1024.0;
                ++unitIndex;
            }

            char buffer[64];
            if (unitIndex == 0)
            {
                std::snprintf(buffer, sizeof(buffer), "%.0f %s", value, units[unitIndex]);
            }
            else
            {
                std::snprintf(buffer, sizeof(buffer), "%.1f %s", value, units[unitIndex]);
            }

            return buffer;
        }

        bool HasSuffix(std::string_view text, std::string_view suffix)
        {
            return text.size() >= suffix.size()
                && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
        }

        std::string BuildSearchKey(const AssetRecord& record)
        {
            std::string key;
            key.reserve(record.fileName.size() + record.relativePath.size() + record.type.size() + 2);
            key += record.fileName;
            key.push_back('\n');
            key += record.relativePath;
            key.push_back('\n');
            key += record.type;
            return ToLowerCopy(key);
        }
    }

    AssetDatabase::AssetDatabase(JobSystem& jobSystem)
        : jobSystem_(&jobSystem)
    {
    }

    AssetDatabase::~AssetDatabase()
    {
        for (;;)
        {
            const std::uint64_t outstanding = outstandingJobs_.load(std::memory_order_acquire);
            if (outstanding == 0)
            {
                break;
            }

            outstandingJobs_.wait(outstanding, std::memory_order_acquire);
        }
    }

    void AssetDatabase::SetRoot(std::filesystem::path root)
    {
        root_ = std::move(root);
    }

    const std::filesystem::path& AssetDatabase::Root() const noexcept
    {
        return root_;
    }

    void AssetDatabase::Refresh()
    {
        if (jobSystem_ == nullptr)
        {
            return;
        }

        std::vector<AssetRecord> discoveredEntries;
        if (!root_.empty() && std::filesystem::exists(root_))
        {
            std::error_code ec;
            if (std::filesystem::is_directory(root_, ec) && !ec)
            {
                for (std::filesystem::recursive_directory_iterator it(root_, std::filesystem::directory_options::skip_permission_denied, ec), end;
                     it != end && !ec;
                     it.increment(ec))
                {
                    if (ec)
                    {
                        break;
                    }

                    const std::filesystem::directory_entry& entry = *it;
                    if (!entry.is_regular_file(ec) || ec)
                    {
                        ec.clear();
                        continue;
                    }

                    AssetRecord record{};
                    record.path = entry.path();
                    record.relativePath = root_.empty() ? record.path.generic_string() : record.path.lexically_relative(root_).generic_string();
                    record.fileName = record.path.filename().generic_string();
                    record.type = GuessAssetType(record.path);
                    record.status = "Queued";
                    record.sizeLabel = FormatAssetSize(0);
                    record.searchKeyLower = BuildSearchKey(record);
                    record.queued = true;
                    discoveredEntries.push_back(std::move(record));
                }
            }
        }

        const std::uint64_t scanGeneration = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
        activeGeneration_.store(scanGeneration, std::memory_order_release);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            entries_ = discoveredEntries;
        }

        pendingLoads_.fetch_add(discoveredEntries.size(), std::memory_order_acq_rel);
        outstandingJobs_.fetch_add(discoveredEntries.size(), std::memory_order_acq_rel);
        TaskGraph taskGraph(discoveredEntries.size());
        taskGraph.Reserve(discoveredEntries.size());
        for (std::size_t index = 0; index < discoveredEntries.size(); ++index)
        {
            taskGraph.AddTask([this, index, path = discoveredEntries[index].path, generation = scanGeneration]()
            {
                std::error_code ec;
                const std::uintmax_t fileSize = std::filesystem::file_size(path, ec);

                if (generation != activeGeneration_.load(std::memory_order_acquire))
                {
                    FinishRefreshJob();
                    return;
                }

                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (index < entries_.size() && entries_[index].path == path)
                    {
                        AssetRecord& loadedRecord = entries_[index];
                        loadedRecord.sizeBytes = ec ? 0 : fileSize;
                        loadedRecord.sizeLabel = !ec ? FormatAssetSize(fileSize) : FormatAssetSize(0);
                        loadedRecord.loaded = !ec;
                        loadedRecord.failed = static_cast<bool>(ec);
                        loadedRecord.queued = false;
                        loadedRecord.status = !ec ? "Loaded" : "Failed";
                    }
                }

                FinishRefreshJob();
            });
        }

        taskGraph.Dispatch(*jobSystem_);
    }

    void AssetDatabase::FinishRefreshJob() noexcept
    {
        pendingLoads_.fetch_sub(1, std::memory_order_acq_rel);
        outstandingJobs_.fetch_sub(1, std::memory_order_acq_rel);
        outstandingJobs_.notify_all();
    }

    std::uint64_t AssetDatabase::Generation() const noexcept
    {
        return activeGeneration_.load(std::memory_order_acquire);
    }

    std::size_t AssetDatabase::EntryCount() const noexcept
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.size();
    }

    std::uint64_t AssetDatabase::PendingLoads() const noexcept
    {
        return pendingLoads_.load(std::memory_order_acquire);
    }

    std::string AssetDatabase::GuessAssetType(const std::filesystem::path& path)
    {
        const std::string extension = ToLowerCopy(path.extension().generic_string());
        if (extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" || extension == ".dds")
        {
            return "Texture";
        }
        if (extension == ".neo-mesh" || extension == ".mesh")
        {
            const std::string fileName = ToLowerCopy(path.filename().generic_string());
            if (HasSuffix(fileName, ".fbx.neo-mesh")
                || HasSuffix(fileName, ".obj.neo-mesh")
                || HasSuffix(fileName, ".gltf.neo-mesh")
                || HasSuffix(fileName, ".glb.neo-mesh")
                || HasSuffix(fileName, ".mesh.neo-mesh")
                || HasSuffix(fileName, ".neo-mesh.neo-mesh"))
            {
                return "Data";
            }
            return "Mesh";
        }
        if (extension == ".fbx" || extension == ".obj" || extension == ".gltf" || extension == ".glb")
        {
            return "Source Mesh";
        }
        if (extension == ".wav" || extension == ".ogg" || extension == ".mp3" || extension == ".flac")
        {
            return "Audio";
        }
        if (extension == ".json" || extension == ".ini" || extension == ".txt" || extension == ".lua")
        {
            return "Data";
        }
        if (extension == ".neo-level")
        {
            return "Level";
        }
        if (extension == ".material" || extension == ".mat" || extension == ".hlsl" || extension == ".hlsl")
        {
            return "Material";
        }

        return "File";
    }
}
