#include "runtime.hpp"

#include <cstring>

using namespace lucid;
using namespace lucid::rt;

namespace
{
    lucid_status invalid_view(lucid_runtime *runtime, lucid_error *error)
    {
        if (!runtime)
        {
            return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime must not be null");
        }
        return fail(error, LUCID_ERR_BAD_HANDLE, "view token is not valid");
    }

    lucid_status debug_unavailable(lucid_error *error)
    {
        return fail(error, LUCID_ERR_DEBUG_UNAVAILABLE,
                    "debugging is not available in this build");
    }
} // namespace

extern "C" lucid_status lucid_view_field_count(lucid_runtime *runtime,
                                               lucid_view view,
                                               uint32_t *out_count,
                                               lucid_error *error)
{
    (void)view;
    clear_error_obj(error);
    if (!out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_count must not be null");
    }
    return invalid_view(runtime, error);
}

extern "C" lucid_status lucid_view_field_info(lucid_runtime *runtime,
                                              lucid_view view,
                                              uint32_t index,
                                              lucid_field_info *out_info,
                                              lucid_error *error)
{
    (void)view;
    (void)index;
    clear_error_obj(error);
    if (!out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_info must not be null");
    }
    return invalid_view(runtime, error);
}

extern "C" lucid_status lucid_view_get_field(lucid_runtime *runtime,
                                             lucid_view view,
                                             uint32_t index,
                                             lucid_data_value *out_value,
                                             lucid_error *error)
{
    (void)view;
    (void)index;
    clear_error_obj(error);
    if (!out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_value must not be null");
    }
    return invalid_view(runtime, error);
}

extern "C" lucid_status lucid_view_get_field_by_name(lucid_runtime *runtime,
                                                     lucid_view view,
                                                     lucid_str name,
                                                     lucid_data_value *out_value,
                                                     lucid_error *error)
{
    (void)view;
    (void)name;
    clear_error_obj(error);
    if (!out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_value must not be null");
    }
    return invalid_view(runtime, error);
}

extern "C" lucid_status lucid_view_sequence_count(lucid_runtime *runtime,
                                                  lucid_view view,
                                                  uint32_t *out_count,
                                                  lucid_error *error)
{
    (void)view;
    clear_error_obj(error);
    if (!out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_count must not be null");
    }
    return invalid_view(runtime, error);
}

extern "C" lucid_status lucid_view_get_element(lucid_runtime *runtime,
                                               lucid_view view,
                                               uint32_t index,
                                               lucid_data_value *out_value,
                                               lucid_error *error)
{
    (void)view;
    (void)index;
    clear_error_obj(error);
    if (!out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_value must not be null");
    }
    return invalid_view(runtime, error);
}

extern "C" lucid_status lucid_view_map_count(lucid_runtime *runtime,
                                             lucid_view view,
                                             uint32_t *out_count,
                                             lucid_error *error)
{
    (void)view;
    clear_error_obj(error);
    if (!out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_count must not be null");
    }
    return invalid_view(runtime, error);
}

extern "C" lucid_status lucid_view_get_map_entry(lucid_runtime *runtime,
                                                 lucid_view view,
                                                 uint32_t index,
                                                 lucid_data_value *out_key,
                                                 lucid_data_value *out_value,
                                                 lucid_error *error)
{
    (void)view;
    (void)index;
    clear_error_obj(error);
    if (!out_key || !out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "output pointers must not be null");
    }
    return invalid_view(runtime, error);
}

extern "C" lucid_status lucid_debug_set_breakpoint(lucid_runtime *runtime,
                                                   lucid_instance instance,
                                                   lucid_str source,
                                                   uint32_t line,
                                                   uint32_t *out_breakpoint_id,
                                                   lucid_error *error)
{
    (void)source;
    (void)line;
    clear_error_obj(error);
    if (!runtime || !out_breakpoint_id)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid set_breakpoint arguments");
    }
    *out_breakpoint_id = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    if (!self->get_instance(instance.token))
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    return debug_unavailable(error);
}

extern "C" lucid_status lucid_debug_clear_breakpoint(lucid_runtime *runtime,
                                                     lucid_instance instance,
                                                     uint32_t breakpoint_id,
                                                     lucid_error *error)
{
    (void)breakpoint_id;
    clear_error_obj(error);
    if (!runtime)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime must not be null");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    if (!self->get_instance(instance.token))
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    return debug_unavailable(error);
}

extern "C" lucid_status lucid_debug_clear_breakpoints(lucid_runtime *runtime,
                                                      lucid_instance instance,
                                                      lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime must not be null");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    if (!self->get_instance(instance.token))
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    return debug_unavailable(error);
}

extern "C" lucid_status lucid_debug_frame_count(lucid_runtime *runtime,
                                                lucid_task task,
                                                uint32_t *out_count,
                                                lucid_error *error)
{
    (void)task;
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid frame_count arguments");
    }
    return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
}

extern "C" lucid_status lucid_debug_frame_info(lucid_runtime *runtime,
                                               lucid_task task,
                                               uint32_t frame_index,
                                               lucid_frame_info *out_info,
                                               lucid_error *error)
{
    (void)task;
    (void)frame_index;
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid frame_info arguments");
    }
    return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
}

extern "C" lucid_status lucid_debug_local_count(lucid_runtime *runtime,
                                                lucid_task task,
                                                uint32_t frame_index,
                                                uint32_t *out_count,
                                                lucid_error *error)
{
    (void)task;
    (void)frame_index;
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid local_count arguments");
    }
    return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
}

extern "C" lucid_status lucid_debug_local_info(lucid_runtime *runtime,
                                               lucid_task task,
                                               uint32_t frame_index,
                                               uint32_t local_index,
                                               lucid_local_info *out_info,
                                               lucid_error *error)
{
    (void)task;
    (void)frame_index;
    (void)local_index;
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid local_info arguments");
    }
    return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
}

extern "C" lucid_status lucid_debug_local_get(lucid_runtime *runtime,
                                              lucid_task task,
                                              uint32_t frame_index,
                                              uint32_t local_index,
                                              lucid_data_value *out_value,
                                              lucid_error *error)
{
    (void)task;
    (void)frame_index;
    (void)local_index;
    clear_error_obj(error);
    if (!runtime || !out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid local_get arguments");
    }
    std::memset(out_value, 0, sizeof(*out_value));
    return fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
}
