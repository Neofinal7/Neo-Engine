#include "neo/core/TaskGraph.h"

#include "neo/core/Log.h"
#include "neo/core/Platform.h"

#include <stdexcept>
#include <string>
#include <utility>

namespace Neo::Core
{
    TaskGraph::TaskGraph(std::size_t reserveTasks)
    {
        Reserve(reserveTasks);
    }

    TaskGraph::TaskId TaskGraph::AddTask(TaskFn fn)
    {
        PrepareForMutation("add tasks");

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
        PrepareForMutation("add dependencies");

        if (task >= definitions_.size() || prerequisite >= definitions_.size())
        {
            throw std::out_of_range("TaskGraph dependency references an invalid task id.");
        }

        if (task == prerequisite)
        {
            throw std::invalid_argument("TaskGraph tasks cannot depend on themselves.");
        }

        definitions_[prerequisite].dependents.push_back(task);
        ++definitions_[task].remainingPrerequisites;
    }

    void TaskGraph::Reserve(std::size_t taskCount)
    {
        PrepareForMutation("reserve task storage");
        definitions_.reserve(taskCount);
    }

    void TaskGraph::Clear() noexcept
    {
        definitions_.clear();
        execution_.reset();
    }

    void TaskGraph::Dispatch(JobSystem& jobSystem)
    {
        PrepareForMutation("dispatch a new execution");

        if (definitions_.empty())
        {
            NEO_LOG_DEBUG("TaskGraph", "Dispatch requested with no task definitions.");
            execution_.reset();
            return;
        }

        NEO_LOG_DEBUGF("TaskGraph", "Dispatching %zu task(s).", definitions_.size());

        // Validate the dependency graph before any worker can start. Runtime
        // active-task counts are inherently racy while roots are being queued,
        // so use a deterministic topological walk for cycle detection instead
        // of treating a transient zero count as a deadlock.
        std::vector<std::uint32_t> validationPrerequisites;
        validationPrerequisites.reserve(definitions_.size());
        std::vector<TaskId> validationReady;
        validationReady.reserve(definitions_.size());
        for (TaskDefinition& definition : definitions_)
        {
            validationPrerequisites.push_back(definition.remainingPrerequisites);
        }
        for (TaskId index = 0; index < validationPrerequisites.size(); ++index)
        {
            if (validationPrerequisites[index] == 0)
            {
                validationReady.push_back(index);
            }
        }

        std::size_t validatedTaskCount = 0;
        while (!validationReady.empty())
        {
            const TaskId index = validationReady.back();
            validationReady.pop_back();
            ++validatedTaskCount;

            for (TaskId dependentIndex : definitions_[index].dependents)
            {
                if (dependentIndex >= validationPrerequisites.size())
                {
                    continue;
                }

                if (validationPrerequisites[dependentIndex] > 0
                    && --validationPrerequisites[dependentIndex] == 0)
                {
                    validationReady.push_back(dependentIndex);
                }
            }
        }

        if (validatedTaskCount != definitions_.size())
        {
            NEO_LOG_ERROR("TaskGraph", "TaskGraph dispatch found a cyclic dependency graph.");
            throw std::logic_error("TaskGraph dispatch found a cyclic dependency graph.");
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

        std::size_t scheduledRoots = 0;
        for (TaskId index = 0; index < state->nodes.size(); ++index)
        {
            if (state->nodes[index]->remainingPrerequisites.load(std::memory_order_acquire) == 0)
            {
                ScheduleNode(state, index);
                ++scheduledRoots;
            }
        }

        if (scheduledRoots == 0)
        {
            NEO_LOG_ERROR("TaskGraph", "TaskGraph dispatch found no runnable root tasks.");
            MarkExecutionFailed(state, "TaskGraph deadlocked before execution: no tasks were runnable. Check for cyclic or unsatisfied dependencies.");
        }
    }

    void TaskGraph::Wait()
    {
        auto state = execution_;
        if (state == nullptr)
        {
            return;
        }

        std::size_t observedActivity = state->activityEpoch.load(std::memory_order_acquire);
        while (!state->complete.load(std::memory_order_acquire))
        {
            if (state->jobSystem != nullptr && state->jobSystem->TryExecuteOneJob())
            {
                observedActivity = state->activityEpoch.load(std::memory_order_acquire);
                continue;
            }

            state->activityEpoch.wait(observedActivity, std::memory_order_acquire);
            observedActivity = state->activityEpoch.load(std::memory_order_acquire);
        }

        std::string failureMessage;
        if (state->failed.load(std::memory_order_acquire))
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            failureMessage = state->failureMessage;
        }

        execution_.reset();

        if (!failureMessage.empty())
        {
            throw std::runtime_error(failureMessage);
        }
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

    void TaskGraph::PrepareForMutation(const char* action)
    {
        if (execution_ == nullptr)
        {
            return;
        }

        if (execution_->complete.load(std::memory_order_acquire))
        {
            if (execution_->failed.load(std::memory_order_acquire))
            {
                std::lock_guard<std::mutex> lock(execution_->mutex);
                throw std::runtime_error(execution_->failureMessage.empty()
                    ? "TaskGraph execution failed."
                    : execution_->failureMessage);
            }

            execution_.reset();
            return;
        }

        throw std::logic_error(std::string("Cannot ") + action + " while TaskGraph is executing.");
    }

    void TaskGraph::RecordExecutionFailure(const std::shared_ptr<ExecutionState>& state, std::string message)
    {
        if (state == nullptr)
        {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->failed.load(std::memory_order_acquire))
            {
                return;
            }

            state->failureMessage = std::move(message);
            state->failed.store(true, std::memory_order_release);
        }

        NEO_LOG_ERROR("TaskGraph", state->failureMessage);
        state->activityEpoch.fetch_add(1, std::memory_order_acq_rel);
        state->activityEpoch.notify_all();
    }

    void TaskGraph::MarkExecutionFailed(const std::shared_ptr<ExecutionState>& state, std::string message)
    {
        if (state == nullptr)
        {
            return;
        }

        bool reported = false;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (!state->failed.load(std::memory_order_acquire))
            {
                state->failureMessage = std::move(message);
                state->failed.store(true, std::memory_order_release);
                reported = true;
            }

            state->complete.store(true, std::memory_order_release);
        }

        if (reported)
        {
            NEO_LOG_ERROR("TaskGraph", state->failureMessage);
        }

        state->activityEpoch.fetch_add(1, std::memory_order_acq_rel);
        state->activityEpoch.notify_all();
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
            try
            {
                throw;
            }
            catch (const std::exception& exception)
            {
                NEO_LOG_ERRORF("TaskGraph", "Task %zu threw an exception: %s.", index, exception.what());
                RecordExecutionFailure(state, std::string("TaskGraph task failed: ") + exception.what());
            }
            catch (...)
            {
                NEO_LOG_ERRORF("TaskGraph", "Task %zu threw an unknown exception.", index);
                RecordExecutionFailure(state, "TaskGraph task failed with an unknown exception.");
            }
        }

        if (!state->failed.load(std::memory_order_acquire))
        {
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
        }

        const std::size_t remainingTasks = state->remainingTasks.fetch_sub(1, std::memory_order_acq_rel) - 1;
        const std::size_t activeTasks = state->activeTasks.fetch_sub(1, std::memory_order_acq_rel) - 1;
        state->activityEpoch.fetch_add(1, std::memory_order_acq_rel);
        state->activityEpoch.notify_all();

        if (remainingTasks == 0)
        {
            state->complete.store(true, std::memory_order_release);
            state->activityEpoch.fetch_add(1, std::memory_order_acq_rel);
            state->activityEpoch.notify_all();
            return;
        }

        if (state->failed.load(std::memory_order_acquire) && activeTasks == 0)
        {
            MarkExecutionFailed(state, "TaskGraph execution failed.");
        }
    }

    void TaskGraph::ScheduleNode(const std::shared_ptr<ExecutionState>& state, TaskId index)
    {
        if (state == nullptr
            || index >= state->nodes.size()
            || state->complete.load(std::memory_order_acquire)
            || state->failed.load(std::memory_order_acquire))
        {
            return;
        }

        state->activeTasks.fetch_add(1, std::memory_order_acq_rel);
        if (state->complete.load(std::memory_order_acquire)
            || state->failed.load(std::memory_order_acquire))
        {
            state->activeTasks.fetch_sub(1, std::memory_order_acq_rel);
            return;
        }

        state->activityEpoch.fetch_add(1, std::memory_order_acq_rel);
        state->activityEpoch.notify_all();

        if (state->jobSystem == nullptr)
        {
            NEO_LOG_DEBUGF("TaskGraph", "Executing task %zu synchronously because no JobSystem was provided.", index);
            ExecuteNode(state, index);
            return;
        }

        const bool queued = state->jobSystem->Enqueue([state, index]()
        {
            ExecuteNode(state, index);
        });

        if (!queued)
        {
            NEO_LOG_ERRORF("TaskGraph", "Could not queue task %zu because the JobSystem is not running.", index);
            const std::size_t activeTasks = state->activeTasks.fetch_sub(1, std::memory_order_acq_rel) - 1;
            RecordExecutionFailure(state, "TaskGraph could not schedule a task because the JobSystem is not running.");
            if (activeTasks == 0)
            {
                MarkExecutionFailed(state, "TaskGraph could not schedule a task because the JobSystem is not running.");
            }
        }
    }
}
