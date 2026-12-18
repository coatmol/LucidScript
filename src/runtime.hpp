#pragma once

#include <lucid/lucid.h>

#include "module_io.hpp"
#include "vm.hpp"

#include <atomic>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace lucid
{
    namespace rt
    {

        constexpr std::uint64_t kTokenIndexMask = 0xFFFFFFull;
        constexpr std::uint32_t kTokenGenMask = 0xFFFFFu;
        constexpr int kTokenGenShift = 24;
        constexpr int kTokenTagShift = 44;

        template <typename T>
        struct TokenTable
        {
            struct Entry
            {
                std::uint32_t generation = 0;
                bool live = false;
                std::shared_ptr<T> value;
            };

            std::uint64_t tag = 0;
            std::deque<Entry> entries;
            std::vector<std::uint32_t> free_slots;
            std::uint32_t live = 0;

            void init(std::uint64_t runtime_tag)
            {
                tag = runtime_tag;
            }

            std::uint64_t make(std::uint32_t index, std::uint32_t generation) const
            {
                return (tag << kTokenTagShift) |
                       (static_cast<std::uint64_t>(generation) << kTokenGenShift) |
                       static_cast<std::uint64_t>(index + 1);
            }

            std::uint64_t create(std::shared_ptr<T> value)
            {
                std::uint32_t index = 0;
                if (!free_slots.empty())
                {
                    index = free_slots.back();
                    free_slots.pop_back();
                }
                else
                {
                    if (entries.size() + 1 >= kTokenIndexMask)
                    {
                        return 0;
                    }
                    index = static_cast<std::uint32_t>(entries.size());
                    entries.emplace_back();
                }
                Entry &entry = entries[index];
                if (entry.generation == 0)
                {
                    entry.generation = 1;
                }
                entry.value = std::move(value);
                entry.live = true;
                ++live;
                return make(index, entry.generation);
            }

            std::shared_ptr<T> get(std::uint64_t token) const
            {
                if (token == 0)
                {
                    return nullptr;
                }
                if ((token >> kTokenTagShift) != tag)
                {
                    return nullptr;
                }
                std::uint64_t id = token & kTokenIndexMask;
                if (id == 0)
                {
                    return nullptr;
                }
                std::uint64_t index = id - 1;
                if (index >= entries.size())
                {
                    return nullptr;
                }
                std::uint32_t generation =
                    static_cast<std::uint32_t>((token >> kTokenGenShift) & kTokenGenMask);
                const Entry &entry = entries[static_cast<std::size_t>(index)];
                if (!entry.live || entry.generation != generation)
                {
                    return nullptr;
                }
                return entry.value;
            }

            bool release(std::uint64_t token)
            {
                if (token == 0)
                {
                    return false;
                }
                if ((token >> kTokenTagShift) != tag)
                {
                    return false;
                }
                std::uint64_t id = token & kTokenIndexMask;
                if (id == 0)
                {
                    return false;
                }
                std::uint64_t index = id - 1;
                if (index >= entries.size())
                {
                    return false;
                }
                std::uint32_t generation =
                    static_cast<std::uint32_t>((token >> kTokenGenShift) & kTokenGenMask);
                Entry &entry = entries[static_cast<std::size_t>(index)];
                if (!entry.live || entry.generation != generation)
                {
                    return false;
                }
                entry.live = false;
                entry.value.reset();
                --live;
                if (entry.generation < kTokenGenMask)
                {
                    ++entry.generation;
                    free_slots.push_back(static_cast<std::uint32_t>(index));
                }
                return true;
            }

            template <typename Fn>
            void for_each_live(Fn &&fn) const
            {
                for (const Entry &entry : entries)
                {
                    if (entry.live && entry.value)
                    {
                        fn(*entry.value);
                    }
                }
            }
        };

        struct TypeField
        {
            std::string name;
            std::shared_ptr<struct TypeDesc> type;
            std::uint32_t word_offset = 0;
            std::uint32_t word_count = 0;
        };

        struct TypeDesc
        {
            std::uint64_t token = 0;
            lucid_type_kind kind = LUCID_TYPE_NONE;
            std::string name;
            std::uint32_t param_count = 0;
            std::uint32_t word_count = 0;
            std::vector<std::shared_ptr<TypeDesc>> children;
            std::vector<TypeField> fields;
            std::vector<std::string> members;
        };

        struct ModuleData
        {
            Module module;
            std::uint64_t encoded_size = 0;
            std::vector<std::string> qualified_states;
            std::vector<std::string> qualified_imports;
            std::vector<std::string> qualified_exports;
            std::vector<std::shared_ptr<TypeDesc>> type_descs;
            std::unordered_map<std::string, std::shared_ptr<TypeDesc>> types_by_name;

            ModuleData(Module m, std::uint64_t bytes);
        };

        struct SnapNode
        {
            std::uint8_t tag = 0;
            Value value;
            std::string type_name;
            std::string member_name;
            std::vector<std::string> field_names;
            std::vector<SnapNode> children;
        };

        struct HostBinding
        {
            lucid_host_fn function = nullptr;
            void *context = nullptr;
        };

        struct InstanceData;

        struct TaskData
        {
            InstanceData *instance = nullptr;
            VmExecution execution;
            std::uint64_t token = 0;
            bool finished = false;
            bool paused = false;
            std::deque<std::string> debug_text;
            std::vector<std::uint64_t> view_tokens;
        };

        struct DebugViewData
        {
            std::uint64_t task = 0;
            InstanceData *instance = nullptr;
            Value value;
        };

        struct Breakpoint
        {
            std::uint32_t id = 0;
            std::string source;
            std::uint32_t line = 0;
            std::string function;
            std::uint32_t instruction = 0;
            bool at_instruction = false;
        };

        struct InstanceData
        {
            std::shared_ptr<ModuleData> module;
            std::vector<Value> state;
            GcHeap heap;
            std::vector<HostBinding> imports;
            lucid_limits limits;
            bool poisoned = false;
            std::atomic<bool> busy{false};
            std::uint64_t base_bytes = 0;
            std::string last_result_string;
            std::vector<std::shared_ptr<TaskData>> tasks;
            std::vector<Breakpoint> breakpoints;
            std::uint32_t next_breakpoint = 1;
        };

        struct SnapshotField
        {
            std::string name;
            TypeId type = kTypeNone;
            Value value;
            bool serialized = true;
            SnapNode node;
        };

        struct SnapshotData
        {
            std::uint32_t flags = 0;
            std::string module_name;
            std::vector<SnapshotField> fields;
            std::uint64_t bytes = 0;
        };

        struct RestoreEntryData
        {
            std::string field_name;
            std::string snapshot_field_name;
            std::string reason;
            lucid_type field_type{0};
            lucid_type snapshot_type{0};
            lucid_restore_outcome outcome = LUCID_RESTORE_MISSING_IN_SNAPSHOT;
        };

        struct ReportData
        {
            std::vector<RestoreEntryData> entries;
        };

        struct Runtime
        {
            std::mutex mutex;
            std::uint64_t tag = 0;
            TokenTable<ModuleData> modules;
            TokenTable<InstanceData> instances;
            TokenTable<TaskData> tasks;
            TokenTable<DebugViewData> views;
            TokenTable<SnapshotData> snapshots;
            TokenTable<ReportData> reports;
            TokenTable<TypeDesc> types;
            std::unordered_map<void *, std::size_t> buffers;
            std::unordered_map<std::string, lucid_type> function_types;

            std::shared_ptr<TypeDesc> primitive_desc[5];
            lucid_type primitive_lucid[5];

            Runtime();

            lucid_type make_type(std::shared_ptr<TypeDesc> desc);
            lucid_type primitive(TypeKind type) const;
            lucid_type function_type(const ModuleData &data, const FunctionSig &sig);
            void bind_module_types(ModuleData &data);

            std::shared_ptr<ModuleData> get_module(std::uint64_t token);
            std::shared_ptr<InstanceData> get_instance(std::uint64_t token);
            std::shared_ptr<TaskData> get_task(std::uint64_t token);
            std::shared_ptr<SnapshotData> get_snapshot(std::uint64_t token);
            std::shared_ptr<ReportData> get_report(std::uint64_t token);

            lucid_bytes make_buffer(const void *data, std::size_t length, lucid_status &status);
            bool release_buffer(lucid_bytes *bytes);
        };

        struct BusyGuard
        {
            InstanceData *instance = nullptr;
            bool acquired = false;

            explicit BusyGuard(InstanceData *inst) : instance(inst)
            {
                if (instance)
                {
                    bool expected = false;
                    if (instance->busy.compare_exchange_strong(expected, true))
                    {
                        acquired = true;
                    }
                }
            }
            ~BusyGuard()
            {
                if (acquired && instance)
                {
                    instance->busy.store(false);
                }
            }
            BusyGuard(const BusyGuard &) = delete;
            BusyGuard &operator=(const BusyGuard &) = delete;

            bool ok() const
            {
                return acquired;
            }
        };

        struct HostBridge
        {
            InstanceData *instance = nullptr;
            const Module *module = nullptr;
            const ModuleData *module_data = nullptr;
        };

        lucid_status host_bridge_call(void *context, std::uint32_t import_index,
                                      const Value *args, std::uint32_t arg_count, Value &result,
                                      std::string &message);

        void clear_error_obj(lucid_error *error);
        lucid_status fail(lucid_error *error, lucid_status status, const std::string &message);
        void fill_error_obj(lucid_error *error, lucid_status status, const std::string &message,
                            const std::string &source, std::uint32_t line, std::uint32_t column,
                            const VmError *vm_error = nullptr);
        void fill_value(const Value &value, const std::string *borrowed_string,
                        lucid_value *out);
        void fill_value(const ModuleData *module_data, const Value &value,
                        const std::string *borrowed_string, lucid_value *out);
        lucid_type type_token_for(Runtime &runtime, TypeKind type);

        bool str_slice_valid(lucid_str text);
        std::string str_to_std(lucid_str text);
        bool value_from_lucid(const Module &module, const lucid_value &input, TypeId expected,
                              Value &out, lucid_status &status, std::string &message,
                              Runtime *runtime);
        bool build_snap_node(const Module &module, TypeId type, const Value &value, SnapNode &node);
        bool value_from_snap(const Module &module, TypeId expected, const SnapNode &node, Value &out,
                             std::string &message);
        std::uint64_t instance_memory_bytes(const InstanceData &instance);
        std::uint64_t instance_memory_bytes_with(const InstanceData &instance,
                                                 std::size_t replace_index,
                                                 const Value *replacement);
        int find_state_index(const Module &module, const std::string &name);
        int find_export_index(const Module &module, const std::string &name);
        std::string qualified_name(const std::string &module_name, const std::string &name);
        std::string metadata_name(const std::string &module_name, const std::string &name);
        std::string manifest_json(const ModuleData &data);
        std::string encode_snapshot(const SnapshotData &snapshot);
        bool decode_snapshot(Runtime &runtime, const std::uint8_t *data, std::size_t length,
                             SnapshotData &out, std::string &message);
        void populate_snapshot_info(const SnapshotData &snapshot, lucid_snapshot_info *out);
        void fill_data_value(const Value &value, lucid_type type, lucid_data_value *out);
        std::uint64_t snapshot_size_estimate(const SnapshotData &snapshot);

    } // namespace rt
} // namespace lucid
