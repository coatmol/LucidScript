#include "runtime.hpp"

#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include <vector>

using namespace lucid;
using namespace lucid::rt;

namespace
{
    bool status_is_trap(lucid_status status)
    {
        switch (status)
        {
        case LUCID_ERR_LIMIT_FUEL:
        case LUCID_ERR_LIMIT_MEMORY:
        case LUCID_ERR_LIMIT_STACK:
        case LUCID_ERR_TRAP_INDEX:
        case LUCID_ERR_TRAP_MISSING_KEY:
        case LUCID_ERR_TRAP_OPTIONAL:
        case LUCID_ERR_TRAP_OVERFLOW:
        case LUCID_ERR_TRAP_DIV_ZERO:
        case LUCID_ERR_TRAP_ASSERT:
        case LUCID_ERR_TRAP_CAST:
        case LUCID_ERR_HOST:
        case LUCID_ERR_HOST_RESULT:
        case LUCID_ERR_INTERNAL:
            return true;
        default:
            return false;
        }
    }

    void suspended_frame_list(const InstanceData &data,
                              std::vector<const std::vector<Frame> *> &frames)
    {
        frames.clear();
        frames.reserve(data.tasks.size());
        for (const std::shared_ptr<TaskData> &task : data.tasks)
        {
            if (task)
            {
                frames.push_back(&task->execution.frames);
            }
        }
    }

    void drop_task(Runtime *runtime, const std::shared_ptr<TaskData> &task)
    {
        if (!task)
        {
            return;
        }
        InstanceData *instance = task->instance;
        task->instance = nullptr;
        if (instance)
        {
            std::vector<std::shared_ptr<TaskData>> &tasks = instance->tasks;
            for (auto it = tasks.begin(); it != tasks.end(); ++it)
            {
                if (it->get() == task.get())
                {
                    tasks.erase(it);
                    break;
                }
            }
        }
        std::uint64_t token = task->token;
        task->token = 0;
        if (token != 0)
        {
            std::lock_guard<std::mutex> lock(runtime->mutex);
            runtime->tasks.release(token);
        }
    }

    void publish_result(InstanceData *data, Value &result, lucid_value *out_result)
    {
        if (result.type == TypeKind::String)
        {
            data->last_result_string = std::move(result.string);
            out_result->kind = LUCID_VALUE_STRING;
            out_result->as.string.data = data->last_result_string.data();
            out_result->as.string.length = data->last_result_string.size();
            return;
        }
        fill_value(data->module.get(), result, nullptr, out_result);
    }

    void account_suspended(InstanceData *data, VmExecution &execution)
    {
        std::uint64_t used = instance_memory_bytes(*data);
        std::uint64_t heap = data->heap.used;
        if (used > std::numeric_limits<std::uint64_t>::max() - heap)
        {
            used = std::numeric_limits<std::uint64_t>::max();
        }
        else
        {
            used += heap;
        }
        execution.budget.limit = data->limits.memory_bytes;
        execution.budget.used = used;
    }
} // namespace

extern "C" lucid_status lucid_call(lucid_runtime *runtime,
                                   lucid_instance instance,
                                   lucid_str export_name,
                                   const lucid_value *arguments,
                                   uint32_t argument_count,
                                   uint64_t fuel,
                                   lucid_run_outcome *out_outcome,
                                   lucid_task *out_task,
                                   lucid_value *out_result,
                                   lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_outcome || !out_task || !out_result ||
        !str_slice_valid(export_name) || (!arguments && argument_count > 0))
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid call arguments");
    }
    *out_outcome = LUCID_RUN_DONE;
    out_task->token = 0;
    *out_result = lucid_value_none();
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    std::string name = str_to_std(export_name);
    if (!is_valid_utf8(name))
    {
        return fail(error, LUCID_ERR_INVALID_UTF8, "export name is not valid UTF-8");
    }
    if (data->poisoned)
    {
        return fail(error, LUCID_ERR_POISONED, "instance is poisoned");
    }
    BusyGuard guard(data.get());
    if (!guard.ok())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is already executing");
    }
    if (data->poisoned)
    {
        return fail(error, LUCID_ERR_POISONED, "instance is poisoned");
    }
    const Module &mod = data->module->module;
    int export_index = find_export_index(mod, name);
    if (export_index < 0)
    {
        return fail(error, LUCID_ERR_UNKNOWN_EXPORT, "unknown export '" + name + "'");
    }
    const Export &ex = mod.exports[static_cast<std::size_t>(export_index)];
    if (ex.function >= mod.functions.size())
    {
        return fail(error, LUCID_ERR_BAD_MODULE, "export references an invalid function");
    }
    const Function &fn = mod.functions[ex.function];
    if (argument_count != fn.signature.params.size())
    {
        return fail(error, LUCID_ERR_TYPE_MISMATCH,
                    "argument count does not match export signature");
    }
    std::vector<Value> args;
    args.reserve(argument_count);
    for (uint32_t i = 0; i < argument_count; ++i)
    {
        Value converted;
        lucid_status status = LUCID_OK;
        std::string message;
        if (!value_from_lucid(mod, arguments[i], fn.signature.params[i], converted, status,
                              message, self))
        {
            return fail(error, status, message);
        }
        args.push_back(std::move(converted));
    }

    data->last_result_string.clear();
    std::vector<const std::vector<Frame> *> suspended;
    suspended_frame_list(*data, suspended);
    std::vector<std::pair<std::string, std::uint32_t>> stops;
    std::vector<std::pair<std::string, std::uint32_t>> instruction_stops;
    for (const Breakpoint &point : data->breakpoints)
    {
        if (point.at_instruction)
        {
            instruction_stops.emplace_back(point.function, point.instruction);
        }
        else
        {
            stops.emplace_back(point.source, point.line);
        }
    }
    VmContext context;
    context.module = &mod;
    context.state = &data->state;
    HostBridge bridge;
    bridge.instance = data.get();
    bridge.module = &mod;
    context.callbacks.context = &bridge;
    context.callbacks.call_host = host_bridge_call;
    context.max_stack_depth = data->limits.max_stack_depth;
    context.memory_limit = data->limits.memory_bytes;
    context.base_memory = instance_memory_bytes(*data);
    context.heap = &data->heap;
    context.suspended_frames = &suspended;
    context.debug_breakpoints = stops.empty() ? nullptr : &stops;
    context.debug_instruction_breakpoints =
        instruction_stops.empty() ? nullptr : &instruction_stops;
    context.debug_enabled = !stops.empty() || !instruction_stops.empty();

    VmExecution execution;
    VmError vm_error;
    lucid_status status = vm_start(context, ex.function, args, execution, vm_error);
    if (status == LUCID_OK)
    {
        status = vm_run(context, execution, fuel, vm_error);
    }
    if (status != LUCID_OK)
    {
        if (status_is_trap(status))
        {
            data->poisoned = true;
        }
        out_task->token = 0;
        *out_result = lucid_value_none();
        fill_error_obj(error, status, vm_error.message, vm_error.source, vm_error.line,
                       vm_error.column, &vm_error);
        if (error)
        {
            error->status = status;
        }
        return status;
    }
    if (execution.suspended)
    {
        try
        {
            auto task = std::make_shared<TaskData>();
            task->instance = data.get();
            task->execution = std::move(execution);
            data->tasks.push_back(task);
            std::uint64_t token = 0;
            {
                std::lock_guard<std::mutex> lock(self->mutex);
                token = self->tasks.create(task);
            }
            if (token == 0)
            {
                data->tasks.pop_back();
                return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "task table is full");
            }
            task->token = token;
            task->paused = false;
            *out_outcome = LUCID_RUN_SUSPENDED;
            out_task->token = token;
            *out_result = lucid_value_none();
            return LUCID_OK;
        }
        catch (const std::bad_alloc &)
        {
            return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to suspend task");
        }
    }

    if (execution.debug_paused)
    {
        try
        {
            auto task = std::make_shared<TaskData>();
            task->instance = data.get();
            task->execution = std::move(execution);
            task->paused = true;
            data->tasks.push_back(task);
            std::uint64_t token = 0;
            {
                std::lock_guard<std::mutex> lock(self->mutex);
                token = self->tasks.create(task);
            }
            if (token == 0)
            {
                data->tasks.pop_back();
                return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "task table is full");
            }
            task->token = token;
            *out_outcome = LUCID_RUN_PAUSED;
            out_task->token = token;
            *out_result = lucid_value_none();
            return LUCID_OK;
        }
        catch (const std::bad_alloc &)
        {
            return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to pause task");
        }
    }

    *out_outcome = LUCID_RUN_DONE;
    out_task->token = 0;
    publish_result(data.get(), execution.result, out_result);
    return LUCID_OK;
}

extern "C" lucid_status lucid_task_run(lucid_runtime *runtime,
                                       lucid_task task,
                                       uint64_t fuel,
                                       lucid_step_mode step,
                                       lucid_run_outcome *out_outcome,
                                       lucid_value *out_result,
                                       lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_outcome || !out_result)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid task_run arguments");
    }
    *out_outcome = LUCID_RUN_DONE;
    *out_result = lucid_value_none();
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto task_data = self->get_task(task.token);
    if (!task_data || !task_data->instance)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
    }
    if (step != LUCID_STEP_CONTINUE && step != LUCID_STEP_INTO && step != LUCID_STEP_OVER &&
        step != LUCID_STEP_OUT)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "step mode is not valid");
    }
    if (step != LUCID_STEP_CONTINUE && !task_data->paused)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "step mode requires a paused task");
    }
    InstanceData *data = task_data->instance;
    if (task_data->finished)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "task has finished");
    }
    if (data->poisoned)
    {
        return fail(error, LUCID_ERR_POISONED, "instance is poisoned");
    }
    BusyGuard guard(data);
    if (!guard.ok())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is already executing");
    }
    if (!task_data->instance || data->poisoned)
    {
        if (!task_data->instance)
        {
            return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
        }
        return fail(error, LUCID_ERR_POISONED, "instance is poisoned");
    }

    data->last_result_string.clear();
    for (std::uint64_t token : task_data->view_tokens)
    {
        self->views.release(token);
    }
    task_data->view_tokens.clear();
    task_data->debug_text.clear();
    std::vector<const std::vector<Frame> *> suspended;
    suspended_frame_list(*data, suspended);
    account_suspended(data, task_data->execution);
    std::vector<std::pair<std::string, std::uint32_t>> stops;
    std::vector<std::pair<std::string, std::uint32_t>> instruction_stops;
    for (const Breakpoint &point : data->breakpoints)
    {
        if (point.at_instruction)
        {
            instruction_stops.emplace_back(point.function, point.instruction);
        }
        else
        {
            stops.emplace_back(point.source, point.line);
        }
    }
    VmContext context;
    context.module = &data->module->module;
    context.state = &data->state;
    HostBridge bridge;
    bridge.instance = data;
    bridge.module = &data->module->module;
    context.callbacks.context = &bridge;
    context.callbacks.call_host = host_bridge_call;
    context.max_stack_depth = data->limits.max_stack_depth;
    context.memory_limit = data->limits.memory_bytes;
    context.base_memory = instance_memory_bytes(*data);
    context.heap = &data->heap;
    context.suspended_frames = &suspended;
    context.debug_breakpoints = stops.empty() ? nullptr : &stops;
    context.debug_instruction_breakpoints =
        instruction_stops.empty() ? nullptr : &instruction_stops;
    context.debug_stepping = step != LUCID_STEP_CONTINUE;
    context.debug_mode = static_cast<std::uint32_t>(step);
    context.debug_enabled =
        context.debug_stepping || !stops.empty() || !instruction_stops.empty();
    if (!task_data->execution.frames.empty())
    {
        const Frame &frame = task_data->execution.frames.back();
        const Function &fn = data->module->module.functions[frame.function];
        const std::uint32_t relative = frame.ip - fn.code_offset;
        context.debug_origin_depth =
            static_cast<std::uint32_t>(task_data->execution.frames.size());
        context.debug_origin_line = relative < fn.lines.size() ? fn.lines[relative].line : 0;
    }

    VmError vm_error;
    lucid_status status = vm_run(context, task_data->execution, fuel, vm_error);
    if (status != LUCID_OK)
    {
        if (status_is_trap(status))
        {
            data->poisoned = true;
        }
        drop_task(self, task_data);
        *out_result = lucid_value_none();
        fill_error_obj(error, status, vm_error.message, vm_error.source, vm_error.line,
                       vm_error.column, &vm_error);
        if (error)
        {
            error->status = status;
        }
        return status;
    }
    if (task_data->execution.debug_paused)
    {
        task_data->paused = true;
        *out_outcome = LUCID_RUN_PAUSED;
        *out_result = lucid_value_none();
        return LUCID_OK;
    }
    if (task_data->execution.suspended)
    {
        task_data->paused = false;
        *out_outcome = LUCID_RUN_SUSPENDED;
        *out_result = lucid_value_none();
        return LUCID_OK;
    }
    task_data->paused = false;
    task_data->finished = true;
    *out_outcome = LUCID_RUN_DONE;
    publish_result(data, task_data->execution.result, out_result);
    return LUCID_OK;
}

extern "C" lucid_status lucid_task_release(lucid_runtime *runtime,
                                           lucid_task task,
                                           lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime must not be null");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto task_data = self->get_task(task.token);
    if (!task_data || task_data->token == 0)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
    }
    InstanceData *instance = task_data->instance;
    if (instance)
    {
        BusyGuard guard(instance);
        if (!guard.ok())
        {
            return fail(error, LUCID_ERR_BUSY, "instance is already executing");
        }
        drop_task(self, task_data);
        return LUCID_OK;
    }
    drop_task(self, task_data);
    return LUCID_OK;
}
