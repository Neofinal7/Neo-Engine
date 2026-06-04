#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <thread>

#include "neo/core/JobSystem.h"

namespace Neo::Core
{
    struct AssetRecord
    {
        std::filesystem::path path;
        std::string relativePath;
        std::string fileName;
        std::string type;
        std::string status;
        std::string sizeLabel;
        std::string searchKeyLower;
        std::uintmax_t sizeBytes = 0;
        bool loaded = false;
        bool failed = false;
        bool queued = false;
    };

    class AssetDatabase
    {
    public:
        explicit AssetDatabase(JobSystem& jobSystem);
        ~AssetDatabase();

        void SetRoot(std::filesystem::path root);
        const std::filesystem::path& Root() const noexcept;

        void Refresh();
        void Shutdown();

        template <typename Fn>
        void VisitEntries(Fn&& fn) const
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (std::size_t index = 0; index < entries_.size(); ++index)
            {
                fn(entries_[index], index);
            }
        }

        std::uint64_t Generation() const noexcept;
        std::size_t EntryCount() const noexcept;
        std::uint64_t PendingLoads() const noexcept;

    private:
        struct RefreshState
        {
            std::atomic<std::uint64_t> pendingLoads{ 0 };
        };

        static std::string GuessAssetType(const std::filesystem::path& path);
        void FinishRefreshJob(const std::shared_ptr<RefreshState>& refreshState, bool retirePendingLoad) noexcept;
        void CancelOutstandingRefreshJobs() noexcept;

        JobSystem* jobSystem_ = nullptr;
        std::filesystem::path root_;
        mutable std::mutex mutex_;
        std::vector<AssetRecord> entries_;
        std::shared_ptr<RefreshState> activeRefreshState_{};
        std::atomic<std::uint64_t> generation_{ 0 };
        std::atomic<std::uint64_t> outstandingJobs_{ 0 };
        std::atomic<std::uint64_t> activeGeneration_{ 0 };
        std::atomic<bool> shuttingDown_{ false };
    };
}
