#pragma once

#include <atomic>
#include <cstddef>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "neo/core/JobSystem.h"
#include "neo/core/Memory.h"

namespace Neo::Core
{
    class TaskGraph
    {
    public:
        using TaskId = std::size_t;
        using TaskFn = std::function<void()>;

        explicit TaskGraph(std::size_t reserveTasks = 0);

        TaskId AddTask(TaskFn fn);
        TaskId AddTask(std::string name, TaskFn fn);
        void AddDependency(TaskId task, TaskId prerequisite);

        void Reserve(std::size_t taskCount);
        void Clear() noexcept;

        void Dispatch(JobSystem& jobSystem);
        void Wait();

        bool IsDispatched() const noexcept;
        bool IsComplete() const noexcept;
        std::size_t TaskCount() const noexcept;

    private:
        struct TaskNode
        {
            TaskFn fn;
            std::vector<TaskId> dependents;
            std::atomic<std::uint32_t> remainingPrerequisites{ 0 };
        };

        struct NodeDeleter
        {
            FixedBlockPool* pool = nullptr;
            void operator()(TaskNode* node) const noexcept;
        };

        struct ExecutionState
        {
            explicit ExecutionState(std::size_t taskCount);

            JobSystem* jobSystem = nullptr;
            FixedBlockPool nodePool;
            std::vector<std::unique_ptr<TaskNode, NodeDeleter>> nodes;
            std::atomic<std::size_t> remainingTasks{ 0 };
            std::atomic<std::size_t> activeTasks{ 0 };
            std::atomic<std::size_t> activityEpoch{ 0 };
            std::mutex mutex;
            std::atomic<bool> complete{ false };
            std::atomic<bool> failed{ false };
            std::string failureMessage;
        };

        struct TaskDefinition
        {
            TaskFn fn;
            std::vector<TaskId> dependents;
            std::uint32_t remainingPrerequisites = 0;
        };

        void PrepareForMutation(const char* action);
        static void RecordExecutionFailure(const std::shared_ptr<ExecutionState>& state, std::string message);
        static void MarkExecutionFailed(const std::shared_ptr<ExecutionState>& state, std::string message);
        static void ExecuteNode(const std::shared_ptr<ExecutionState>& state, TaskId index);
        static void ScheduleNode(const std::shared_ptr<ExecutionState>& state, TaskId index);

        std::vector<TaskDefinition> definitions_;
        std::shared_ptr<ExecutionState> execution_{};
    };
}
