#include "neo/core/TaskGraph.h"

#include "neo/core/Platform.h"

#include <chrono>
#include <utility>

namespace Neo::Core
{
    TaskGraph::TaskGraph(std::size_t reserveTasks)
    {
        Reserve(reserveTasks);
    }

    TaskGraph::TaskId TaskGraph::AddTask(TaskFn fn)
    {
        if (execution_ != nullptr && !execution_->complete.load(std::memory_order_acquire))
        {
            return definitions_.size();
        }

        definitions_.push_back(TaskDefinition{ std::move(fn), {}, 0 });
        return definitions_.size() - 1;
    }

    void TaskGraph::NodeDeleter::operator()(TaskNode* node) const noexcept
    {
        if (node == nullptr)
        {
            return;
        }

        node->~TaskNode();
        if (pool != nullptr)
        {
            pool->Free(node);
        }
    }

    TaskGraph::ExecutionState::ExecutionState(std::size_t taskCount)
        : nodePool(sizeof(TaskNode), taskCount)
    {
        nodes.reserve(taskCount);
    }

    TaskGraph::TaskId TaskGraph::AddTask(std::string name, TaskFn fn)
    {
        (void)name;
        return AddTask(std::move(fn));
    }

    void TaskGraph::AddDependency(TaskId task, TaskId prerequisite)
    {
        if (task >= definitions_.size() || prerequisite >= definitions_.size() || task == prerequisite)
        {
            return;
        }

        definitions_[prerequisite].dependents.push_back(task);
        ++definitions_[task].remainingPrerequisites;
    }

    void TaskGraph::Reserve(std::size_t taskCount)
    {
        definitions_.reserve(taskCount);
    }

    void TaskGraph::Clear() noexcept
    {
        definitions_.clear();
        execution_.reset();
    }

    void TaskGraph::Dispatch(JobSystem& jobSystem)
    {
        if (definitions_.empty())
        {
            execution_.reset();
            return;
        }

        auto state = std::make_shared<ExecutionState>(definitions_.size());
        state->jobSystem = &jobSystem;
        state->remainingTasks.store(definitions_.size(), std::memory_order_release);

        for (TaskDefinition& definition : definitions_)
        {
            void* storage = state->nodePool.Allocate();
            auto* node = new (storage) TaskNode();
            node->fn = std::move(definition.fn);
            node->dependents = std::move(definition.dependents);
            node->remainingPrerequisites.store(definition.remainingPrerequisites, std::memory_order_release);
            state->nodes.emplace_back(node, NodeDeleter{ &state->nodePool });
        }

        execution_ = state;
        definitions_.clear();

        for (TaskId index = 0; index < state->nodes.size(); ++index)
        {
            if (state->nodes[index]->remainingPrerequisites.load(std::memory_order_acquire) == 0)
            {
                ScheduleNode(state, index);
            }
        }
    }

    void TaskGraph::Wait()
    {
        auto state = execution_;
        if (state == nullptr)
        {
            return;
        }

        while (!state->complete.load(std::memory_order_acquire))
        {
            if (state->jobSystem != nullptr && state->jobSystem->TryExecuteOneJob())
            {
                continue;
            }

            std::unique_lock<std::mutex> lock(state->mutex);
            state->cv.wait_for(lock, std::chrono::milliseconds(1), [state]()
            {
                return state->complete.load(std::memory_order_acquire);
            });
        }

        execution_.reset();
    }

    bool TaskGraph::IsDispatched() const noexcept
    {
        return execution_ != nullptr;
    }

    bool TaskGraph::IsComplete() const noexcept
    {
        return execution_ == nullptr || execution_->complete.load(std::memory_order_acquire);
    }

    std::size_t TaskGraph::TaskCount() const noexcept
    {
        if (execution_ != nullptr)
        {
            return execution_->nodes.size();
        }

        return definitions_.size();
    }

    void TaskGraph::ExecuteNode(const std::shared_ptr<ExecutionState>& state, TaskId index)
    {
        if (state == nullptr || index >= state->nodes.size())
        {
            return;
        }

        TaskNode& node = *state->nodes[index];
        try
        {
            if (node.fn)
            {
                node.fn();
            }
        }
        catch (...)
        {
            Platform::DebugPrint("TaskGraph task threw an exception.\n");
        }

        for (TaskId dependentIndex : node.dependents)
        {
            if (dependentIndex >= state->nodes.size())
            {
                continue;
            }

            TaskNode& dependent = *state->nodes[dependentIndex];
            if (dependent.remainingPrerequisites.fetch_sub(1, std::memory_order_acq_rel) == 1)
            {
                ScheduleNode(state, dependentIndex);
            }
        }

        if (state->remainingTasks.fetch_sub(1, std::memory_order_acq_rel) == 1)
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->complete.store(true, std::memory_order_release);
            state->cv.notify_all();
        }
    }

    void TaskGraph::ScheduleNode(const std::shared_ptr<ExecutionState>& state, TaskId index)
    {
        if (state == nullptr || index >= state->nodes.size())
        {
            return;
        }

        if (state->jobSystem == nullptr)
        {
            ExecuteNode(state, index);
            return;
        }

        state->jobSystem->Enqueue([state, index]()
        {
            ExecuteNode(state, index);
        });
    }
}
