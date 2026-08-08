#include "neo/core/Assets.h"
#include "neo/core/Log.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <deque>
#include <latch>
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
        NEO_LOG_DEBUG("Assets", "Asset database created.");
    }

    AssetDatabase::~AssetDatabase()
    {
        Shutdown();
    }

    void AssetDatabase::SetRoot(std::filesystem::path root)
    {
        root_ = std::move(root);
        NEO_LOG_INFOF("Assets", "Asset database root set to %s.", root_.generic_string().c_str());
    }

    const std::filesystem::path& AssetDatabase::Root() const noexcept
    {
        return root_;
    }

    void AssetDatabase::Refresh()
    {
        if (jobSystem_ == nullptr
            || jobSystem_->WorkerCount() == 0
            || shuttingDown_.load(std::memory_order_acquire))
        {
            NEO_LOG_DEBUG("Assets", "Asset refresh skipped because the database is unavailable or shutting down.");
            return;
        }

        NEO_LOG_INFOF("Assets", "Refreshing asset database from %s.", root_.empty() ? "<empty root>" : root_.generic_string().c_str());

        std::vector<AssetRecord> discoveredEntries;
        bool scanFailed = false;
        std::error_code rootEc;
        const bool rootExists = !root_.empty() && std::filesystem::exists(root_, rootEc);
        if (rootEc)
        {
            NEO_LOG_ERRORF("Assets", "Could not inspect asset root %s: %s.", root_.generic_string().c_str(), rootEc.message().c_str());
            return;
        }

        if (rootExists)
        {
            std::error_code ec;
            const bool rootIsDirectory = std::filesystem::is_directory(root_, ec);
            if (!rootIsDirectory || ec)
            {
                scanFailed = true;
            }
            else
            {
                const std::uint32_t workerCount = jobSystem_ != nullptr ? std::max(1u, jobSystem_->WorkerCount()) : 1u;
                if (workerCount <= 1)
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
                    scanFailed = static_cast<bool>(ec);
                }
                else
                {
                    std::mutex directoryMutex;
                    std::mutex discoveredMutex;
                    std::deque<std::filesystem::path> pendingDirectories;
                    pendingDirectories.push_back(root_);
                    std::atomic<std::size_t> pendingDirectoryCount{ 1 };
                    std::atomic<bool> scanFailedParallel{ false };
                    const std::uint32_t backgroundWorkerCount = workerCount;
                    std::latch scanCompletion(static_cast<std::ptrdiff_t>(backgroundWorkerCount));

                    auto flushEntries = [&](std::vector<AssetRecord>& localEntries)
                    {
                        if (localEntries.empty())
                        {
                            return;
                        }

                        std::lock_guard<std::mutex> lock(discoveredMutex);
                        discoveredEntries.insert(
                            discoveredEntries.end(),
                            std::make_move_iterator(localEntries.begin()),
                            std::make_move_iterator(localEntries.end()));
                        localEntries.clear();
                    };

                    auto scanWorker = [&]()
                    {
                        std::vector<AssetRecord> localEntries;
                        localEntries.reserve(128);

                        while (true)
                        {
                            if (scanFailedParallel.load(std::memory_order_acquire))
                            {
                                break;
                            }

                            std::filesystem::path directory;
                            bool hasDirectory = false;
                            {
                                std::lock_guard<std::mutex> lock(directoryMutex);
                                if (!pendingDirectories.empty())
                                {
                                    directory = std::move(pendingDirectories.front());
                                    pendingDirectories.pop_front();
                                    hasDirectory = true;
                                }
                            }

                            if (!hasDirectory)
                            {
                                if (scanFailedParallel.load(std::memory_order_acquire)
                                    || pendingDirectoryCount.load(std::memory_order_acquire) == 0)
                                {
                                    break;
                                }

                                std::this_thread::yield();
                                continue;
                            }

                            std::error_code dirEc;
                            for (std::filesystem::directory_iterator it(directory, std::filesystem::directory_options::skip_permission_denied, dirEc), end;
                                 it != end && !dirEc;
                                 it.increment(dirEc))
                            {
                                const std::filesystem::directory_entry& entry = *it;
                                if (entry.is_directory(dirEc) && !dirEc)
                                {
                                    if (scanFailedParallel.load(std::memory_order_acquire))
                                    {
                                        break;
                                    }

                                    std::lock_guard<std::mutex> lock(directoryMutex);
                                    if (!scanFailedParallel.load(std::memory_order_relaxed))
                                    {
                                        pendingDirectories.push_back(entry.path());
                                        pendingDirectoryCount.fetch_add(1, std::memory_order_acq_rel);
                                    }
                                    continue;
                                }

                                if (!entry.is_regular_file(dirEc) || dirEc)
                                {
                                    dirEc.clear();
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
                                localEntries.push_back(std::move(record));

                                if (localEntries.size() >= 128)
                                {
                                    flushEntries(localEntries);
                                }
                            }

                            std::size_t expectedPending = pendingDirectoryCount.load(std::memory_order_acquire);
                            while (expectedPending > 0
                                && !pendingDirectoryCount.compare_exchange_weak(
                                    expectedPending,
                                    expectedPending - 1,
                                    std::memory_order_acq_rel,
                                    std::memory_order_acquire))
                            {
                            }

                            if (dirEc)
                            {
                                scanFailedParallel.store(true, std::memory_order_release);
                            }
                        }

                        flushEntries(localEntries);
                    };

                    for (std::uint32_t workerIndex = 0; workerIndex < backgroundWorkerCount; ++workerIndex)
                    {
                        const bool queued = jobSystem_->Enqueue([&scanWorker, &scanCompletion, &scanFailedParallel, &directoryMutex, &pendingDirectories, &pendingDirectoryCount]()
                        {
                            try
                            {
                                scanWorker();
                            }
                            catch (...)
                            {
                                scanFailedParallel.store(true, std::memory_order_release);
                                std::lock_guard<std::mutex> lock(directoryMutex);
                                pendingDirectories.clear();
                                pendingDirectoryCount.store(0, std::memory_order_release);
                            }
                            scanCompletion.count_down();
                        });

                        if (!queued)
                        {
                            scanFailedParallel.store(true, std::memory_order_release);
                            scanCompletion.count_down();
                        }
                    }

                    while (!scanCompletion.try_wait())
                    {
                        if (jobSystem_->TryExecuteOneJob())
                        {
                            continue;
                        }

                        std::this_thread::yield();
                    }

                    scanFailed = scanFailedParallel.load(std::memory_order_acquire);
                }
            }
        }

        if (scanFailed)
        {
            NEO_LOG_ERRORF("Assets", "Asset scan failed for %s.", root_.generic_string().c_str());
            return;
        }

        NEO_LOG_INFOF("Assets", "Asset scan discovered %zu file(s).", discoveredEntries.size());

        std::sort(discoveredEntries.begin(), discoveredEntries.end(), [](const AssetRecord& lhs, const AssetRecord& rhs)
        {
            return lhs.relativePath < rhs.relativePath;
        });

        const std::uint64_t scanGeneration = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
        auto refreshState = std::make_shared<RefreshState>();
        refreshState->pendingLoads.store(discoveredEntries.size(), std::memory_order_release);
        activeGeneration_.store(scanGeneration, std::memory_order_release);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            entries_ = discoveredEntries;
            activeRefreshState_ = refreshState;
        }

        outstandingJobs_.fetch_add(discoveredEntries.size(), std::memory_order_acq_rel);
        for (std::size_t index = 0; index < discoveredEntries.size(); ++index)
        {
            const bool queued = jobSystem_->Enqueue([this, index, path = discoveredEntries[index].path, generation = scanGeneration, refreshState]()
            {
                try
                {
                    std::error_code ec;
                    const std::uintmax_t fileSize = std::filesystem::file_size(path, ec);

                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        if (generation == activeGeneration_.load(std::memory_order_acquire)
                            && index < entries_.size()
                            && entries_[index].path == path)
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

                    if (ec)
                    {
                        NEO_LOG_WARNINGF("Assets", "Could not read asset size for %s: %s.", path.generic_string().c_str(), ec.message().c_str());
                    }

                }
                catch (const std::exception& exception)
                {
                    NEO_LOG_ERRORF("Assets", "Asset metadata load failed for %s: %s.", path.generic_string().c_str(), exception.what());
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (generation == activeGeneration_.load(std::memory_order_acquire)
                        && index < entries_.size()
                        && entries_[index].path == path)
                    {
                        AssetRecord& failedRecord = entries_[index];
                        failedRecord.sizeBytes = 0;
                        failedRecord.sizeLabel = FormatAssetSize(0);
                        failedRecord.loaded = false;
                        failedRecord.failed = true;
                        failedRecord.queued = false;
                        failedRecord.status = "Failed";
                    }
                }
                catch (...)
                {
                    NEO_LOG_ERRORF("Assets", "Asset metadata load failed for %s with an unknown exception.", path.generic_string().c_str());
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (generation == activeGeneration_.load(std::memory_order_acquire)
                        && index < entries_.size()
                        && entries_[index].path == path)
                    {
                        AssetRecord& failedRecord = entries_[index];
                        failedRecord.sizeBytes = 0;
                        failedRecord.sizeLabel = FormatAssetSize(0);
                        failedRecord.loaded = false;
                        failedRecord.failed = true;
                        failedRecord.queued = false;
                        failedRecord.status = "Failed";
                    }
                }
                FinishRefreshJob(refreshState, true);
            });

            if (!queued)
            {
                NEO_LOG_ERRORF("Assets", "Could not queue metadata load for %s.", discoveredEntries[index].path.generic_string().c_str());
                std::lock_guard<std::mutex> lock(mutex_);
                if (scanGeneration == activeGeneration_.load(std::memory_order_acquire)
                    && index < entries_.size()
                    && entries_[index].path == discoveredEntries[index].path)
                {
                    AssetRecord& failedRecord = entries_[index];
                    failedRecord.sizeBytes = 0;
                    failedRecord.sizeLabel = FormatAssetSize(0);
                    failedRecord.loaded = false;
                    failedRecord.failed = true;
                    failedRecord.queued = false;
                    failedRecord.status = "Failed";
                }
                FinishRefreshJob(refreshState, true);
            }
        }
    }

    void AssetDatabase::Shutdown()
    {
        if (jobSystem_ == nullptr && shuttingDown_.load(std::memory_order_acquire))
        {
            return;
        }

        NEO_LOG_INFOF("Assets", "Shutting down asset database. OutstandingJobs=%llu.", static_cast<unsigned long long>(outstandingJobs_.load(std::memory_order_acquire)));
        const bool wasShuttingDown = shuttingDown_.exchange(true, std::memory_order_acq_rel);
        if (!wasShuttingDown)
        {
            const std::uint64_t canceledGeneration = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
            activeGeneration_.store(canceledGeneration, std::memory_order_release);
            std::lock_guard<std::mutex> lock(mutex_);
            activeRefreshState_.reset();
        }

        while (outstandingJobs_.load(std::memory_order_acquire) > 0)
        {
            if (jobSystem_ == nullptr || jobSystem_->WorkerCount() == 0)
            {
                CancelOutstandingRefreshJobs();
                break;
            }

            if (jobSystem_->TryExecuteOneJob())
            {
                continue;
            }

            const std::uint64_t outstanding = outstandingJobs_.load(std::memory_order_acquire);
            if (outstanding == 0)
            {
                break;
            }

            outstandingJobs_.wait(outstanding, std::memory_order_acquire);
        }

        jobSystem_ = nullptr;
        NEO_LOG_INFO("Assets", "Asset database stopped.");
    }

    void AssetDatabase::FinishRefreshJob(const std::shared_ptr<RefreshState>& refreshState, bool retirePendingLoad) noexcept
    {
        if (retirePendingLoad && refreshState != nullptr)
        {
            std::size_t pending = refreshState->pendingLoads.load(std::memory_order_acquire);
            while (pending > 0
                && !refreshState->pendingLoads.compare_exchange_weak(
                    pending,
                    pending - 1,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire))
            {
            }
        }

        std::size_t outstanding = outstandingJobs_.load(std::memory_order_acquire);
        while (outstanding > 0
            && !outstandingJobs_.compare_exchange_weak(
                outstanding,
                outstanding - 1,
                std::memory_order_acq_rel,
                std::memory_order_acquire))
        {
        }
        outstandingJobs_.notify_all();
    }

    void AssetDatabase::CancelOutstandingRefreshJobs() noexcept
    {
        std::lock_guard<std::mutex> lock(mutex_);
        activeRefreshState_.reset();
        outstandingJobs_.store(0, std::memory_order_release);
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
        std::shared_ptr<RefreshState> refreshState;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            refreshState = activeRefreshState_;
        }

        return refreshState != nullptr ? refreshState->pendingLoads.load(std::memory_order_acquire) : 0;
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
        if (extension == ".material" || extension == ".mat" || extension == ".hlsl")
        {
            return "Material";
        }

        return "File";
    }
}
