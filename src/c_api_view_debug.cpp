#include "runtime.hpp"

#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace lucid;
using namespace lucid::rt;

namespace
{
    lucid_status debug_unavailable(lucid_error *error)
    {
        return fail(error, LUCID_ERR_DEBUG_UNAVAILABLE,
                    "module was built without local debug information");
    }

    std::shared_ptr<TaskData> paused_task(Runtime *runtime, lucid_task task, lucid_error *error,
                                          lucid_status &status)
    {
        auto data = runtime ? runtime->get_task(task.token) : nullptr;
        if (!runtime || !data || !data->instance)
        {
            status = fail(error, LUCID_ERR_BAD_HANDLE, "task token is not valid");
            return nullptr;
        }
        if (!data->paused)
        {
            status = fail(error, LUCID_ERR_DEBUG_NOT_PAUSED, "task is not paused");
            return nullptr;
        }
        status = LUCID_OK;
        return data;
    }

    const Frame *debug_frame(const TaskData &task, std::uint32_t index)
    {
        const std::vector<Frame> &frames = task.execution.frames;
        if (index >= frames.size())
        {
            return nullptr;
        }
        return &frames[frames.size() - 1 - index];
    }

    std::vector<const LocalDebug *> live_locals(const Function &fn, const Frame &frame)
    {
        std::vector<const LocalDebug *> locals;
        if (frame.ip < fn.code_offset)
        {
            return locals;
        }
        const std::uint32_t relative = frame.ip - fn.code_offset;
        for (const LocalDebug &local : fn.local_debug)
        {
            if (local.start <= relative && relative < local.end &&
                local.slot < frame.locals.size())
            {
                locals.push_back(&local);
            }
        }
        return locals;
    }

    lucid_type type_token(Runtime &runtime, const ModuleData &module, TypeId type)
    {
        if (is_primitive(type))
        {
            return runtime.primitive(primitive_kind(type));
        }
        if (type.value < module.type_descs.size() && module.type_descs[type.value] &&
            module.type_descs[type.value]->token != 0)
        {
            return lucid_type{module.type_descs[type.value]->token};
        }
        return lucid_type{0};
    }

    lucid_status fill_debug_value(Runtime &runtime, TaskData &task, const Value &value,
                                  lucid_data_value *out);

    lucid_view make_view(Runtime &runtime, TaskData &task, const Value &value)
    {
        auto view = std::make_shared<DebugViewData>();
        view->task = task.token;
        view->instance = task.instance;
        view->value = value;
        std::uint64_t token = 0;
        {
            std::lock_guard<std::mutex> lock(runtime.mutex);
            token = runtime.views.create(view);
        }
        if (token != 0)
        {
            task.view_tokens.push_back(token);
        }
        return lucid_view{token};
    }

    lucid_status fill_debug_value(Runtime &runtime, TaskData &task, const Value &value,
                                  lucid_data_value *out)
    {
        std::memset(out, 0, sizeof(*out));
        const Module &module = task.instance->module->module;
        out->type = type_token(runtime, *task.instance->module, value.type);
        if (!type_index_valid(module, value.type) || value.type == TypeKind::None)
        {
            out->kind = LUCID_DATA_NONE;
            return LUCID_OK;
        }
        const TypeForm form = type_form(module, value.type);
        if (form == TypeForm::Primitive)
        {
            if (value.type == TypeKind::Bool)
            {
                out->kind = LUCID_DATA_BOOL;
                out->as.boolean = value.boolean ? 1 : 0;
            }
            else if (value.type == TypeKind::Int)
            {
                out->kind = LUCID_DATA_INT;
                out->as.integer = value.integer;
            }
            else if (value.type == TypeKind::Float)
            {
                out->kind = LUCID_DATA_FLOAT;
                out->as.floating = value.floating;
            }
            else if (value.type == TypeKind::String)
            {
                task.debug_text.push_back(value.string);
                const std::string &text = task.debug_text.back();
                out->kind = LUCID_DATA_STRING;
                out->as.string.data = text.data();
                out->as.string.length = text.size();
            }
            else
            {
                out->kind = LUCID_DATA_NONE;
            }
            return LUCID_OK;
        }
        if (form == TypeForm::Enum)
        {
            task.debug_text.emplace_back();
            if (value.tag < module.types[value.type.value].members.size())
            {
                task.debug_text.back() = module.types[value.type.value].members[value.tag];
            }
            out->kind = LUCID_DATA_ENUM;
            out->as.enumeration.member.data = task.debug_text.back().data();
            out->as.enumeration.member.length = task.debug_text.back().size();
            out->as.enumeration.ordinal = value.tag;
            return LUCID_OK;
        }
        if (form == TypeForm::Struct)
        {
            out->kind = LUCID_DATA_STRUCT;
            out->as.structure.type = out->type;
            out->as.structure.word_count = value.word_count;
            const std::uint32_t count = value.word_count < 8 ? value.word_count : 8;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                out->as.structure.words[i] = value.words[i];
            }
            return LUCID_OK;
        }
        if (form == TypeForm::Handle)
        {
            out->kind = LUCID_DATA_HANDLE;
            std::memcpy(&out->as.handle.bits, &value.integer, sizeof(out->as.handle.bits));
            out->as.handle.type = out->type;
            return LUCID_OK;
        }
        if (form == TypeForm::Class)
        {
            out->kind = LUCID_DATA_OBJECT;
            out->as.view = make_view(runtime, task, value);
            return out->as.view.token == 0
                       ? fail(nullptr, LUCID_ERR_OUT_OF_HOST_MEMORY, "view table is full")
                       : LUCID_OK;
        }
        if (form == TypeForm::Array || form == TypeForm::Tuple)
        {
            out->kind = form == TypeForm::Array ? LUCID_DATA_ARRAY : LUCID_DATA_TUPLE;
            out->as.view = make_view(runtime, task, value);
            return out->as.view.token == 0
                       ? fail(nullptr, LUCID_ERR_OUT_OF_HOST_MEMORY, "view table is full")
                       : LUCID_OK;
        }
        if (form == TypeForm::Map)
        {
            out->kind = LUCID_DATA_MAP;
            out->as.view = make_view(runtime, task, value);
            return out->as.view.token == 0
                       ? fail(nullptr, LUCID_ERR_OUT_OF_HOST_MEMORY, "view table is full")
                       : LUCID_OK;
        }
        if (form == TypeForm::Function)
        {
            out->kind = LUCID_DATA_CLOSURE;
            out->as.view = make_view(runtime, task, value);
            return LUCID_OK;
        }
        out->kind = LUCID_DATA_NONE;
        return LUCID_OK;
    }

    std::shared_ptr<DebugViewData> live_view(Runtime &runtime, lucid_view view, lucid_error *error,
                                             lucid_status &status)
    {
        auto data = runtime.views.get(view.token);
        if (!data || !data->instance)
        {
            status = fail(error, LUCID_ERR_BAD_HANDLE, "view token is not valid");
            return nullptr;
        }
        auto task = runtime.get_task(data->task);
        if (!task || !task->paused)
        {
            status = fail(error, LUCID_ERR_BAD_HANDLE, "view token is not valid");
            return nullptr;
        }
        status = LUCID_OK;
        return data;
    }

    const GcObject *class_object(const DebugViewData &data, lucid_error *error, lucid_status &status)
    {
        const Module &module = data.instance->module->module;
        if (!is_class_type(module, data.value.type) || data.value.integer <= 0)
        {
            status = fail(error, LUCID_ERR_BAD_HANDLE, "view token is not valid");
            return nullptr;
        }
        const std::uint32_t id = static_cast<std::uint32_t>(data.value.integer);
        if (id >= data.instance->heap.objects.size() || !data.instance->heap.objects[id].live)
        {
            status = fail(error, LUCID_ERR_BAD_HANDLE, "view token is not valid");
            return nullptr;
        }
        status = LUCID_OK;
        return &data.instance->heap.objects[id];
    }
} // namespace

extern "C" lucid_status lucid_view_field_count(lucid_runtime *runtime,
                                               lucid_view view,
                                               uint32_t *out_count,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_count must not be null");
    }
    lucid_status status = LUCID_OK;
    auto data = live_view(*reinterpret_cast<Runtime *>(runtime), view, error, status);
    if (!data)
    {
        return status;
    }
    const Module &module = data->instance->module->module;
    if (!is_class_type(module, data->value.type) || data->value.integer <= 0)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "view token is not valid");
    }
    const std::uint32_t id = static_cast<std::uint32_t>(data->value.integer);
    if (id >= data->instance->heap.objects.size() || !data->instance->heap.objects[id].live)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "view token is not valid");
    }
    *out_count = static_cast<std::uint32_t>(data->instance->heap.objects[id].fields.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_view_field_info(lucid_runtime *runtime,
                                              lucid_view view,
                                              uint32_t index,
                                              lucid_field_info *out_info,
                                              lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_info must not be null");
    }
    Runtime &self = *reinterpret_cast<Runtime *>(runtime);
    lucid_status status = LUCID_OK;
    auto data = live_view(self, view, error, status);
    if (!data)
    {
        return status;
    }
    const GcObject *object = class_object(*data, error, status);
    if (!object)
    {
        return status;
    }
    const Module &module = data->instance->module->module;
    if (index >= object->fields.size() || object->type.value >= module.types.size() ||
        index >= module.types[object->type.value].fields.size())
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "field index is out of range");
    }
    const StructFieldDesc &field = module.types[object->type.value].fields[index];
    out_info->name.data = field.name.data();
    out_info->name.length = field.name.size();
    out_info->type = type_token(self, *data->instance->module, field.type);
    return LUCID_OK;
}

extern "C" lucid_status lucid_view_get_field(lucid_runtime *runtime,
                                             lucid_view view,
                                             uint32_t index,
                                             lucid_data_value *out_value,
                                             lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_value must not be null");
    }
    Runtime &self = *reinterpret_cast<Runtime *>(runtime);
    lucid_status status = LUCID_OK;
    auto data = live_view(self, view, error, status);
    if (!data)
    {
        return status;
    }
    const GcObject *object = class_object(*data, error, status);
    if (!object)
    {
        return status;
    }
    if (index >= object->fields.size())
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "field index is out of range");
    }
    auto task = self.get_task(data->task);
    return fill_debug_value(self, *task, object->fields[index], out_value);
}

extern "C" lucid_status lucid_view_get_field_by_name(lucid_runtime *runtime,
                                                     lucid_view view,
                                                     lucid_str name,
                                                     lucid_data_value *out_value,
                                                     lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_value || !name.data)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid field arguments");
    }
    Runtime &self = *reinterpret_cast<Runtime *>(runtime);
    lucid_status status = LUCID_OK;
    auto data = live_view(self, view, error, status);
    if (!data)
    {
        return status;
    }
    const GcObject *object = class_object(*data, error, status);
    if (!object)
    {
        return status;
    }
    const Module &module = data->instance->module->module;
    const std::string wanted(name.data, name.data + name.length);
    const ModuleType &desc = module.types[object->type.value];
    for (std::size_t i = 0; i < desc.fields.size() && i < object->fields.size(); ++i)
    {
        if (desc.fields[i].name == wanted)
        {
            auto task = self.get_task(data->task);
            return fill_debug_value(self, *task, object->fields[i], out_value);
        }
    }
    return fail(error, LUCID_ERR_UNKNOWN_FIELD, "field was not found");
}

extern "C" lucid_status lucid_view_sequence_count(lucid_runtime *runtime,
                                                  lucid_view view,
                                                  uint32_t *out_count,
                                                  lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_count must not be null");
    }
    lucid_status status = LUCID_OK;
    auto data = live_view(*reinterpret_cast<Runtime *>(runtime), view, error, status);
    if (!data)
    {
        return status;
    }
    if (data->value.heap)
    {
        *out_count = static_cast<std::uint32_t>(data->value.heap->elements.size());
    }
    else
    {
        *out_count = static_cast<std::uint32_t>(data->value.items.size());
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_view_get_element(lucid_runtime *runtime,
                                               lucid_view view,
                                               uint32_t index,
                                               lucid_data_value *out_value,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_value must not be null");
    }
    Runtime &self = *reinterpret_cast<Runtime *>(runtime);
    lucid_status status = LUCID_OK;
    auto data = live_view(self, view, error, status);
    if (!data)
    {
        return status;
    }
    const std::vector<Value> *elements =
        data->value.heap ? &data->value.heap->elements : &data->value.items;
    if (index >= elements->size())
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "element index is out of range");
    }
    auto task = self.get_task(data->task);
    return fill_debug_value(self, *task, (*elements)[index], out_value);
}

extern "C" lucid_status lucid_view_map_count(lucid_runtime *runtime,
                                             lucid_view view,
                                             uint32_t *out_count,
                                             lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_count must not be null");
    }
    lucid_status status = LUCID_OK;
    auto data = live_view(*reinterpret_cast<Runtime *>(runtime), view, error, status);
    if (!data)
    {
        return status;
    }
    *out_count = data->value.heap ? static_cast<std::uint32_t>(data->value.heap->entries.size())
                                  : 0;
    return LUCID_OK;
}

extern "C" lucid_status lucid_view_get_map_entry(lucid_runtime *runtime,
                                                 lucid_view view,
                                                 uint32_t index,
                                                 lucid_data_value *out_key,
                                                 lucid_data_value *out_value,
                                                 lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_key || !out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "output pointers must not be null");
    }
    Runtime &self = *reinterpret_cast<Runtime *>(runtime);
    lucid_status status = LUCID_OK;
    auto data = live_view(self, view, error, status);
    if (!data || !data->value.heap)
    {
        return data ? fail(error, LUCID_ERR_BAD_HANDLE, "view token is not valid") : status;
    }
    if (index >= data->value.heap->entries.size())
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "map index is out of range");
    }
    auto task = self.get_task(data->task);
    status = fill_debug_value(self, *task, data->value.heap->entries[index].first, out_key);
    if (status != LUCID_OK)
    {
        return status;
    }
    return fill_debug_value(self, *task, data->value.heap->entries[index].second, out_value);
}

extern "C" lucid_status lucid_debug_set_breakpoint(lucid_runtime *runtime,
                                                   lucid_instance instance,
                                                   lucid_str source,
                                                   uint32_t line,
                                                   uint32_t *out_breakpoint_id,
                                                   lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_breakpoint_id || !source.data || line == 0)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid set_breakpoint arguments");
    }
    *out_breakpoint_id = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    if (data->busy.load())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is already executing");
    }
    const std::string path(source.data, source.data + source.length);
    bool known = false;
    for (const std::string &name : data->module->module.sources)
    {
        if (name == path)
        {
            known = true;
            break;
        }
    }
    if (!known)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "unknown source");
    }
    for (const Breakpoint &point : data->breakpoints)
    {
        if (point.source == path && point.line == line)
        {
            *out_breakpoint_id = point.id;
            return LUCID_OK;
        }
    }
    Breakpoint point;
    point.id = data->next_breakpoint++;
    point.source = path;
    point.line = line;
    data->breakpoints.push_back(point);
    *out_breakpoint_id = point.id;
    return LUCID_OK;
}

extern "C" lucid_status lucid_debug_set_instruction_breakpoint(lucid_runtime *runtime,
                                                              lucid_instance instance,
                                                              lucid_str function,
                                                              uint32_t instruction,
                                                              uint32_t *out_breakpoint_id,
                                                              lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_breakpoint_id || !function.data)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid set_breakpoint arguments");
    }
    *out_breakpoint_id = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    if (data->busy.load())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is already executing");
    }
    const std::string name(function.data, function.data + function.length);
    const Module &module = data->module->module;
    const Function *found = nullptr;
    for (const Function &fn : module.functions)
    {
        if (fn.name == name)
        {
            found = &fn;
            break;
        }
    }
    if (!found)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "unknown function");
    }
    if (instruction >= found->code_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "instruction is out of range");
    }
    for (const Breakpoint &point : data->breakpoints)
    {
        if (point.at_instruction && point.function == name && point.instruction == instruction)
        {
            *out_breakpoint_id = point.id;
            return LUCID_OK;
        }
    }
    Breakpoint point;
    point.id = data->next_breakpoint++;
    point.function = name;
    point.instruction = instruction;
    point.at_instruction = true;
    data->breakpoints.push_back(point);
    *out_breakpoint_id = point.id;
    return LUCID_OK;
}

extern "C" lucid_status lucid_debug_clear_breakpoint(lucid_runtime *runtime,
                                                     lucid_instance instance,
                                                     uint32_t breakpoint_id,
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
    if (data->busy.load())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is already executing");
    }
    for (auto it = data->breakpoints.begin(); it != data->breakpoints.end(); ++it)
    {
        if (it->id == breakpoint_id)
        {
            data->breakpoints.erase(it);
            return LUCID_OK;
        }
    }
    return fail(error, LUCID_ERR_BAD_HANDLE, "breakpoint id is not valid");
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
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    if (data->busy.load())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is already executing");
    }
    data->breakpoints.clear();
    return LUCID_OK;
}

extern "C" lucid_status lucid_debug_frame_count(lucid_runtime *runtime,
                                                lucid_task task,
                                                uint32_t *out_count,
                                                lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid frame_count arguments");
    }
    lucid_status status = LUCID_OK;
    auto data = paused_task(reinterpret_cast<Runtime *>(runtime), task, error, status);
    if (!data)
    {
        return status;
    }
    *out_count = static_cast<std::uint32_t>(data->execution.frames.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_debug_frame_info(lucid_runtime *runtime,
                                               lucid_task task,
                                               uint32_t frame_index,
                                               lucid_frame_info *out_info,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid frame_info arguments");
    }
    std::memset(out_info, 0, sizeof(*out_info));
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    lucid_status status = LUCID_OK;
    auto data = paused_task(self, task, error, status);
    if (!data)
    {
        return status;
    }
    const Frame *frame = debug_frame(*data, frame_index);
    if (!frame)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "frame index is out of range");
    }
    const Module &module = data->instance->module->module;
    const Function &fn = module.functions[frame->function];
    out_info->function.data = fn.name.data();
    out_info->function.length = fn.name.size();
    if (fn.source_index < module.sources.size())
    {
        out_info->source.data = module.sources[fn.source_index].data();
        out_info->source.length = module.sources[fn.source_index].size();
    }
    const std::uint32_t relative = frame->ip - fn.code_offset;
    if (relative < fn.lines.size())
    {
        out_info->line = fn.lines[relative].line;
        out_info->column = fn.lines[relative].column;
    }
    out_info->instruction = relative;
    return LUCID_OK;
}

extern "C" lucid_status lucid_debug_local_count(lucid_runtime *runtime,
                                                lucid_task task,
                                                uint32_t frame_index,
                                                uint32_t *out_count,
                                                lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid local_count arguments");
    }
    lucid_status status = LUCID_OK;
    auto data = paused_task(reinterpret_cast<Runtime *>(runtime), task, error, status);
    if (!data)
    {
        return status;
    }
    const Frame *frame = debug_frame(*data, frame_index);
    if (!frame)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "frame index is out of range");
    }
    const Function &fn = data->instance->module->module.functions[frame->function];
    if (fn.local_debug.empty())
    {
        return debug_unavailable(error);
    }
    *out_count = static_cast<std::uint32_t>(live_locals(fn, *frame).size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_debug_local_info(lucid_runtime *runtime,
                                               lucid_task task,
                                               uint32_t frame_index,
                                               uint32_t local_index,
                                               lucid_local_info *out_info,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid local_info arguments");
    }
    std::memset(out_info, 0, sizeof(*out_info));
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    lucid_status status = LUCID_OK;
    auto data = paused_task(self, task, error, status);
    if (!data)
    {
        return status;
    }
    const Frame *frame = debug_frame(*data, frame_index);
    if (!frame)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "frame index is out of range");
    }
    const Function &fn = data->instance->module->module.functions[frame->function];
    if (fn.local_debug.empty())
    {
        return debug_unavailable(error);
    }
    auto locals = live_locals(fn, *frame);
    if (local_index >= locals.size())
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "local index is out of range");
    }
    out_info->name.data = locals[local_index]->name.data();
    out_info->name.length = locals[local_index]->name.size();
    out_info->type = type_token(*self, *data->instance->module, locals[local_index]->type);
    return LUCID_OK;
}

extern "C" lucid_status lucid_debug_local_get(lucid_runtime *runtime,
                                              lucid_task task,
                                              uint32_t frame_index,
                                              uint32_t local_index,
                                              lucid_data_value *out_value,
                                              lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid local_get arguments");
    }
    std::memset(out_value, 0, sizeof(*out_value));
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    lucid_status status = LUCID_OK;
    auto data = paused_task(self, task, error, status);
    if (!data)
    {
        return status;
    }
    const Frame *frame = debug_frame(*data, frame_index);
    if (!frame)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "frame index is out of range");
    }
    const Function &fn = data->instance->module->module.functions[frame->function];
    if (fn.local_debug.empty())
    {
        return debug_unavailable(error);
    }
    auto locals = live_locals(fn, *frame);
    if (local_index >= locals.size())
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "local index is out of range");
    }
    return fill_debug_value(*self, *data, frame->locals[locals[local_index]->slot], out_value);
}
