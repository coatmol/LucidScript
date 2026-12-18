#include "runtime.hpp"

#include <cstring>
#include <new>

using namespace lucid;
using namespace lucid::rt;

namespace
{
    bool import_name_matches(const std::string &declared_qualified, const std::string &declared_simple,
                             const std::string &supplied)
    {
        return supplied == declared_qualified || supplied == declared_simple;
    }
} // namespace

extern "C" lucid_status lucid_instance_create(lucid_runtime *runtime,
                                              lucid_module module,
                                              const lucid_limits *limits,
                                              const lucid_host_import *imports,
                                              uint32_t import_count,
                                              lucid_instance *out_instance,
                                              lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_instance || (!imports && import_count > 0))
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid instance create arguments");
    }
    out_instance->token = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto module_data = self->get_module(module.token);
    if (!module_data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    lucid_limits effective = lucid_limits_default();
    if (limits)
    {
        if (limits->reserved != 0)
        {
            return fail(error, LUCID_ERR_INVALID_ARGUMENT, "limits.reserved must be zero");
        }
        effective = *limits;
    }
    try
    {
        const Module &mod = module_data->module;
        std::vector<HostBinding> bindings(mod.imports.size());
        for (std::size_t i = 0; i < mod.imports.size(); ++i)
        {
            const HostImport &imp = mod.imports[i];
            const std::string qualified = metadata_name(mod.name, imp.name);
            bool found = false;
            for (uint32_t j = 0; j < import_count; ++j)
            {
                if (!str_slice_valid(imports[j].name))
                {
                    return fail(error, LUCID_ERR_INVALID_ARGUMENT,
                                "host import name has a null data pointer");
                }
                std::string supplied = str_to_std(imports[j].name);
                if (!is_valid_utf8(supplied))
                {
                    return fail(error, LUCID_ERR_INVALID_UTF8,
                                "host import name is not valid UTF-8");
                }
                if (found)
                {
                    continue;
                }
                if (import_name_matches(qualified, imp.name, supplied))
                {
                    if (!imports[j].function)
                    {
                        return fail(error, LUCID_ERR_INVALID_ARGUMENT,
                                    "host import '" + qualified + "' has a null function");
                    }
                    bindings[i].function = imports[j].function;
                    bindings[i].context = imports[j].context;
                    found = true;
                }
            }
            if (!found)
            {
                return fail(error, LUCID_ERR_MISSING_IMPORT,
                            "missing host binding for import '" + qualified + "'");
            }
        }

        auto instance = std::make_shared<InstanceData>();
        instance->module = module_data;
        instance->limits = effective;
        instance->imports = std::move(bindings);
        instance->state.reserve(mod.states.size());
        for (const StateField &field : mod.states)
        {
            Value value = Value::from_constant(mod, field.default_value);
            if (value.type != field.type)
            {
                value = Value::default_for(mod, field.type);
            }
            instance->state.push_back(std::move(value));
        }
        instance->base_bytes = instance_memory_bytes(*instance);
        if (instance->base_bytes > effective.memory_bytes)
        {
            return fail(error, LUCID_ERR_LIMIT_MEMORY,
                        "instance default state exceeds the memory limit");
        }
        // Instance memory is computed live from state and result storage, so
        // base_bytes is informational only.
        std::uint64_t token = 0;
        {
            std::lock_guard<std::mutex> lock(self->mutex);
            token = self->instances.create(instance);
        }
        if (token == 0)
        {
            return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "instance table is full");
        }
        out_instance->token = token;
    }
    catch (const std::bad_alloc &)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to create instance");
    }
    catch (...)
    {
        return fail(error, LUCID_ERR_INTERNAL, "failed to create instance");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_instance_destroy(lucid_runtime *runtime,
                                               lucid_instance instance,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime must not be null");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    bool expected = false;
    if (!data->busy.compare_exchange_strong(expected, true))
    {
        return fail(error, LUCID_ERR_BUSY, "instance is executing");
    }
    bool released = false;
    {
        std::lock_guard<std::mutex> lock(self->mutex);
        std::vector<std::shared_ptr<TaskData>> pending = std::move(data->tasks);
        for (std::shared_ptr<TaskData> &task : pending)
        {
            if (!task)
            {
                continue;
            }
            std::uint64_t token = task->token;
            task->instance = nullptr;
            task->token = 0;
            if (token != 0)
            {
                self->tasks.release(token);
            }
        }
        released = self->instances.release(instance.token);
    }
    data->busy.store(false);
    if (!released)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_instance_get_info(lucid_runtime *runtime,
                                                lucid_instance instance,
                                                lucid_instance_info *out_info,
                                                lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid instance info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    std::memset(out_info, 0, sizeof(*out_info));
    out_info->flags = data->poisoned ? static_cast<uint32_t>(LUCID_INSTANCE_POISONED) : 0u;
    out_info->task_count = data->tasks.size() > 0xffffffffu
                               ? 0xffffffffu
                               : static_cast<uint32_t>(data->tasks.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_instance_get_limits(lucid_runtime *runtime,
                                                  lucid_instance instance,
                                                  lucid_limits *out_limits,
                                                  lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_limits)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid get_limits arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    *out_limits = data->limits;
    return LUCID_OK;
}

extern "C" lucid_status lucid_instance_set_limits(lucid_runtime *runtime,
                                                  lucid_instance instance,
                                                  const lucid_limits *limits,
                                                  lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !limits)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid set_limits arguments");
    }
    if (limits->reserved != 0)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "limits.reserved must be zero");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    if (data->busy.load())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is executing");
    }
    data->limits = *limits;
    return LUCID_OK;
}

extern "C" lucid_status lucid_instance_get_state(lucid_runtime *runtime,
                                                 lucid_instance instance,
                                                 lucid_str name,
                                                 lucid_value *out_value,
                                                 lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_value || !str_slice_valid(name))
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid get_state arguments");
    }
    std::memset(out_value, 0, sizeof(*out_value));
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    if (data->busy.load())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is executing");
    }
    if (data->poisoned)
    {
        return fail(error, LUCID_ERR_POISONED, "instance is poisoned");
    }
    std::string field_name = str_to_std(name);
    if (!is_valid_utf8(field_name))
    {
        return fail(error, LUCID_ERR_INVALID_UTF8, "state name is not valid UTF-8");
    }
    const Module &mod = data->module->module;
    int index = find_state_index(mod, field_name);
    if (index < 0)
    {
        return fail(error, LUCID_ERR_UNKNOWN_STATE, "unknown state field '" + field_name + "'");
    }
    const StateField &field = mod.states[static_cast<std::size_t>(index)];
    if (!field.abi_compatible)
    {
        return fail(error, LUCID_ERR_UNSUPPORTED_TYPE,
                    "state field '" + field_name + "' is not host-accessible");
    }
    const Value &value = data->state[static_cast<std::size_t>(index)];
    if (value.type == TypeKind::String)
    {
        // The string lives in the instance state slot, so the borrowed slice
        // stays valid until the next mutating call or destruction.
        out_value->kind = LUCID_VALUE_STRING;
        out_value->as.string.data = value.string.data();
        out_value->as.string.length = value.string.size();
    }
    else
    {
        fill_value(data->module.get(), value, nullptr, out_value);
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_instance_set_state(lucid_runtime *runtime,
                                                 lucid_instance instance,
                                                 lucid_str name,
                                                 const lucid_value *value,
                                                 lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !value || !str_slice_valid(name))
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid set_state arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    if (data->busy.load())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is executing");
    }
    if (data->poisoned)
    {
        return fail(error, LUCID_ERR_POISONED, "instance is poisoned");
    }
    std::string field_name = str_to_std(name);
    if (!is_valid_utf8(field_name))
    {
        return fail(error, LUCID_ERR_INVALID_UTF8, "state name is not valid UTF-8");
    }
    const Module &mod = data->module->module;
    int index = find_state_index(mod, field_name);
    if (index < 0)
    {
        return fail(error, LUCID_ERR_UNKNOWN_STATE, "unknown state field '" + field_name + "'");
    }
    const StateField &field = mod.states[static_cast<std::size_t>(index)];
    if (!field.abi_compatible)
    {
        return fail(error, LUCID_ERR_UNSUPPORTED_TYPE,
                    "state field '" + field_name + "' is not host-accessible");
    }
    Value converted;
    lucid_status status = LUCID_OK;
    std::string message;
    if (!value_from_lucid(mod, *value, field.type, converted, status, message, self))
    {
        return fail(error, status, message);
    }
    std::size_t slot = static_cast<std::size_t>(index);
    std::uint64_t required = instance_memory_bytes_with(*data, slot, &converted);
    if (required > data->limits.memory_bytes)
    {
        return fail(error, LUCID_ERR_LIMIT_MEMORY, "instance memory limit exceeded");
    }
    data->last_result_string.clear();
    data->state[slot] = std::move(converted);
    return LUCID_OK;
}
