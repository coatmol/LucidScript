#include "runtime.hpp"

#include <cstdlib>
#include <cstring>
#include <new>

using namespace lucid;
using namespace lucid::rt;

namespace
{
    void copy_text(char *dst, std::size_t cap, const char *source, std::uint32_t &flags)
    {
        if (!dst || cap == 0)
        {
            return;
        }
        std::size_t length = 0;
        if (source)
        {
            length = std::strlen(source);
        }
        std::size_t max_len = cap - 1;
        bool truncated = length > max_len;
        if (truncated)
        {
            length = max_len;
            while (length > 0 &&
                   (static_cast<unsigned char>(source[length]) & 0xC0u) == 0x80u)
            {
                --length;
            }
        }
        if (length > 0)
        {
            std::memcpy(dst, source, length);
        }
        dst[length] = '\0';
        if (truncated)
        {
            flags |= LUCID_ERROR_TRUNCATED;
        }
    }
} // namespace

extern "C" const char *lucid_version_string(void)
{
    return "1.0.0";
}

extern "C" lucid_status lucid_runtime_create(lucid_runtime **out_runtime, lucid_error *error)
{
    clear_error_obj(error);
    if (!out_runtime)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "out_runtime must not be null");
    }
    *out_runtime = nullptr;
    try
    {
        *out_runtime = reinterpret_cast<lucid_runtime *>(new Runtime());
    }
    catch (const std::bad_alloc &)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to allocate runtime");
    }
    catch (...)
    {
        return fail(error, LUCID_ERR_INTERNAL, "failed to create runtime");
    }
    return LUCID_OK;
}

extern "C" void lucid_runtime_destroy(lucid_runtime *runtime)
{
    if (!runtime)
    {
        return;
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    for (auto &entry : self->buffers)
    {
        std::free(entry.first);
    }
    self->buffers.clear();
    delete self;
}

extern "C" lucid_status lucid_runtime_get_stats(lucid_runtime *runtime,
                                               lucid_runtime_stats *out_stats,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_stats)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime and out_stats must not be null");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    std::memset(out_stats, 0, sizeof(*out_stats));
    std::lock_guard<std::mutex> lock(self->mutex);
    out_stats->live_modules = self->modules.live;
    out_stats->live_instances = self->instances.live;
    out_stats->live_tasks = 0;
    out_stats->live_snapshots = self->snapshots.live;
    out_stats->live_reports = self->reports.live;
    out_stats->live_buffers = static_cast<std::uint32_t>(self->buffers.size());
    self->modules.for_each_live([&](const ModuleData &data) {
        out_stats->module_bytes += data.encoded_size;
    });
    self->instances.for_each_live([&](const InstanceData &data) {
        out_stats->instance_bytes += instance_memory_bytes(data);
    });
    self->snapshots.for_each_live([&](const SnapshotData &data) {
        out_stats->snapshot_bytes += data.bytes;
    });
    for (const auto &entry : self->buffers)
    {
        out_stats->buffer_bytes += entry.second;
    }
    return LUCID_OK;
}

extern "C" void lucid_bytes_release(lucid_runtime *runtime, lucid_bytes *bytes)
{
    if (!runtime || !bytes)
    {
        return;
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    self->release_buffer(bytes);
}

extern "C" void lucid_error_set_message(lucid_error *error, lucid_status status,
                                        const char *message)
{
    if (!error)
    {
        return;
    }
    std::memset(error, 0, sizeof(*error));
    if (status == LUCID_OK)
    {
        return;
    }
    error->status = status;
    copy_text(error->message, sizeof(error->message), message, error->flags);
}

extern "C" lucid_status lucid_module_load(lucid_runtime *runtime, const void *bytes,
                                          size_t length, lucid_module *out_module,
                                          lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_module || (!bytes && length > 0))
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid module load arguments");
    }
    out_module->token = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    try
    {
        const std::uint8_t *data = static_cast<const std::uint8_t *>(bytes);
        ModuleLoadResult loaded = load_module(data, length);
        if (loaded.status == LoadStatus::UnsupportedFormat)
        {
            return fail(error, LUCID_ERR_UNSUPPORTED_FORMAT, loaded.message);
        }
        if (loaded.status != LoadStatus::Ok)
        {
            return fail(error, LUCID_ERR_BAD_MODULE, loaded.message);
        }
        auto module_data = std::make_shared<ModuleData>(std::move(loaded.module), length);
        std::uint64_t token = 0;
        {
            std::lock_guard<std::mutex> lock(self->mutex);
            self->bind_module_types(*module_data);
            token = self->modules.create(module_data);
        }
        if (token == 0)
        {
            return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "module table is full");
        }
        out_module->token = token;
    }
    catch (const std::bad_alloc &)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to load module");
    }
    catch (...)
    {
        return fail(error, LUCID_ERR_INTERNAL, "failed to load module");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_release(lucid_runtime *runtime, lucid_module module,
                                             lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime must not be null");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    std::lock_guard<std::mutex> lock(self->mutex);
    if (!self->modules.release(module.token))
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_get_info(lucid_runtime *runtime, lucid_module module,
                                              lucid_module_details *out_details,
                                              lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_details)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid module info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    std::memset(out_details, 0, sizeof(*out_details));
    const Module &m = data->module;
    out_details->format_major = m.format_major;
    out_details->format_minor = m.format_minor;
    out_details->flags = m.flags;
    out_details->state_count = static_cast<std::uint32_t>(m.states.size());
    out_details->export_count = static_cast<std::uint32_t>(m.exports.size());
    out_details->import_count = static_cast<std::uint32_t>(m.imports.size());
    out_details->class_count = 0;
    std::uint32_t struct_count = 0;
    std::uint32_t enum_count = 0;
    for (const ModuleType &type : m.types)
    {
        if (type.form == TypeForm::Struct)
        {
            ++struct_count;
        }
        else if (type.form == TypeForm::Enum)
        {
            ++enum_count;
        }
    }
    out_details->struct_count = struct_count;
    out_details->enum_count = enum_count;
    out_details->function_count = static_cast<std::uint32_t>(m.functions.size());
    out_details->source_count = static_cast<std::uint32_t>(m.sources.size());
    out_details->name.data = m.name.data();
    out_details->name.length = m.name.size();
    out_details->source_hash.data = m.source_hash.data();
    out_details->source_hash.length = m.source_hash.size();
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_manifest_json(lucid_runtime *runtime, lucid_module module,
                                                   uint32_t flags, lucid_bytes *out_json,
                                                   lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_json || flags != 0)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid manifest arguments");
    }
    out_json->data = nullptr;
    out_json->length = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    try
    {
        std::string json = manifest_json(*data);
        lucid_status status = LUCID_OK;
        lucid_bytes buffer = self->make_buffer(json.data(), json.size(), status);
        if (status != LUCID_OK)
        {
            return fail(error, status, "failed to allocate manifest buffer");
        }
        *out_json = buffer;
    }
    catch (const std::bad_alloc &)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to build manifest");
    }
    catch (...)
    {
        return fail(error, LUCID_ERR_INTERNAL, "failed to build manifest");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_source_count(lucid_runtime *runtime, lucid_module module,
                                                  uint32_t *out_count, lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid source count arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    *out_count = static_cast<std::uint32_t>(data->module.sources.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_source_name(lucid_runtime *runtime, lucid_module module,
                                                 uint32_t index, lucid_str *out_name,
                                                 lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_name)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid source name arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    if (index >= data->module.sources.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "source index is out of bounds");
    }
    const std::string &name = data->module.sources[index];
    out_name->data = name.data();
    out_name->length = name.size();
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_find_type(lucid_runtime *runtime, lucid_module module,
                                               lucid_str qualified_name, lucid_type *out_type,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_type || !str_slice_valid(qualified_name))
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid find_type arguments");
    }
    out_type->token = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    std::string name = str_to_std(qualified_name);
    if (!is_valid_utf8(name))
    {
        return fail(error, LUCID_ERR_INVALID_UTF8, "type name is not valid UTF-8");
    }
    auto found = data->types_by_name.find(name);
    if (found == data->types_by_name.end() || !found->second)
    {
        return fail(error, LUCID_ERR_UNKNOWN_TYPE, "type '" + name + "' was not found");
    }
    out_type->token = found->second->token;
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_state_count(lucid_runtime *runtime, lucid_module module,
                                                 uint32_t *out_count, lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid state count arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    *out_count = static_cast<std::uint32_t>(data->module.states.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_get_state_info(lucid_runtime *runtime, lucid_module module,
                                                    uint32_t index, lucid_state_info *out_info,
                                                    lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid state info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    if (index >= data->module.states.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "state index is out of bounds");
    }
    const StateField &field = data->module.states[index];
    std::memset(out_info, 0, sizeof(*out_info));
    const std::string &name = data->qualified_states[index];
    out_info->name.data = name.data();
    out_info->name.length = name.size();
    if (field.type.value < data->type_descs.size() && data->type_descs[field.type.value])
    {
        out_info->type.token = data->type_descs[field.type.value]->token;
    }
    else if (is_primitive(field.type))
    {
        out_info->type = self->primitive(primitive_kind(field.type));
    }
    else
    {
        out_info->type = lucid_type{0};
    }
    out_info->flags = 0;
    if (field.serializable)
    {
        out_info->flags |= LUCID_STATE_SERIALIZABLE;
    }
    if (field.abi_compatible)
    {
        out_info->flags |= LUCID_STATE_ABI_COMPATIBLE;
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_export_count(lucid_runtime *runtime, lucid_module module,
                                                  uint32_t *out_count, lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid export count arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    *out_count = static_cast<std::uint32_t>(data->module.exports.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_get_export_info(lucid_runtime *runtime, lucid_module module,
                                                     uint32_t index, lucid_export_info *out_info,
                                                     lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid export info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    if (index >= data->module.exports.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "export index is out of bounds");
    }
    const Export &ex = data->module.exports[index];
    if (ex.function >= data->module.functions.size())
    {
        return fail(error, LUCID_ERR_BAD_MODULE, "export references an invalid function");
    }
    std::memset(out_info, 0, sizeof(*out_info));
    const std::string &name = data->qualified_exports[index];
    out_info->name.data = name.data();
    out_info->name.length = name.size();
    out_info->type = self->function_type(*data, data->module.functions[ex.function].signature);
    if (out_info->type.token == 0)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to create function type");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_import_count(lucid_runtime *runtime, lucid_module module,
                                                  uint32_t *out_count, lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid import count arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    *out_count = static_cast<std::uint32_t>(data->module.imports.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_module_get_import_info(lucid_runtime *runtime, lucid_module module,
                                                     uint32_t index, lucid_import_info *out_info,
                                                     lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid import info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_module(module.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "module token is not valid");
    }
    if (index >= data->module.imports.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "import index is out of bounds");
    }
    const HostImport &imp = data->module.imports[index];
    std::memset(out_info, 0, sizeof(*out_info));
    const std::string &name = data->qualified_imports[index];
    out_info->name.data = name.data();
    out_info->name.length = name.size();
    out_info->kind = LUCID_IMPORT_FUNCTION;
    out_info->type = self->function_type(*data, imp.signature);
    if (out_info->type.token == 0)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to create function type");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_type_get_info(lucid_runtime *runtime, lucid_type type,
                                            lucid_type_info *out_info, lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid type info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    std::shared_ptr<lucid::rt::TypeDesc> desc;
    {
        std::lock_guard<std::mutex> lock(self->mutex);
        desc = self->types.get(type.token);
    }
    if (!desc)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "type token is not valid");
    }
    std::memset(out_info, 0, sizeof(*out_info));
    out_info->kind = desc->kind;
    out_info->child_count = static_cast<std::uint32_t>(desc->children.size());
    out_info->param_count = desc->param_count;
    out_info->flags = 0;
    out_info->name.data = desc->name.data();
    out_info->name.length = desc->name.size();
    return LUCID_OK;
}

extern "C" lucid_status lucid_type_get_child(lucid_runtime *runtime, lucid_type type,
                                             uint32_t index, lucid_type *out_child,
                                             lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_child)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid type child arguments");
    }
    out_child->token = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    std::shared_ptr<lucid::rt::TypeDesc> desc;
    {
        std::lock_guard<std::mutex> lock(self->mutex);
        desc = self->types.get(type.token);
    }
    if (!desc)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "type token is not valid");
    }
    if (index >= desc->children.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "type child index is out of bounds");
    }
    out_child->token = desc->children[index]->token;
    return LUCID_OK;
}

extern "C" lucid_status lucid_type_get_struct_layout(lucid_runtime *runtime, lucid_type type,
                                                     lucid_struct_layout *out_layout,
                                                     lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_layout)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid struct layout arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    std::shared_ptr<lucid::rt::TypeDesc> desc;
    {
        std::lock_guard<std::mutex> lock(self->mutex);
        desc = self->types.get(type.token);
    }
    if (!desc)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "type token is not valid");
    }
    if (desc->kind != LUCID_TYPE_STRUCT)
    {
        return fail(error, LUCID_ERR_UNSUPPORTED_TYPE, "type is not a struct");
    }
    out_layout->word_count = desc->word_count;
    out_layout->field_count = static_cast<std::uint32_t>(desc->fields.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_type_get_struct_field(lucid_runtime *runtime, lucid_type type,
                                                    uint32_t index,
                                                    lucid_struct_field_info *out_field,
                                                    lucid_error *error)
{
    (void)index;
    clear_error_obj(error);
    if (!runtime || !out_field)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid struct field arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    std::shared_ptr<lucid::rt::TypeDesc> desc;
    {
        std::lock_guard<std::mutex> lock(self->mutex);
        desc = self->types.get(type.token);
    }
    if (!desc)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "type token is not valid");
    }
    if (desc->kind != LUCID_TYPE_STRUCT)
    {
        return fail(error, LUCID_ERR_UNSUPPORTED_TYPE, "type is not a struct");
    }
    if (index >= desc->fields.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "struct field index is out of bounds");
    }
    const TypeField &field = desc->fields[index];
    out_field->name.data = field.name.data();
    out_field->name.length = field.name.size();
    out_field->type.token = field.type ? field.type->token : 0;
    out_field->word_offset = field.word_offset;
    out_field->word_count = field.word_count;
    return LUCID_OK;
}
