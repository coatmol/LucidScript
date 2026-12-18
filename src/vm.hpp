#pragma once

#include "module.hpp"

#include <lucid/lucid.h>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace lucid
{

    struct HeapObject;

    struct Value
    {
        TypeId type = kTypeNone;
        std::uint16_t tag = 0;
        std::uint64_t words[8]{};
        std::uint8_t word_count = 0;
        std::vector<Value> items;
        std::shared_ptr<HeapObject> heap;
        bool boolean = false;
        std::int64_t integer = 0;
        double floating = 0.0;
        std::string string;

        static Value none();
        static Value boolean_value(bool value);
        static Value int_value(std::int64_t value);
        static Value float_value(double value);
        static Value string_value(std::string value);
        static Value default_for(const Module &module, TypeId type);
        static Value from_constant(const Module &module, const ConstantValue &constant);
    };

    struct HeapObject
    {
        std::vector<Value> elements;
        std::vector<std::pair<Value, Value>> entries;
    };

    struct VmTraceFrame
    {
        std::string function;
        std::string source;
        std::uint32_t line = 0;
        std::uint32_t column = 0;
    };

    struct VmError
    {
        lucid_status status = LUCID_OK;
        std::string message;
        std::string source;
        std::uint32_t line = 0;
        std::uint32_t column = 0;
        std::vector<VmTraceFrame> frames;

        void clear()
        {
            status = LUCID_OK;
            message.clear();
            source.clear();
            line = 0;
            column = 0;
            frames.clear();
        }
    };

    struct VmCallbacks
    {
        void *context = nullptr;
        lucid_status (*call_host)(void *context, std::uint32_t import_index,
                                  const Value *args, std::uint32_t arg_count,
                                  Value &result, std::string &message) = nullptr;
    };

    struct MemoryBudget
    {
        std::uint64_t limit = 0;
        std::uint64_t used = 0;

        bool charge(std::uint64_t bytes)
        {
            if (bytes > limit || used > limit - bytes)
            {
                return false;
            }
            used += bytes;
            return true;
        }
    };

    struct Frame
    {
        std::uint32_t function = 0;
        std::uint32_t ip = 0; // absolute instruction index
        std::vector<Value> locals;
        std::vector<Value> stack;
        std::vector<std::uint32_t> cells;
        std::uint64_t charged = 0;
    };

    enum class GcKind : std::uint8_t
    {
        Instance = 0,
        Cell = 1,
        Closure = 2
    };

    struct GcObject
    {
        TypeId type = kTypeNone;
        std::vector<Value> fields;
        bool live = false;
        bool marked = false;
        std::uint64_t bytes = 0;
        GcKind kind = GcKind::Instance;
        std::uint32_t function = 0;
        std::vector<std::uint32_t> cells;
    };

    struct GcHeap
    {
        std::vector<GcObject> objects;
        std::vector<std::uint32_t> free_ids;
        std::uint64_t used = 0;
    };

    struct VmExecution
    {
        std::vector<Frame> frames;
        Value result;
        bool done = false;
        bool suspended = false;
        bool debug_paused = false;
        std::uint32_t debug_resume_ip = 0xFFFFFFFFu;
        MemoryBudget budget;
        std::uint64_t string_charges = 0;
        GcHeap heap;

        bool charge_string(std::uint64_t bytes)
        {
            if (!budget.charge(bytes))
            {
                return false;
            }
            string_charges += bytes;
            return true;
        }
    };

    struct VmContext
    {
        const Module *module = nullptr;
        std::vector<Value> *state = nullptr;
        VmCallbacks callbacks;
        std::uint32_t max_stack_depth = 0;
        std::uint64_t memory_limit = 0;
        std::uint64_t base_memory = 0;
        GcHeap *heap = nullptr;
        const std::vector<const std::vector<Frame> *> *suspended_frames = nullptr;
        bool debug_enabled = false;
        std::uint32_t debug_mode = 0;
        std::uint32_t debug_origin_depth = 0;
        std::uint32_t debug_origin_line = 0;
        bool debug_stepping = false;
        const std::vector<std::pair<std::string, std::uint32_t>> *debug_breakpoints = nullptr;
        const std::vector<std::pair<std::string, std::uint32_t>> *debug_instruction_breakpoints =
            nullptr;
    };

    lucid_status vm_start(const VmContext &context, std::uint32_t function_index,
                          const std::vector<Value> &args, VmExecution &execution,
                          VmError &error);

    lucid_status vm_run(const VmContext &context, VmExecution &execution, std::uint64_t fuel,
                        VmError &error);

    inline std::uint64_t class_object_bytes(std::size_t field_count)
    {
        return 32 + static_cast<std::uint64_t>(field_count) * sizeof(Value);
    }

    inline std::uint64_t cell_object_bytes()
    {
        return 32 + static_cast<std::uint64_t>(sizeof(Value));
    }

    inline std::uint64_t closure_object_bytes(std::size_t capture_count)
    {
        return 48 + static_cast<std::uint64_t>(capture_count) * 8;
    }

    inline GcHeap &vm_heap(const VmContext &context, VmExecution &execution)
    {
        return context.heap != nullptr ? *context.heap : execution.heap;
    }

} // namespace lucid
