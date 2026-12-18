#include "runtime.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>

namespace lucid
{
    namespace rt
    {
        namespace
        {
            std::atomic<std::uint32_t> g_next_runtime_tag{1};

            std::uint64_t allocate_runtime_tag()
            {
                std::uint32_t tag =
                    g_next_runtime_tag.fetch_add(1, std::memory_order_relaxed) & 0xFFFFFu;
                if (tag == 0)
                {
                    tag = g_next_runtime_tag.fetch_add(1, std::memory_order_relaxed) & 0xFFFFFu;
                    if (tag == 0)
                    {
                        tag = 1;
                    }
                }
                return tag;
            }

            void copy_error_text(char *dst, std::size_t cap, const std::string &source,
                                 std::uint32_t &flags)
            {
                if (cap == 0)
                {
                    return;
                }
                std::size_t max_len = cap - 1;
                std::size_t length = source.size();
                bool truncated = length > max_len;
                if (truncated)
                {
                    length = max_len;
                    // Do not leave a partial UTF-8 sequence at the end.
                    while (length > 0 &&
                           (static_cast<unsigned char>(source[length]) & 0xC0u) == 0x80u)
                    {
                        --length;
                    }
                }
                if (length > 0)
                {
                    std::memcpy(dst, source.data(), length);
                }
                dst[length] = '\0';
                if (truncated)
                {
                    flags |= LUCID_ERROR_TRUNCATED;
                }
            }
        } // namespace

        ModuleData::ModuleData(Module m, std::uint64_t bytes)
            : module(std::move(m)), encoded_size(bytes)
        {
            for (const StateField &field : module.states)
            {
                qualified_states.push_back(metadata_name(module.name, field.name));
            }
            for (const HostImport &imp : module.imports)
            {
                qualified_imports.push_back(metadata_name(module.name, imp.name));
            }
            for (const Export &ex : module.exports)
            {
                qualified_exports.push_back(module.name + "." + ex.name);
            }
        }

        Runtime::Runtime()
        {
            tag = allocate_runtime_tag();
            modules.init(tag);
            instances.init(tag);
            tasks.init(tag);
            views.init(tag);
            snapshots.init(tag);
            reports.init(tag);
            types.init(tag);
            static const char *names[5] = {"None", "Bool", "Int", "Float", "String"};
            for (int i = 0; i < 5; ++i)
            {
                auto desc = std::make_shared<TypeDesc>();
                desc->kind = static_cast<lucid_type_kind>(i);
                desc->name = names[i];
                primitive_lucid[i] = make_type(desc);
                primitive_desc[i] = desc;
            }
        }

        lucid_type Runtime::make_type(std::shared_ptr<TypeDesc> desc)
        {
            lucid_type result{types.create(desc)};
            desc->token = result.token;
            return result;
        }

        lucid_type Runtime::primitive(TypeKind type) const
        {
            int index = static_cast<int>(type);
            if (index < 0 || index > 4)
            {
                return lucid_type{0};
            }
            return primitive_lucid[index];
        }

        void Runtime::bind_module_types(ModuleData &data)
        {
            const Module &module = data.module;
            data.type_descs.assign(module.types.size(), nullptr);
            data.types_by_name.clear();
            for (std::size_t i = 0; i < module.types.size() && i < 5; ++i)
            {
                data.type_descs[i] = primitive_desc[i];
            }
            for (std::size_t i = 0; i < module.types.size(); ++i)
            {
                const ModuleType &desc = module.types[i];
                if (desc.form != TypeForm::Struct && desc.form != TypeForm::Enum &&
                    desc.form != TypeForm::Handle)
                {
                    continue;
                }
                auto type = std::make_shared<TypeDesc>();
                if (desc.form == TypeForm::Struct)
                {
                    type->kind = LUCID_TYPE_STRUCT;
                }
                else if (desc.form == TypeForm::Enum)
                {
                    type->kind = LUCID_TYPE_ENUM;
                }
                else
                {
                    type->kind = LUCID_TYPE_HANDLE;
                }
                type->name = metadata_name(module.name, desc.name);
                type->word_count = desc.word_count;
                type->members = desc.members;
                make_type(type);
                data.type_descs[i] = type;
                data.types_by_name[type->name] = type;
            }
            for (std::size_t i = 0; i < module.types.size(); ++i)
            {
                const ModuleType &desc = module.types[i];
                if (desc.form != TypeForm::Struct || !data.type_descs[i])
                {
                    continue;
                }
                for (const StructFieldDesc &field : desc.fields)
                {
                    TypeField info;
                    info.name = field.name;
                    info.word_offset = field.word_offset;
                    info.word_count = field.word_count;
                    if (field.type.value < data.type_descs.size())
                    {
                        info.type = data.type_descs[field.type.value];
                    }
                    data.type_descs[i]->fields.push_back(std::move(info));
                }
            }
        }

        lucid_type Runtime::function_type(const ModuleData &data, const FunctionSig &sig)
        {
            auto resolve = [&](TypeId id) -> std::shared_ptr<TypeDesc> {
                if (id.value < data.type_descs.size() && data.type_descs[id.value])
                {
                    return data.type_descs[id.value];
                }
                if (is_primitive(id) && id.value < 5)
                {
                    return primitive_desc[id.value];
                }
                return nullptr;
            };
            std::vector<std::shared_ptr<TypeDesc>> parts;
            std::string key = "f:";
            for (TypeId type : sig.params)
            {
                auto part = resolve(type);
                if (!part)
                {
                    return lucid_type{0};
                }
                parts.push_back(part);
                key += std::to_string(part->token);
                key.push_back(',');
            }
            auto ret = resolve(sig.ret);
            if (!ret)
            {
                return lucid_type{0};
            }
            key.push_back('>');
            key += std::to_string(ret->token);
            std::lock_guard<std::mutex> lock(mutex);
            auto it = function_types.find(key);
            if (it != function_types.end())
            {
                return it->second;
            }
            auto desc = std::make_shared<TypeDesc>();
            desc->kind = LUCID_TYPE_FUNCTION;
            desc->param_count = static_cast<std::uint32_t>(sig.params.size());
            desc->children = std::move(parts);
            desc->children.push_back(ret);
            lucid_type token = make_type(desc);
            function_types.emplace(std::move(key), token);
            return token;
        }

        std::shared_ptr<ModuleData> Runtime::get_module(std::uint64_t token)
        {
            std::lock_guard<std::mutex> lock(mutex);
            return modules.get(token);
        }

        std::shared_ptr<InstanceData> Runtime::get_instance(std::uint64_t token)
        {
            std::lock_guard<std::mutex> lock(mutex);
            return instances.get(token);
        }

        std::shared_ptr<TaskData> Runtime::get_task(std::uint64_t token)
        {
            std::lock_guard<std::mutex> lock(mutex);
            return tasks.get(token);
        }

        std::shared_ptr<SnapshotData> Runtime::get_snapshot(std::uint64_t token)
        {
            std::lock_guard<std::mutex> lock(mutex);
            return snapshots.get(token);
        }

        std::shared_ptr<ReportData> Runtime::get_report(std::uint64_t token)
        {
            std::lock_guard<std::mutex> lock(mutex);
            return reports.get(token);
        }

        lucid_bytes Runtime::make_buffer(const void *data, std::size_t length, lucid_status &status)
        {
            lucid_bytes result{nullptr, 0};
            std::size_t allocation = length == 0 ? 1 : length;
            void *memory = std::malloc(allocation);
            if (!memory)
            {
                status = LUCID_ERR_OUT_OF_HOST_MEMORY;
                return result;
            }
            if (length > 0 && data)
            {
                std::memcpy(memory, data, length);
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                buffers[memory] = length;
            }
            result.data = static_cast<std::uint8_t *>(memory);
            result.length = length;
            status = LUCID_OK;
            return result;
        }

        bool Runtime::release_buffer(lucid_bytes *bytes)
        {
            if (!bytes || !bytes->data)
            {
                if (bytes)
                {
                    bytes->data = nullptr;
                    bytes->length = 0;
                }
                return false;
            }
            std::lock_guard<std::mutex> lock(mutex);
            auto it = buffers.find(bytes->data);
            if (it != buffers.end())
            {
                std::free(bytes->data);
                buffers.erase(it);
            }
            bytes->data = nullptr;
            bytes->length = 0;
            return true;
        }

        void clear_error_obj(lucid_error *error)
        {
            if (error)
            {
                std::memset(error, 0, sizeof(*error));
            }
        }

        lucid_status fail(lucid_error *error, lucid_status status, const std::string &message)
        {
            if (error)
            {
                std::memset(error, 0, sizeof(*error));
                error->status = status;
                copy_error_text(error->message, sizeof(error->message), message, error->flags);
            }
            return status;
        }

        void fill_error_obj(lucid_error *error, lucid_status status, const std::string &message,
                            const std::string &source, std::uint32_t line, std::uint32_t column,
                            const VmError *vm_error)
        {
            if (!error)
            {
                return;
            }
            std::memset(error, 0, sizeof(*error));
            error->status = status;
            std::string text = message;
            std::string src = source;
            std::uint32_t ln = line;
            std::uint32_t col = column;
            if (vm_error)
            {
                if (!vm_error->message.empty())
                {
                    text = vm_error->message;
                }
                src = vm_error->source;
                ln = vm_error->line;
                col = vm_error->column;
                std::uint32_t count = static_cast<std::uint32_t>(
                    std::min<std::size_t>(vm_error->frames.size(), LUCID_ERROR_MAX_FRAMES));
                error->frame_count = count;
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    const VmTraceFrame &frame = vm_error->frames[i];
                    copy_error_text(error->frames[i].function,
                                    sizeof(error->frames[i].function), frame.function,
                                    error->flags);
                    copy_error_text(error->frames[i].source, sizeof(error->frames[i].source),
                                    frame.source, error->flags);
                    error->frames[i].line = frame.line;
                    error->frames[i].column = frame.column;
                }
            }
            if (error->frame_count == 0 && !text.empty())
            {
                error->frame_count = 0;
            }
            copy_error_text(error->message, sizeof(error->message), text, error->flags);
            copy_error_text(error->source, sizeof(error->source), src, error->flags);
            error->line = ln;
            error->column = col;
        }

        void fill_value(const Value &value, const std::string *borrowed_string, lucid_value *out)
        {
            if (!out)
            {
                return;
            }
            *out = lucid_value_none();
            if (!is_primitive(value.type))
            {
                return;
            }
            switch (primitive_kind(value.type))
            {
            case TypeKind::None:
                out->kind = LUCID_VALUE_NONE;
                break;
            case TypeKind::Bool:
                *out = lucid_value_bool(value.boolean ? 1u : 0u);
                break;
            case TypeKind::Int:
                *out = lucid_value_int(value.integer);
                break;
            case TypeKind::Float:
                *out = lucid_value_float(value.floating);
                break;
            case TypeKind::String:
            {
                const std::string *text = borrowed_string ? borrowed_string : &value.string;
                out->kind = LUCID_VALUE_STRING;
                out->as.string.data = text->data();
                out->as.string.length = text->size();
                break;
            }
            }
        }

        void fill_value(const ModuleData *module_data, const Value &value,
                        const std::string *borrowed_string, lucid_value *out)
        {
            if (out && module_data && type_index_valid(module_data->module, value.type) &&
                module_data->module.types[value.type.value].form == TypeForm::Handle)
            {
                std::uint64_t bits = 0;
                std::memcpy(&bits, &value.integer, sizeof(bits));
                lucid_type token{0};
                if (value.type.value < module_data->type_descs.size() &&
                    module_data->type_descs[value.type.value])
                {
                    token.token = module_data->type_descs[value.type.value]->token;
                }
                *out = lucid_value_handle(bits, token);
                return;
            }
            if (out && module_data && type_index_valid(module_data->module, value.type) &&
                module_data->module.types[value.type.value].form == TypeForm::Struct)
            {
                *out = lucid_value_none();
                lucid_struct_value structure{};
                if (value.type.value < module_data->type_descs.size() &&
                    module_data->type_descs[value.type.value])
                {
                    structure.type.token = module_data->type_descs[value.type.value]->token;
                }
                structure.word_count = value.word_count;
                if (structure.word_count > LUCID_STRUCT_MAX_WORDS)
                {
                    structure.word_count = LUCID_STRUCT_MAX_WORDS;
                }
                for (std::uint32_t i = 0; i < structure.word_count; ++i)
                {
                    structure.words[i] = value.words[i];
                }
                *out = lucid_value_struct(structure);
                return;
            }
            fill_value(value, borrowed_string, out);
        }

        lucid_type type_token_for(Runtime &runtime, TypeKind type)
        {
            return runtime.primitive(type);
        }

        bool str_slice_valid(lucid_str text)
        {
            return text.data != nullptr || text.length == 0;
        }

        std::string str_to_std(lucid_str text)
        {
            if (!text.data || text.length == 0)
            {
                return std::string();
            }
            return std::string(text.data, text.length);
        }

        bool value_from_lucid(const Module &module, const lucid_value &input, TypeId expected,
                              Value &out, lucid_status &status, std::string &message,
                              Runtime *runtime)
        {
            if (type_index_valid(module, expected) &&
                module.types[expected.value].form == TypeForm::Handle)
            {
                if (input.kind != LUCID_VALUE_HANDLE)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "expected a handle value";
                    return false;
                }
                if (!runtime)
                {
                    status = LUCID_ERR_BAD_HANDLE;
                    message = "handle type token is not valid";
                    return false;
                }
                std::shared_ptr<TypeDesc> desc = runtime->types.get(input.as.handle.type.token);
                if (!desc || desc->kind != LUCID_TYPE_HANDLE)
                {
                    status = LUCID_ERR_BAD_HANDLE;
                    message = "handle type token is not valid";
                    return false;
                }
                const std::string expected_name =
                    metadata_name(module.name, module.types[expected.value].name);
                if (desc->name != expected_name)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "handle type does not match";
                    return false;
                }
                out = Value::none();
                out.type = expected;
                std::memcpy(&out.integer, &input.as.handle.bits, sizeof(out.integer));
                return true;
            }
            if (type_index_valid(module, expected) &&
                module.types[expected.value].form == TypeForm::Struct)
            {
                if (input.kind != LUCID_VALUE_STRUCT)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "expected a struct value";
                    return false;
                }
                const ModuleType &desc = module.types[expected.value];
                if (input.as.structure.word_count != desc.word_count)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "struct word count does not match";
                    return false;
                }
                auto word_ok = [&](TypeId type, std::uint32_t offset, auto &&self) -> bool {
                    if (!type_index_valid(module, type))
                    {
                        status = LUCID_ERR_TYPE_MISMATCH;
                        message = "struct field type is invalid";
                        return false;
                    }
                    const ModuleType &field_type = module.types[type.value];
                    if (field_type.form == TypeForm::Primitive &&
                        field_type.primitive == TypeKind::Bool)
                    {
                        if (offset >= LUCID_STRUCT_MAX_WORDS ||
                            input.as.structure.words[offset] > 1)
                        {
                            status = LUCID_ERR_TYPE_MISMATCH;
                            message = "struct Bool field is invalid";
                            return false;
                        }
                    }
                    else if (field_type.form == TypeForm::Enum)
                    {
                        if (offset >= LUCID_STRUCT_MAX_WORDS ||
                            input.as.structure.words[offset] >= field_type.members.size())
                        {
                            status = LUCID_ERR_TYPE_MISMATCH;
                            message = "struct enum field is out of range";
                            return false;
                        }
                    }
                    else if (field_type.form == TypeForm::Struct)
                    {
                        std::uint32_t cursor = offset;
                        for (const StructFieldDesc &nested : field_type.fields)
                        {
                            if (!self(nested.type, cursor, self))
                            {
                                return false;
                            }
                            cursor = static_cast<std::uint32_t>(cursor + nested.word_count);
                        }
                    }
                    return true;
                };
                std::uint32_t cursor = 0;
                for (const StructFieldDesc &field : desc.fields)
                {
                    if (!word_ok(field.type, cursor, word_ok))
                    {
                        return false;
                    }
                    cursor = static_cast<std::uint32_t>(cursor + field.word_count);
                }
                out = Value::none();
                out.type = expected;
                out.word_count = desc.word_count;
                for (std::uint32_t i = 0; i < desc.word_count && i < LUCID_STRUCT_MAX_WORDS; ++i)
                {
                    out.words[i] = input.as.structure.words[i];
                }
                return true;
            }
            if (!is_primitive(expected))
            {
                status = LUCID_ERR_UNSUPPORTED_TYPE;
                message = "unsupported parameter type";
                return false;
            }
            switch (primitive_kind(expected))
            {
            case TypeKind::None:
                if (input.kind != LUCID_VALUE_NONE)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "expected a None value";
                    return false;
                }
                out = Value::none();
                return true;
            case TypeKind::Bool:
                if (input.kind != LUCID_VALUE_BOOL)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "expected a Bool value";
                    return false;
                }
                out = Value::boolean_value(input.as.boolean != 0);
                return true;
            case TypeKind::Int:
                if (input.kind != LUCID_VALUE_INT)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "expected an Int value";
                    return false;
                }
                out = Value::int_value(input.as.integer);
                return true;
            case TypeKind::Float:
                if (input.kind != LUCID_VALUE_FLOAT)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "expected a Float value";
                    return false;
                }
                out = Value::float_value(input.as.floating);
                return true;
            case TypeKind::String:
            {
                if (input.kind != LUCID_VALUE_STRING)
                {
                    status = LUCID_ERR_TYPE_MISMATCH;
                    message = "expected a String value";
                    return false;
                }
                if (!str_slice_valid(input.as.string))
                {
                    status = LUCID_ERR_INVALID_ARGUMENT;
                    message = "string data pointer is null with nonzero length";
                    return false;
                }
                std::string text = str_to_std(input.as.string);
                if (!is_valid_utf8(text))
                {
                    status = LUCID_ERR_INVALID_UTF8;
                    message = "string value is not valid UTF-8";
                    return false;
                }
                out = Value::string_value(std::move(text));
                return true;
            }
            }
            status = LUCID_ERR_TYPE_MISMATCH;
            message = "unsupported parameter type";
            return false;
        }

        std::uint64_t instance_memory_bytes(const InstanceData &instance)
        {
            std::uint64_t total =
                static_cast<std::uint64_t>(instance.state.size()) * sizeof(Value);
            total = total > std::numeric_limits<std::uint64_t>::max() - instance.last_result_string.size()
                        ? std::numeric_limits<std::uint64_t>::max()
                        : total + instance.last_result_string.size();
            for (const Value &value : instance.state)
            {
                if (value.type == TypeKind::String)
                {
                    std::uint64_t size = value.string.size();
                    if (total > std::numeric_limits<std::uint64_t>::max() - size)
                    {
                        return std::numeric_limits<std::uint64_t>::max();
                    }
                    total += size;
                }
            }
            for (const std::shared_ptr<TaskData> &task : instance.tasks)
            {
                if (!task)
                {
                    continue;
                }
                for (const Frame &frame : task->execution.frames)
                {
                    if (total > std::numeric_limits<std::uint64_t>::max() - frame.charged)
                    {
                        return std::numeric_limits<std::uint64_t>::max();
                    }
                    total += frame.charged;
                }
                if (total > std::numeric_limits<std::uint64_t>::max() - task->execution.string_charges)
                {
                    return std::numeric_limits<std::uint64_t>::max();
                }
                total += task->execution.string_charges;
            }
            return total;
        }

        std::uint64_t instance_memory_bytes_with(const InstanceData &instance,
                                                 std::size_t replace_index,
                                                 const Value *replacement)
        {
            std::uint64_t total =
                static_cast<std::uint64_t>(instance.state.size()) * sizeof(Value);
            for (std::size_t i = 0; i < instance.state.size(); ++i)
            {
                const Value *value = &instance.state[i];
                if (i == replace_index && replacement)
                {
                    value = replacement;
                }
                if (value->type == TypeKind::String)
                {
                    std::uint64_t size = value->string.size();
                    if (total > std::numeric_limits<std::uint64_t>::max() - size)
                    {
                        return std::numeric_limits<std::uint64_t>::max();
                    }
                    total += size;
                }
            }
            return total;
        }

        int find_state_index(const Module &module, const std::string &name)
        {
            for (std::size_t i = 0; i < module.states.size(); ++i)
            {
                if (metadata_name(module.name, module.states[i].name) == name)
                {
                    return static_cast<int>(i);
                }
            }
            for (std::size_t i = 0; i < module.states.size(); ++i)
            {
                if (module.states[i].name == name)
                {
                    return static_cast<int>(i);
                }
            }
            return -1;
        }

        int find_export_index(const Module &module, const std::string &name)
        {
            for (std::size_t i = 0; i < module.exports.size(); ++i)
            {
                if (module.name + "." + module.exports[i].name == name)
                {
                    return static_cast<int>(i);
                }
            }
            for (std::size_t i = 0; i < module.exports.size(); ++i)
            {
                if (module.exports[i].name == name)
                {
                    return static_cast<int>(i);
                }
            }
            return -1;
        }

        std::string qualified_name(const std::string &module_name, const std::string &name)
        {
            if (module_name.empty())
            {
                return name;
            }
            return module_name + "." + name;
        }

        std::string metadata_name(const std::string &module_name, const std::string &name)
        {
            if (name.find('.') != std::string::npos)
            {
                return name;
            }
            return qualified_name(module_name, name);
        }

        void populate_snapshot_info(const SnapshotData &snapshot, lucid_snapshot_info *out)
        {
            if (!out)
            {
                return;
            }
            out->flags = snapshot.flags;
            out->field_count = static_cast<std::uint32_t>(snapshot.fields.size());
            std::uint32_t serialized = 0;
            std::uint32_t skipped = 0;
            for (const SnapshotField &field : snapshot.fields)
            {
                if (field.serialized)
                {
                    ++serialized;
                }
                else
                {
                    ++skipped;
                }
            }
            out->serialized_count = serialized;
            out->skipped_count = skipped;
        }

        void fill_data_value(const Value &value, lucid_type type, lucid_data_value *out)
        {
            if (!out)
            {
                return;
            }
            std::memset(out, 0, sizeof(*out));
            out->type = type;
            if (!is_primitive(value.type))
            {
                return;
            }
            switch (primitive_kind(value.type))
            {
            case TypeKind::None:
                out->kind = LUCID_DATA_NONE;
                break;
            case TypeKind::Bool:
                out->kind = LUCID_DATA_BOOL;
                out->as.boolean = value.boolean ? 1u : 0u;
                break;
            case TypeKind::Int:
                out->kind = LUCID_DATA_INT;
                out->as.integer = value.integer;
                break;
            case TypeKind::Float:
                out->kind = LUCID_DATA_FLOAT;
                out->as.floating = value.floating;
                break;
            case TypeKind::String:
                out->kind = LUCID_DATA_STRING;
                out->as.string.data = value.string.data();
                out->as.string.length = value.string.size();
                break;
            }
        }

        std::uint64_t snapshot_size_estimate(const SnapshotData &snapshot)
        {
            std::uint64_t total = 64 + snapshot.module_name.size();
            for (const SnapshotField &field : snapshot.fields)
            {
                total += field.name.size() + 32;
                if (field.serialized && field.type == TypeKind::String)
                {
                    total += field.value.string.size();
                }
            }
            return total;
        }

        lucid_status host_bridge_call(void *context, std::uint32_t import_index, const Value *args,
                                      std::uint32_t arg_count, Value &result, std::string &message)
        {
            HostBridge *bridge = static_cast<HostBridge *>(context);
            if (!bridge || !bridge->instance || !bridge->module ||
                import_index >= bridge->instance->imports.size() ||
                import_index >= bridge->module->imports.size())
            {
                message = "invalid host import index";
                return LUCID_ERR_HOST;
            }
            const HostImport &imp = bridge->module->imports[import_index];
            const HostBinding &binding = bridge->instance->imports[import_index];
            if (!binding.function)
            {
                message = "host function '" + imp.name + "' is not bound";
                return LUCID_ERR_HOST;
            }
            if (arg_count != imp.signature.params.size() || (args == nullptr && arg_count != 0))
            {
                message = "host function argument count mismatch";
                return LUCID_ERR_HOST;
            }
            std::vector<lucid_value> cargs(arg_count);
            for (std::uint32_t i = 0; i < arg_count; ++i)
            {
                if (!is_primitive(args[i].type))
                {
                    cargs[i] = lucid_value_none();
                    continue;
                }
                switch (primitive_kind(args[i].type))
                {
                case TypeKind::None:
                    cargs[i] = lucid_value_none();
                    break;
                case TypeKind::Bool:
                    cargs[i] = lucid_value_bool(args[i].boolean ? 1u : 0u);
                    break;
                case TypeKind::Int:
                    cargs[i] = lucid_value_int(args[i].integer);
                    break;
                case TypeKind::Float:
                    cargs[i] = lucid_value_float(args[i].floating);
                    break;
                case TypeKind::String:
                    cargs[i] = lucid_value_string(
                        lucid_str{args[i].string.data(), args[i].string.size()});
                    break;
                }
            }
            lucid_error callback_error;
            std::memset(&callback_error, 0, sizeof(callback_error));
            lucid_value callback_result = lucid_value_none();
            lucid_status status = binding.function(
                binding.context, arg_count == 0 ? nullptr : cargs.data(), arg_count,
                &callback_result, &callback_error);
            if (status != LUCID_OK)
            {
                if (callback_error.message[0] != '\0')
                {
                    message = callback_error.message;
                }
                else
                {
                    message = "host function '" + imp.name + "' reported an error";
                }
                return LUCID_ERR_HOST;
            }
            if (!is_primitive(imp.signature.ret))
            {
                message = "host function has an unsupported return type";
                return LUCID_ERR_HOST;
            }
            switch (primitive_kind(imp.signature.ret))
            {
            case TypeKind::None:
                if (callback_result.kind != LUCID_VALUE_NONE)
                {
                    message = "host function '" + imp.name + "' returned a non-None result";
                    return LUCID_ERR_HOST;
                }
                result = Value::none();
                return LUCID_OK;
            case TypeKind::Bool:
                if (callback_result.kind != LUCID_VALUE_BOOL)
                {
                    message = "host function '" + imp.name + "' returned the wrong type";
                    return LUCID_ERR_HOST;
                }
                result = Value::boolean_value(callback_result.as.boolean != 0);
                return LUCID_OK;
            case TypeKind::Int:
                if (callback_result.kind != LUCID_VALUE_INT)
                {
                    message = "host function '" + imp.name + "' returned the wrong type";
                    return LUCID_ERR_HOST;
                }
                result = Value::int_value(callback_result.as.integer);
                return LUCID_OK;
            case TypeKind::Float:
                if (callback_result.kind != LUCID_VALUE_FLOAT)
                {
                    message = "host function '" + imp.name + "' returned the wrong type";
                    return LUCID_ERR_HOST;
                }
                result = Value::float_value(callback_result.as.floating);
                return LUCID_OK;
            case TypeKind::String:
            {
                if (callback_result.kind != LUCID_VALUE_STRING)
                {
                    message = "host function '" + imp.name + "' returned the wrong type";
                    return LUCID_ERR_HOST;
                }
                if (!str_slice_valid(callback_result.as.string))
                {
                    message = "host function '" + imp.name +
                              "' returned a string with a null data pointer";
                    return LUCID_ERR_HOST;
                }
                std::string text = str_to_std(callback_result.as.string);
                if (!is_valid_utf8(text))
                {
                    message = "host function '" + imp.name + "' returned invalid UTF-8";
                    return LUCID_ERR_HOST;
                }
                result = Value::string_value(std::move(text));
                return LUCID_OK;
            }
            }
            message = "host function has an unsupported return type";
            return LUCID_ERR_HOST;
        }

        bool build_snap_node(const Module &module, TypeId type, const Value &value, SnapNode &node)
        {
            if (!type_index_valid(module, type))
            {
                return false;
            }
            const ModuleType &desc = module.types[type.value];
            node = SnapNode{};
            node.value = value;
            node.value.type = type;
            if (desc.form == TypeForm::Primitive)
            {
                node.tag = static_cast<std::uint8_t>(desc.primitive);
                return true;
            }
            if (desc.form == TypeForm::Optional)
            {
                node.tag = 5;
                if (value.tag != 0)
                {
                    if (value.items.empty() || desc.children.empty())
                    {
                        return false;
                    }
                    SnapNode child;
                    if (!build_snap_node(module, desc.children[0], value.items[0], child))
                    {
                        return false;
                    }
                    node.children.push_back(std::move(child));
                }
                return true;
            }
            if (desc.form == TypeForm::Tuple)
            {
                node.tag = 6;
                if (value.items.size() != desc.children.size())
                {
                    return false;
                }
                for (std::size_t i = 0; i < desc.children.size(); ++i)
                {
                    SnapNode child;
                    if (!build_snap_node(module, desc.children[i], value.items[i], child))
                    {
                        return false;
                    }
                    node.children.push_back(std::move(child));
                }
                return true;
            }
            if (desc.form == TypeForm::Enum)
            {
                node.tag = 8;
                node.type_name = module.name + "." + desc.name;
                std::size_t ordinal = value.tag;
                if (ordinal >= desc.members.size())
                {
                    return false;
                }
                node.member_name = desc.members[ordinal];
                return true;
            }
            if (desc.form == TypeForm::Struct)
            {
                node.tag = 7;
                node.type_name = module.name + "." + desc.name;
                std::uint32_t offset = 0;
                for (const StructFieldDesc &field : desc.fields)
                {
                    Value part = Value::none();
                    part.type = field.type;
                    if (!type_index_valid(module, field.type))
                    {
                        return false;
                    }
                    const ModuleType &field_type = module.types[field.type.value];
                    if (field_type.form == TypeForm::Struct)
                    {
                        part.word_count = field.word_count;
                        for (std::uint32_t i = 0; i < field.word_count && offset < value.word_count; ++i)
                        {
                            part.words[i] = value.words[offset++];
                        }
                    }
                    else if (field_type.form == TypeForm::Enum)
                    {
                        std::uint64_t bits = offset < value.word_count ? value.words[offset++] : 0;
                        part.tag = static_cast<std::uint16_t>(bits);
                        part.word_count = 1;
                        part.words[0] = bits;
                    }
                    else if (field_type.form == TypeForm::Primitive &&
                             field_type.primitive == TypeKind::Float)
                    {
                        std::uint64_t bits = offset < value.word_count ? value.words[offset++] : 0;
                        std::memcpy(&part.floating, &bits, 8);
                        part.word_count = 1;
                        part.words[0] = bits;
                    }
                    else if (field_type.form == TypeForm::Primitive &&
                             field_type.primitive == TypeKind::Bool)
                    {
                        std::uint64_t bits = offset < value.word_count ? value.words[offset++] : 0;
                        part.boolean = bits != 0;
                        part.word_count = 1;
                        part.words[0] = bits != 0 ? 1 : 0;
                    }
                    else
                    {
                        std::uint64_t bits = offset < value.word_count ? value.words[offset++] : 0;
                        std::memcpy(&part.integer, &bits, 8);
                        part.word_count = 1;
                        part.words[0] = bits;
                    }
                    SnapNode child;
                    if (!build_snap_node(module, field.type, part, child))
                    {
                        return false;
                    }
                    node.field_names.push_back(field.name);
                    node.children.push_back(std::move(child));
                }
                return true;
            }
            if (desc.form == TypeForm::Array)
            {
                node.tag = 9;
                if (!value.heap)
                {
                    return false;
                }
                if (desc.children.empty())
                {
                    return false;
                }
                for (const Value &element : value.heap->elements)
                {
                    SnapNode child;
                    if (!build_snap_node(module, desc.children[0], element, child))
                    {
                        return false;
                    }
                    node.children.push_back(std::move(child));
                }
                return true;
            }
            if (desc.form == TypeForm::Map)
            {
                node.tag = 10;
                if (!value.heap || desc.children.size() != 2)
                {
                    return false;
                }
                for (const auto &entry : value.heap->entries)
                {
                    SnapNode key;
                    SnapNode mapped;
                    if (!build_snap_node(module, desc.children[0], entry.first, key) ||
                        !build_snap_node(module, desc.children[1], entry.second, mapped))
                    {
                        return false;
                    }
                    node.children.push_back(std::move(key));
                    node.children.push_back(std::move(mapped));
                }
                return true;
            }
            return false;
        }

        bool value_from_snap(const Module &module, TypeId expected, const SnapNode &node, Value &out,
                             std::string &message)
        {
            if (!type_index_valid(module, expected))
            {
                message = "snapshot field type does not match the module field type";
                return false;
            }
            const ModuleType &desc = module.types[expected.value];
            if (desc.form == TypeForm::Primitive)
            {
                if (node.tag != static_cast<std::uint8_t>(desc.primitive))
                {
                    message = "snapshot field type does not match the module field type";
                    return false;
                }
                out = node.value;
                out.type = expected;
                return true;
            }
            if (desc.form == TypeForm::Optional)
            {
                if (node.tag != 5 || desc.children.empty())
                {
                    message = "snapshot field type does not match the module field type";
                    return false;
                }
                out = Value::none();
                out.type = expected;
                if (node.children.empty())
                {
                    out.tag = 0;
                    return true;
                }
                Value inner;
                if (!value_from_snap(module, desc.children[0], node.children[0], inner, message))
                {
                    return false;
                }
                out.tag = 1;
                out.items.push_back(std::move(inner));
                return true;
            }
            if (desc.form == TypeForm::Tuple)
            {
                if (node.tag != 6 || node.children.size() != desc.children.size())
                {
                    message = "snapshot field type does not match the module field type";
                    return false;
                }
                out = Value::none();
                out.type = expected;
                for (std::size_t i = 0; i < desc.children.size(); ++i)
                {
                    Value inner;
                    if (!value_from_snap(module, desc.children[i], node.children[i], inner, message))
                    {
                        return false;
                    }
                    out.items.push_back(std::move(inner));
                }
                return true;
            }
            if (desc.form == TypeForm::Enum)
            {
                if (node.tag != 8 || node.type_name != module.name + "." + desc.name)
                {
                    message = "snapshot field type does not match the module field type";
                    return false;
                }
                std::size_t ordinal = desc.members.size();
                for (std::size_t i = 0; i < desc.members.size(); ++i)
                {
                    if (desc.members[i] == node.member_name)
                    {
                        ordinal = i;
                        break;
                    }
                }
                if (ordinal >= desc.members.size())
                {
                    message = "snapshot enum member was not found";
                    return false;
                }
                out = Value::none();
                out.type = expected;
                out.tag = static_cast<std::uint16_t>(ordinal);
                out.word_count = 1;
                out.words[0] = ordinal;
                return true;
            }
            if (desc.form == TypeForm::Struct)
            {
                if (node.tag != 7 || node.type_name != module.name + "." + desc.name ||
                    node.children.size() != desc.fields.size() ||
                    node.field_names.size() != desc.fields.size())
                {
                    message = "snapshot field type does not match the module field type";
                    return false;
                }
                out = Value::none();
                out.type = expected;
                out.word_count = desc.word_count;
                std::uint32_t offset = 0;
                for (std::size_t i = 0; i < desc.fields.size(); ++i)
                {
                    if (node.field_names[i] != desc.fields[i].name)
                    {
                        message = "snapshot struct field does not match";
                        return false;
                    }
                    Value part;
                    if (!value_from_snap(module, desc.fields[i].type, node.children[i], part, message))
                    {
                        return false;
                    }
                    std::uint32_t count = desc.fields[i].word_count;
                    for (std::uint32_t w = 0; w < count && w < 8 && offset < kStructMaxWords; ++w)
                    {
                        out.words[offset++] = part.words[w];
                    }
                }
                return true;
            }
            if (desc.form == TypeForm::Array)
            {
                if (node.tag != 9 || desc.children.empty())
                {
                    message = "snapshot field type does not match the module field type";
                    return false;
                }
                out = Value::none();
                out.type = expected;
                out.heap = std::make_shared<HeapObject>();
                for (const SnapNode &child : node.children)
                {
                    Value element;
                    if (!value_from_snap(module, desc.children[0], child, element, message))
                    {
                        return false;
                    }
                    out.heap->elements.push_back(std::move(element));
                }
                return true;
            }
            if (desc.form == TypeForm::Map)
            {
                if (node.tag != 10 || desc.children.size() != 2 || (node.children.size() % 2) != 0)
                {
                    message = "snapshot field type does not match the module field type";
                    return false;
                }
                out = Value::none();
                out.type = expected;
                out.heap = std::make_shared<HeapObject>();
                for (std::size_t i = 0; i < node.children.size(); i += 2)
                {
                    Value key;
                    Value mapped;
                    if (!value_from_snap(module, desc.children[0], node.children[i], key, message) ||
                        !value_from_snap(module, desc.children[1], node.children[i + 1], mapped,
                                         message))
                    {
                        return false;
                    }
                    out.heap->entries.emplace_back(std::move(key), std::move(mapped));
                }
                return true;
            }
            message = "snapshot field type does not match the module field type";
            return false;
        }

    } // namespace rt
} // namespace lucid
