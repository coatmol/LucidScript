#include "runtime.hpp"

#include <cstring>
#include <new>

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

    *out_outcome = LUCID_RUN_DONE;
    out_task->token = 0;
    Value &result = execution.result;
    if (result.type == TypeKind::String)
    {
        data->last_result_string = std::move(result.string);
        out_result->kind = LUCID_VALUE_STRING;
        out_result->as.string.data = data->last_result_string.data();
        out_result->as.string.length = data->last_result_string.size();
    }
    else
    {
        fill_value(data->module.get(), result, nullptr, out_result);
    }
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
    (void)fuel;
    (void)step;
    clear_error_obj(error);
    if (!runtime || !out_outcome || !out_result)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid task_run arguments");
    }
    *out_outcome = LUCID_RUN_DONE;
    *out_result = lucid_value_none();
    if (task.token == 0)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
    }
    return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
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
    if (task.token == 0)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
    }
    return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
}
