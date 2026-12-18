#include "runtime.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>

using namespace lucid;
using namespace lucid::rt;

namespace
{
    std::uint64_t state_memory_bytes(const std::vector<Value> &state)
    {
        std::uint64_t total = static_cast<std::uint64_t>(state.size()) * sizeof(Value);
        for (const Value &value : state)
        {
            if (value.type == TypeKind::String)
            {
                total += value.string.size();
            }
        }
        return total;
    }
} // namespace

extern "C" lucid_status lucid_snapshot_take(lucid_runtime *runtime,
                                            lucid_instance instance,
                                            lucid_snapshot *out_snapshot,
                                            lucid_snapshot_info *out_info,
                                            lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_snapshot)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid snapshot_take arguments");
    }
    out_snapshot->token = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_instance(instance.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    BusyGuard guard(data.get());
    if (!guard.ok())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is executing");
    }
    try
    {
        auto snapshot = std::make_shared<SnapshotData>();
        snapshot->flags = data->poisoned
                              ? static_cast<std::uint32_t>(LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT)
                              : 0u;
        const Module &mod = data->module->module;
        snapshot->module_name = mod.name;
        snapshot->fields.reserve(mod.states.size());
        for (std::size_t i = 0; i < mod.states.size(); ++i)
        {
            SnapshotField field;
            field.name = data->module->qualified_states[i];
            field.type = mod.states[i].type;
            field.serialized = mod.states[i].serializable;
            if (field.serialized)
            {
                field.value = data->state[i];
                if (!is_primitive(field.type) &&
                    !build_snap_node(mod, field.type, field.value, field.node))
                {
                    field.serialized = false;
                    field.value = Value::none();
                }
            }
            else
            {
                field.value = Value::none();
            }
            snapshot->fields.push_back(std::move(field));
        }
        snapshot->bytes = snapshot_size_estimate(*snapshot);
        std::uint64_t token = 0;
        {
            std::lock_guard<std::mutex> lock(self->mutex);
            token = self->snapshots.create(snapshot);
        }
        if (token == 0)
        {
            return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "snapshot table is full");
        }
        out_snapshot->token = token;
        if (out_info)
        {
            populate_snapshot_info(*snapshot, out_info);
        }
    }
    catch (const std::bad_alloc &)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to take snapshot");
    }
    catch (...)
    {
        return fail(error, LUCID_ERR_INTERNAL, "failed to take snapshot");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_snapshot_get_info(lucid_runtime *runtime,
                                                lucid_snapshot snapshot,
                                                lucid_snapshot_info *out_info,
                                                lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid snapshot info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_snapshot(snapshot.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "snapshot token is not valid");
    }
    populate_snapshot_info(*data, out_info);
    return LUCID_OK;
}

extern "C" lucid_status lucid_snapshot_field_count(lucid_runtime *runtime,
                                                   lucid_snapshot snapshot,
                                                   uint32_t *out_count,
                                                   lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid field_count arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_snapshot(snapshot.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "snapshot token is not valid");
    }
    *out_count = static_cast<std::uint32_t>(data->fields.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_snapshot_get_field_info(lucid_runtime *runtime,
                                                      lucid_snapshot snapshot,
                                                      uint32_t index,
                                                      lucid_snapshot_field_info *out_info,
                                                      lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_info)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid snapshot field info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_snapshot(snapshot.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "snapshot token is not valid");
    }
    if (index >= data->fields.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "snapshot field index is out of bounds");
    }
    const SnapshotField &field = data->fields[index];
    std::memset(out_info, 0, sizeof(*out_info));
    out_info->name.data = field.name.data();
    out_info->name.length = field.name.size();
    out_info->type = is_primitive(field.type) ? self->primitive(primitive_kind(field.type))
                                             : lucid_type{0};
    out_info->flags = field.serialized ? LUCID_SNAPSHOT_FIELD_SERIALIZED
                                       : LUCID_SNAPSHOT_FIELD_SKIPPED;
    return LUCID_OK;
}

extern "C" lucid_status lucid_snapshot_read_field(lucid_runtime *runtime,
                                                  lucid_snapshot snapshot,
                                                  uint32_t index,
                                                  lucid_data_value *out_value,
                                                  lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_value)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid read_field arguments");
    }
    std::memset(out_value, 0, sizeof(*out_value));
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_snapshot(snapshot.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "snapshot token is not valid");
    }
    if (index >= data->fields.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "snapshot field index is out of bounds");
    }
    const SnapshotField &field = data->fields[index];
    if (!field.serialized)
    {
        return fail(error, LUCID_ERR_UNSUPPORTED_TYPE,
                    "snapshot field '" + field.name + "' was not serialized");
    }
    fill_data_value(field.value,
                    is_primitive(field.type) ? self->primitive(primitive_kind(field.type))
                                             : lucid_type{0},
                    out_value);
    return LUCID_OK;
}

extern "C" lucid_status lucid_snapshot_read_field_by_name(lucid_runtime *runtime,
                                                          lucid_snapshot snapshot,
                                                          lucid_str name,
                                                          lucid_data_value *out_value,
                                                          lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_value || !str_slice_valid(name))
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid read_field_by_name arguments");
    }
    std::memset(out_value, 0, sizeof(*out_value));
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_snapshot(snapshot.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "snapshot token is not valid");
    }
    std::string field_name = str_to_std(name);
    if (!is_valid_utf8(field_name))
    {
        return fail(error, LUCID_ERR_INVALID_UTF8, "field name is not valid UTF-8");
    }
    for (uint32_t i = 0; i < data->fields.size(); ++i)
    {
        if (data->fields[i].name == field_name)
        {
            return lucid_snapshot_read_field(runtime, snapshot, i, out_value, error);
        }
    }
    return fail(error, LUCID_ERR_UNKNOWN_FIELD,
                "unknown snapshot field '" + field_name + "'");
}

extern "C" lucid_status lucid_snapshot_release(lucid_runtime *runtime,
                                               lucid_snapshot snapshot,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime must not be null");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    std::lock_guard<std::mutex> lock(self->mutex);
    if (!self->snapshots.release(snapshot.token))
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "snapshot token is not valid");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_snapshot_encode(lucid_runtime *runtime,
                                              lucid_snapshot snapshot,
                                              lucid_bytes *out_bytes,
                                              lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_bytes)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid snapshot encode arguments");
    }
    out_bytes->data = nullptr;
    out_bytes->length = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_snapshot(snapshot.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "snapshot token is not valid");
    }
    try
    {
        std::string encoded = encode_snapshot(*data);
        lucid_status status = LUCID_OK;
        lucid_bytes buffer = self->make_buffer(encoded.data(), encoded.size(), status);
        if (status != LUCID_OK)
        {
            return fail(error, status, "failed to allocate snapshot buffer");
        }
        *out_bytes = buffer;
    }
    catch (const std::bad_alloc &)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to encode snapshot");
    }
    catch (...)
    {
        return fail(error, LUCID_ERR_INTERNAL, "failed to encode snapshot");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_snapshot_decode(lucid_runtime *runtime,
                                              const void *bytes,
                                              size_t length,
                                              lucid_snapshot *out_snapshot,
                                              lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_snapshot || (!bytes && length > 0))
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid snapshot decode arguments");
    }
    out_snapshot->token = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    try
    {
        SnapshotData decoded;
        std::string message;
        if (!decode_snapshot(*self, static_cast<const std::uint8_t *>(bytes), length, decoded,
                             message))
        {
            return fail(error, LUCID_ERR_SNAPSHOT_FORMAT, message);
        }
        auto snapshot = std::make_shared<SnapshotData>(std::move(decoded));
        std::uint64_t token = 0;
        {
            std::lock_guard<std::mutex> lock(self->mutex);
            token = self->snapshots.create(snapshot);
        }
        if (token == 0)
        {
            return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "snapshot table is full");
        }
        out_snapshot->token = token;
    }
    catch (const std::bad_alloc &)
    {
        return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "failed to decode snapshot");
    }
    catch (...)
    {
        return fail(error, LUCID_ERR_INTERNAL, "failed to decode snapshot");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_instance_restore(lucid_runtime *runtime,
                                               lucid_instance instance,
                                               lucid_snapshot snapshot,
                                               uint32_t flags,
                                               lucid_restore_report *out_report,
                                               lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_report || (flags & ~static_cast<uint32_t>(LUCID_RESTORE_ALLOW_INCONSISTENT)) != 0)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid restore arguments");
    }
    out_report->token = 0;
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto inst = self->get_instance(instance.token);
    if (!inst)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "instance token is not valid");
    }
    auto snap = self->get_snapshot(snapshot.token);
    if (!snap)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "snapshot token is not valid");
    }
    BusyGuard guard(inst.get());
    if (!guard.ok())
    {
        return fail(error, LUCID_ERR_BUSY, "instance is executing");
    }
    if (inst->poisoned)
    {
        return fail(error, LUCID_ERR_POISONED, "instance is poisoned");
    }
    if ((snap->flags & LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT) != 0 &&
        (flags & LUCID_RESTORE_ALLOW_INCONSISTENT) == 0)
    {
        return fail(error, LUCID_ERR_SNAPSHOT_INCONSISTENT,
                    "snapshot is possibly inconsistent and restore was not opted in");
    }
    try
    {
        const Module &mod = inst->module->module;
        auto report = std::make_shared<ReportData>();
        std::vector<std::size_t> matched_snapshot_field(mod.states.size(),
                                                        std::numeric_limits<std::size_t>::max());
        std::vector<bool> snapshot_matched(snap->fields.size(), false);
        std::vector<Value> replacements(mod.states.size());
        std::vector<bool> has_replacement(mod.states.size(), false);

        auto type_token = [&](TypeId id) -> lucid_type {
            if (!is_primitive(id))
            {
                return lucid_type{0};
            }
            return self->primitive(primitive_kind(id));
        };

        for (std::size_t i = 0; i < mod.states.size(); ++i)
        {
            const StateField &field = mod.states[i];
            std::string field_qualified = qualified_name(mod.name, field.name);
            RestoreEntryData entry;
            entry.field_name = field_qualified;
            entry.field_type = type_token(field.type);

            std::size_t found = matched_snapshot_field[i];
            bool exact = false;
            for (std::size_t j = 0; j < snap->fields.size(); ++j)
            {
                if (snap->fields[j].name == field_qualified)
                {
                    found = j;
                    exact = true;
                    break;
                }
            }
            bool ambiguous = false;
            if (!exact)
            {
                std::vector<std::size_t> candidates;
                for (const std::string &old_name : field.formerly)
                {
                    std::string old_qualified = qualified_name(mod.name, old_name);
                    for (std::size_t j = 0; j < snap->fields.size(); ++j)
                    {
                        if (snap->fields[j].name == old_qualified ||
                            snap->fields[j].name == old_name)
                        {
                            if (std::find(candidates.begin(), candidates.end(), j) ==
                                candidates.end())
                            {
                                candidates.push_back(j);
                            }
                        }
                    }
                }
                if (candidates.size() > 1)
                {
                    ambiguous = true;
                    entry.outcome = LUCID_RESTORE_AMBIGUOUS;
                    entry.reason = "multiple snapshot fields match the @formerly names";
                }
                else if (candidates.size() == 1)
                {
                    found = candidates[0];
                }
                else
                {
                    found = std::numeric_limits<std::size_t>::max();
                }
            }

            if (!ambiguous)
            {
                if (found == std::numeric_limits<std::size_t>::max())
                {
                    entry.outcome = LUCID_RESTORE_MISSING_IN_SNAPSHOT;
                    entry.reason = "field is not present in the snapshot";
                }
                else
                {
                    const SnapshotField &snapshot_field = snap->fields[found];
                    snapshot_matched[found] = true;
                    entry.snapshot_field_name = snapshot_field.name;
                    entry.snapshot_type = type_token(snapshot_field.type);
                    if (!field.serializable)
                    {
                        entry.outcome = LUCID_RESTORE_NOT_SERIALIZABLE;
                        entry.reason = "field is not serializable";
                    }
                    else if (!snapshot_field.serialized)
                    {
                        entry.outcome = LUCID_RESTORE_NOT_SERIALIZABLE;
                        entry.reason = "snapshot field was skipped because it was not serializable";
                    }
                    else if (snapshot_field.node.tag >= 5)
                    {
                        Value converted;
                        std::string why;
                        if (!value_from_snap(mod, field.type, snapshot_field.node, converted, why))
                        {
                            entry.outcome = LUCID_RESTORE_TYPE_INCOMPATIBLE;
                            entry.reason = why;
                        }
                        else
                        {
                            entry.outcome = LUCID_RESTORE_RESTORED;
                            replacements[i] = std::move(converted);
                            has_replacement[i] = true;
                        }
                    }
                    else if (field.type != snapshot_field.type)
                    {
                        entry.outcome = LUCID_RESTORE_TYPE_INCOMPATIBLE;
                        entry.reason = "snapshot field type does not match the module field type";
                    }
                    else
                    {
                        entry.outcome = LUCID_RESTORE_RESTORED;
                        replacements[i] = snapshot_field.value;
                        has_replacement[i] = true;
                    }
                }
            }
            report->entries.push_back(std::move(entry));
        }

        for (std::size_t j = 0; j < snap->fields.size(); ++j)
        {
            if (snapshot_matched[j])
            {
                continue;
            }
            const SnapshotField &snapshot_field = snap->fields[j];
            RestoreEntryData entry;
            entry.field_name = snapshot_field.name;
            entry.snapshot_field_name = snapshot_field.name;
            entry.snapshot_type = type_token(snapshot_field.type);
            entry.outcome = LUCID_RESTORE_MISSING_IN_MODULE;
            entry.reason = "field is not present in the new module";
            report->entries.push_back(std::move(entry));
        }

        std::vector<Value> new_state = inst->state;
        for (std::size_t i = 0; i < mod.states.size(); ++i)
        {
            if (has_replacement[i])
            {
                new_state[i] = replacements[i];
            }
        }
        if (state_memory_bytes(new_state) > inst->limits.memory_bytes)
        {
            inst->poisoned = true;
            return fail(error, LUCID_ERR_LIMIT_MEMORY,
                        "instance memory limit exceeded while restoring snapshot");
        }
        inst->last_result_string.clear();
        inst->state = std::move(new_state);

        std::uint64_t token = 0;
        {
            std::lock_guard<std::mutex> lock(self->mutex);
            token = self->reports.create(report);
        }
        if (token == 0)
        {
            return fail(error, LUCID_ERR_OUT_OF_HOST_MEMORY, "restore report table is full");
        }
        out_report->token = token;
    }
    catch (const std::bad_alloc &)
    {
        inst->poisoned = true;
        return fail(error, LUCID_ERR_LIMIT_MEMORY,
                    "allocation failed while restoring snapshot");
    }
    catch (...)
    {
        return fail(error, LUCID_ERR_INTERNAL, "failed to restore snapshot");
    }
    return LUCID_OK;
}

extern "C" lucid_status lucid_restore_report_count(lucid_runtime *runtime,
                                                   lucid_restore_report report,
                                                   uint32_t *out_count,
                                                   lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_count)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid report count arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_report(report.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "restore report token is not valid");
    }
    *out_count = static_cast<std::uint32_t>(data->entries.size());
    return LUCID_OK;
}

extern "C" lucid_status lucid_restore_report_info(lucid_runtime *runtime,
                                                  lucid_restore_report report,
                                                  uint32_t index,
                                                  lucid_restore_entry *out_entry,
                                                  lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime || !out_entry)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "invalid report info arguments");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    auto data = self->get_report(report.token);
    if (!data)
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "restore report token is not valid");
    }
    if (index >= data->entries.size())
    {
        return fail(error, LUCID_ERR_OUT_OF_BOUNDS, "restore report entry index is out of bounds");
    }
    const RestoreEntryData &entry = data->entries[index];
    std::memset(out_entry, 0, sizeof(*out_entry));
    out_entry->field_name.data = entry.field_name.data();
    out_entry->field_name.length = entry.field_name.size();
    if (!entry.snapshot_field_name.empty())
    {
        out_entry->snapshot_field_name.data = entry.snapshot_field_name.data();
        out_entry->snapshot_field_name.length = entry.snapshot_field_name.size();
    }
    out_entry->field_type = entry.field_type;
    out_entry->snapshot_type = entry.snapshot_type;
    out_entry->outcome = entry.outcome;
    out_entry->reason.data = entry.reason.data();
    out_entry->reason.length = entry.reason.size();
    return LUCID_OK;
}

extern "C" lucid_status lucid_restore_report_release(lucid_runtime *runtime,
                                                     lucid_restore_report report,
                                                     lucid_error *error)
{
    clear_error_obj(error);
    if (!runtime)
    {
        return fail(error, LUCID_ERR_INVALID_ARGUMENT, "runtime must not be null");
    }
    Runtime *self = reinterpret_cast<Runtime *>(runtime);
    std::lock_guard<std::mutex> lock(self->mutex);
    if (!self->reports.release(report.token))
    {
        return fail(error, LUCID_ERR_BAD_HANDLE, "restore report token is not valid");
    }
    return LUCID_OK;
}
