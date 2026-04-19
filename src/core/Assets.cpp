#include "neo/core/Assets.h"
#include "neo/core/TaskGraph.h"

#include <algorithm>
#include <cctype>
#include <system_error>
#include <thread>
#include <utility>

namespace Neo::Core
{
    namespace
    {
        std::string ToLowerCopy(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
            return text;
        }
    }

    AssetDatabase::AssetDatabase(JobSystem& jobSystem)
        : jobSystem_(&jobSystem)
    {
    }

    AssetDatabase::~AssetDatabase()
    {
        while (outstandingJobs_.load(std::memory_order_acquire) > 0)
        {
            std::this_thread::yield();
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

        std::vector<std::filesystem::path> discoveredFiles;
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

                    discoveredFiles.push_back(entry.path());
                }
            }
        }

        const std::uint64_t scanGeneration = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
        activeGeneration_.store(scanGeneration, std::memory_order_release);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            entries_.clear();
            entries_.reserve(discoveredFiles.size());

            for (const std::filesystem::path& filePath : discoveredFiles)
            {
                AssetRecord record{};
                record.path = filePath;
                record.relativePath = root_.empty() ? filePath.generic_string() : filePath.lexically_relative(root_).generic_string();
                record.fileName = filePath.filename().generic_string();
                record.type = GuessAssetType(filePath);
                record.status = "Queued";
                record.queued = true;
                entries_.push_back(std::move(record));
            }
        }

        pendingLoads_.store(discoveredFiles.size(), std::memory_order_release);
        outstandingJobs_.fetch_add(discoveredFiles.size(), std::memory_order_acq_rel);
        TaskGraph taskGraph(discoveredFiles.size());
        taskGraph.Reserve(discoveredFiles.size());
        for (std::size_t index = 0; index < discoveredFiles.size(); ++index)
        {
            taskGraph.AddTask(discoveredFiles[index].filename().generic_string(), [this, index, path = discoveredFiles[index], root = root_, generation = scanGeneration]()
            {
                AssetRecord loadedRecord{};
                loadedRecord.path = path;
                loadedRecord.relativePath = root.empty() ? path.generic_string() : path.lexically_relative(root).generic_string();
                loadedRecord.fileName = path.filename().generic_string();
                loadedRecord.type = GuessAssetType(path);

                std::error_code ec;
                const std::uintmax_t fileSize = std::filesystem::file_size(path, ec);
                if (!ec)
                {
                    loadedRecord.sizeBytes = fileSize;
                    loadedRecord.loaded = true;
                    loadedRecord.status = "Loaded";
                }
                else
                {
                    loadedRecord.failed = true;
                    loadedRecord.status = "Failed";
                }

                if (generation != activeGeneration_.load(std::memory_order_acquire))
                {
                    outstandingJobs_.fetch_sub(1, std::memory_order_acq_rel);
                    return;
                }

                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (index < entries_.size() && entries_[index].path == path)
                    {
                        entries_[index] = std::move(loadedRecord);
                    }
                }

                pendingLoads_.fetch_sub(1, std::memory_order_acq_rel);
                outstandingJobs_.fetch_sub(1, std::memory_order_acq_rel);
            });
        }

        taskGraph.Dispatch(*jobSystem_);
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
        if (extension == ".fbx" || extension == ".obj" || extension == ".gltf" || extension == ".glb" || extension == ".mesh")
        {
            return "Mesh";
        }
        if (extension == ".wav" || extension == ".ogg" || extension == ".mp3" || extension == ".flac")
        {
            return "Audio";
        }
        if (extension == ".json" || extension == ".ini" || extension == ".txt" || extension == ".lua" || extension == ".hlsl")
        {
            return "Data";
        }
        if (extension == ".material" || extension == ".mat")
        {
            return "Material";
        }

        return "File";
    }

    void AssetDatabase::QueueEntryLoad(std::size_t index, std::filesystem::path path, std::uint64_t generation)
    {
        const std::filesystem::path root = root_;
        jobSystem_->Enqueue([this, index, path = std::move(path), root, generation]()
        {
            AssetRecord loadedRecord{};
            loadedRecord.path = path;
            loadedRecord.relativePath = root.empty() ? path.generic_string() : path.lexically_relative(root).generic_string();
            loadedRecord.fileName = path.filename().generic_string();
            loadedRecord.type = GuessAssetType(path);

            std::error_code ec;
            const std::uintmax_t fileSize = std::filesystem::file_size(path, ec);
            if (!ec)
            {
                loadedRecord.sizeBytes = fileSize;
                loadedRecord.loaded = true;
                loadedRecord.status = "Loaded";
            }
            else
            {
                loadedRecord.failed = true;
                loadedRecord.status = "Failed";
            }

            if (generation != activeGeneration_.load(std::memory_order_acquire))
            {
                outstandingJobs_.fetch_sub(1, std::memory_order_acq_rel);
                return;
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (index < entries_.size() && entries_[index].path == path)
                {
                    entries_[index] = std::move(loadedRecord);
                }
            }

            pendingLoads_.fetch_sub(1, std::memory_order_acq_rel);
            outstandingJobs_.fetch_sub(1, std::memory_order_acq_rel);
        });
    }
}
