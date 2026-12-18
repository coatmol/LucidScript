#include "vm.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace lucid
{
    namespace
    {
        constexpr std::uint64_t kUnlimitedFuel = std::numeric_limits<std::uint64_t>::max();

        Value pop_value(Frame &frame)
        {
            Value value = std::move(frame.stack.back());
            frame.stack.pop_back();
            return value;
        }

        bool push_value(VmExecution &execution, Frame &frame, Value value)
        {
            if (frame.stack.size() == frame.stack.capacity())
            {
                std::size_t old_cap = frame.stack.capacity();
                std::size_t new_cap = old_cap < 8 ? 8 : old_cap * 2;
                if (new_cap > 1u << 20)
                {
                    return false;
                }
                std::uint64_t extra =
                    static_cast<std::uint64_t>(new_cap - old_cap) * sizeof(Value);
                if (!execution.budget.charge(extra))
                {
                    return false;
                }
                frame.charged += extra;
                frame.stack.reserve(new_cap);
            }
            frame.stack.push_back(std::move(value));
            return true;
        }

        struct Location
        {
            std::uint32_t line = 0;
            std::uint32_t column = 0;
        };

        Location frame_location(const Module &module, const Frame &frame, bool previous)
        {
            Location loc;
            if (frame.function >= module.functions.size())
            {
                return loc;
            }
            const Function &fn = module.functions[frame.function];
            std::uint32_t ip = frame.ip;
            if (previous && ip > fn.code_offset)
            {
                --ip;
            }
            if (ip < fn.code_offset)
            {
                ip = fn.code_offset;
            }
            std::uint32_t rel = ip - fn.code_offset;
            if (rel >= fn.lines.size())
            {
                if (fn.lines.empty())
                {
                    return loc;
                }
                rel = static_cast<std::uint32_t>(fn.lines.size() - 1);
            }
            loc.line = fn.lines[rel].line;
            loc.column = fn.lines[rel].column;
            return loc;
        }

        void fill_trace(const VmContext &context, VmExecution &execution, VmError &error)
        {
            error.frames.clear();
            if (!context.module)
            {
                return;
            }
            const Module &module = *context.module;
            const std::string source = module.sources.empty() ? std::string() : module.sources[0];
            for (std::size_t i = execution.frames.size(); i > 0; --i)
            {
                const Frame &frame = execution.frames[i - 1];
                bool innermost = (i == execution.frames.size());
                Location loc = frame_location(module, frame, !innermost);
                VmTraceFrame trace;
                if (frame.function < module.functions.size())
                {
                    trace.function = module.functions[frame.function].name;
                }
                trace.source = source;
                trace.line = loc.line;
                trace.column = loc.column;
                error.frames.push_back(std::move(trace));
            }
            if (!execution.frames.empty())
            {
                Location loc = frame_location(module, execution.frames.back(), false);
                error.source = source;
                error.line = loc.line;
                error.column = loc.column;
            }
            else
            {
                error.source = source;
                error.line = 0;
                error.column = 0;
            }
        }

        lucid_status trap(const VmContext &context, VmExecution &execution,
                          lucid_status status, const std::string &message, VmError &error)
        {
            error.status = status;
            error.message = message;
            fill_trace(context, execution, error);
            return status;
        }

        bool alloc_gc(VmExecution &execution, GcHeap &heap, GcObject proto, std::uint32_t &id)
        {
            const std::uint64_t bytes = proto.bytes;
            if (!execution.budget.charge(bytes))
            {
                return false;
            }
            if (heap.objects.empty())
            {
                heap.objects.emplace_back();
            }
            if (!heap.free_ids.empty())
            {
                id = heap.free_ids.back();
                heap.free_ids.pop_back();
            }
            else
            {
                heap.objects.emplace_back();
                id = static_cast<std::uint32_t>(heap.objects.size() - 1);
            }
            proto.live = true;
            proto.marked = false;
            proto.bytes = bytes;
            heap.objects[id] = std::move(proto);
            heap.used += bytes;
            return true;
        }

        bool alloc_cell(const VmContext &context, VmExecution &execution, const Value &initial,
                        std::uint32_t &id)
        {
            GcObject proto;
            proto.kind = GcKind::Cell;
            proto.type = initial.type;
            proto.bytes = cell_object_bytes();
            proto.fields.push_back(initial);
            return alloc_gc(execution, vm_heap(context, execution), std::move(proto), id);
        }

        lucid_status add_frame(const VmContext &context, VmExecution &execution,
                               std::uint32_t function_index, const std::vector<Value> &args,
                               VmError &error, const std::vector<std::uint32_t> *captured = nullptr)
        {
            if (!context.module || function_index >= context.module->functions.size())
            {
                error.status = LUCID_ERR_INTERNAL;
                error.message = "invalid function index";
                return error.status;
            }
            if (execution.frames.size() + 1 > context.max_stack_depth)
            {
                error.status = LUCID_ERR_LIMIT_STACK;
                error.message = "maximum call stack depth exceeded";
                fill_trace(context, execution, error);
                return error.status;
            }
            const Function &fn = context.module->functions[function_index];
            std::uint64_t bytes = 64 +
                                  static_cast<std::uint64_t>(fn.locals.size()) * sizeof(Value) +
                                  8 * sizeof(Value);
            if (!execution.budget.charge(bytes))
            {
                error.status = LUCID_ERR_LIMIT_MEMORY;
                error.message = "instance memory limit exceeded";
                fill_trace(context, execution, error);
                return error.status;
            }
            Frame frame;
            frame.function = function_index;
            frame.ip = fn.code_offset;
            frame.charged = bytes;
            frame.locals.reserve(fn.locals.size());
            for (std::size_t i = 0; i < fn.locals.size(); ++i)
            {
                if (i < args.size())
                {
                    frame.locals.push_back(args[i]);
                }
                else
                {
                    frame.locals.push_back(Value::default_for(*context.module, fn.locals[i]));
                }
            }
            frame.stack.reserve(8);
            frame.cells.assign(fn.locals.size(), 0);
            if (captured != nullptr)
            {
                if (captured->size() != fn.capture_slots.size())
                {
                    if (bytes <= execution.budget.used)
                    {
                        execution.budget.used -= bytes;
                    }
                    error.status = LUCID_ERR_INTERNAL;
                    error.message = "closure capture count does not match the function";
                    return error.status;
                }
                for (std::size_t i = 0; i < fn.capture_slots.size(); ++i)
                {
                    frame.cells[fn.capture_slots[i]] = (*captured)[i];
                }
            }
            for (std::uint16_t slot : fn.cell_slots)
            {
                if (frame.cells[slot] != 0)
                {
                    continue;
                }
                std::uint32_t id = 0;
                Value initial = slot < frame.locals.size() ? frame.locals[slot] : Value::none();
                if (!alloc_cell(context, execution, initial, id))
                {
                    if (bytes <= execution.budget.used)
                    {
                        execution.budget.used -= bytes;
                    }
                    error.status = LUCID_ERR_LIMIT_MEMORY;
                    error.message = "instance memory limit exceeded";
                    fill_trace(context, execution, error);
                    return error.status;
                }
                frame.cells[slot] = id;
            }
            execution.frames.push_back(std::move(frame));
            return LUCID_OK;
        }

        bool checked_add(std::int64_t a, std::int64_t b, std::int64_t &out)
        {
            if ((b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) ||
                (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b))
            {
                return false;
            }
            out = a + b;
            return true;
        }

        bool checked_sub(std::int64_t a, std::int64_t b, std::int64_t &out)
        {
            if ((b < 0 && a > std::numeric_limits<std::int64_t>::max() + b) ||
                (b > 0 && a < std::numeric_limits<std::int64_t>::min() + b))
            {
                return false;
            }
            out = a - b;
            return true;
        }

        bool checked_mul(std::int64_t a, std::int64_t b, std::int64_t &out)
        {
            if (a == 0 || b == 0)
            {
                out = 0;
                return true;
            }
            if (a > 0)
            {
                if (b > 0)
                {
                    if (a > std::numeric_limits<std::int64_t>::max() / b)
                    {
                        return false;
                    }
                }
                else
                {
                    if (b < std::numeric_limits<std::int64_t>::min() / a)
                    {
                        return false;
                    }
                }
            }
            else
            {
                if (b > 0)
                {
                    if (a < std::numeric_limits<std::int64_t>::min() / b)
                    {
                        return false;
                    }
                }
                else
                {
                    if (b < std::numeric_limits<std::int64_t>::max() / a)
                    {
                        return false;
                    }
                }
            }
            out = a * b;
            return true;
        }

        bool floor_div(std::int64_t a, std::int64_t b, std::int64_t &out)
        {
            if (b == 0)
            {
                return false;
            }
            if (a == std::numeric_limits<std::int64_t>::min() && b == -1)
            {
                return false;
            }
            std::int64_t q = a / b;
            std::int64_t r = a % b;
            if (r != 0 && ((r < 0) != (b < 0)))
            {
                --q;
            }
            out = q;
            return true;
        }

        std::uint64_t value_heap_bytes(const Value &value)
        {
            std::uint64_t total = value.string.size();
            total += static_cast<std::uint64_t>(value.items.size()) * sizeof(Value);
            for (const Value &item : value.items)
            {
                total += value_heap_bytes(item);
            }
            return total;
        }

        bool push_copied(VmExecution &execution, Frame &frame, const Value &value)
        {
            if (!value.items.empty())
            {
                std::uint64_t bytes = value_heap_bytes(value);
                if (bytes != 0 && !execution.budget.charge(bytes))
                {
                    return false;
                }
                if (!push_value(execution, frame, value))
                {
                    if (bytes != 0 && execution.budget.used >= bytes)
                    {
                        execution.budget.used -= bytes;
                    }
                    return false;
                }
                return true;
            }
            return push_value(execution, frame, value);
        }

        void note_value(const Module &module, GcHeap &heap, const Value &value,
                        std::vector<std::uint32_t> &work)
        {
            if (value.integer > 0 &&
                (is_class_type(module, value.type) || is_function_type(module, value.type)))
            {
                auto id = static_cast<std::uint32_t>(value.integer);
                if (id < heap.objects.size())
                {
                    GcObject &object = heap.objects[id];
                    if (object.live && !object.marked)
                    {
                        object.marked = true;
                        work.push_back(id);
                    }
                }
            }
            for (const Value &item : value.items)
            {
                note_value(module, heap, item, work);
            }
            if (value.heap)
            {
                for (const Value &element : value.heap->elements)
                {
                    note_value(module, heap, element, work);
                }
                for (const auto &entry : value.heap->entries)
                {
                    note_value(module, heap, entry.first, work);
                    note_value(module, heap, entry.second, work);
                }
            }
        }

        void collect_objects(const VmContext &context, VmExecution &execution)
        {
            if (!context.module)
            {
                return;
            }
            const Module &module = *context.module;
            GcHeap &heap = vm_heap(context, execution);
            for (GcObject &object : heap.objects)
            {
                object.marked = false;
            }
            std::vector<std::uint32_t> work;
            auto note = [&](const Value &value) { note_value(module, heap, value, work); };
            if (context.state)
            {
                for (const Value &value : *context.state)
                {
                    note(value);
                }
            }
            auto note_frame = [&](const Frame &frame) {
                for (const Value &value : frame.locals)
                {
                    note(value);
                }
                for (const Value &value : frame.stack)
                {
                    note(value);
                }
                for (std::uint32_t cell : frame.cells)
                {
                    if (cell == 0 || cell >= heap.objects.size())
                    {
                        continue;
                    }
                    GcObject &object = heap.objects[cell];
                    if (object.live && !object.marked)
                    {
                        object.marked = true;
                        work.push_back(cell);
                    }
                }
            };
            for (const Frame &frame : execution.frames)
            {
                note_frame(frame);
            }
            if (context.suspended_frames)
            {
                for (const std::vector<Frame> *frames : *context.suspended_frames)
                {
                    if (!frames)
                    {
                        continue;
                    }
                    for (const Frame &frame : *frames)
                    {
                        note_frame(frame);
                    }
                }
            }
            note(execution.result);
            for (std::size_t i = 0; i < work.size(); ++i)
            {
                const GcObject &object = heap.objects[work[i]];
                for (std::uint32_t cell : object.cells)
                {
                    if (cell == 0 || cell >= heap.objects.size())
                    {
                        continue;
                    }
                    GcObject &child = heap.objects[cell];
                    if (child.live && !child.marked)
                    {
                        child.marked = true;
                        work.push_back(cell);
                    }
                }
                for (const Value &field : object.fields)
                {
                    note(field);
                }
            }
            for (std::uint32_t id = 1; id < heap.objects.size(); ++id)
            {
                GcObject &object = heap.objects[id];
                if (!object.live || object.marked)
                {
                    continue;
                }
                if (object.bytes <= execution.budget.used)
                {
                    execution.budget.used -= object.bytes;
                }
                else
                {
                    execution.budget.used = 0;
                }
                if (object.bytes <= heap.used)
                {
                    heap.used -= object.bytes;
                }
                else
                {
                    heap.used = 0;
                }
                object.fields.clear();
                object.cells.clear();
                object.function = 0;
                object.kind = GcKind::Instance;
                object.live = false;
                object.bytes = 0;
                object.type = kTypeNone;
                heap.free_ids.push_back(id);
            }
        }

        std::uint64_t float_bits(double value)
        {
            std::uint64_t bits = 0;
            std::memcpy(&bits, &value, 8);
            return bits;
        }

        double float_from_bits(std::uint64_t bits)
        {
            double value = 0.0;
            std::memcpy(&value, &bits, 8);
            return value;
        }

        std::uint64_t word_from_scalar(const Value &value)
        {
            if (value.type == TypeKind::Bool)
            {
                return value.boolean ? 1u : 0u;
            }
            if (value.type == TypeKind::Int)
            {
                std::uint64_t bits = 0;
                std::memcpy(&bits, &value.integer, 8);
                return bits;
            }
            if (value.type == TypeKind::Float)
            {
                return float_bits(value.floating);
            }
            if (value.word_count > 0)
            {
                return value.words[0];
            }
            return value.tag;
        }

        Value scalar_from_word(const Module &module, TypeId type, std::uint64_t word)
        {
            if (type == TypeKind::Bool)
            {
                return Value::boolean_value(word != 0);
            }
            if (type == TypeKind::Int)
            {
                std::int64_t integer = 0;
                std::memcpy(&integer, &word, 8);
                return Value::int_value(integer);
            }
            if (type == TypeKind::Float)
            {
                return Value::float_value(float_from_bits(word));
            }
            Value value;
            value.type = type;
            if (type_index_valid(module, type) && type_form(module, type) == TypeForm::Enum)
            {
                value.tag = static_cast<std::uint16_t>(word);
                value.word_count = 1;
                value.words[0] = word;
                return value;
            }
            if (type_index_valid(module, type) && type_form(module, type) == TypeForm::Struct)
            {
                value.word_count = static_cast<std::uint8_t>(module.types[type.value].word_count);
                if (value.word_count > 0)
                {
                    value.words[0] = word;
                }
                return value;
            }
            return value;
        }

        void append_field_words(const Module &module, std::vector<std::uint64_t> &out,
                                const Value &value)
        {
            if (type_index_valid(module, value.type) &&
                type_form(module, value.type) == TypeForm::Struct)
            {
                for (std::uint8_t i = 0; i < value.word_count; ++i)
                {
                    out.push_back(value.words[i]);
                }
                return;
            }
            out.push_back(word_from_scalar(value));
        }

        bool values_equal(const Module &module, const Value &left, const Value &right,
                          std::uint64_t &visits)
        {
            visits += 2;
            if (left.type != right.type)
            {
                return false;
            }
            if (!type_index_valid(module, left.type) || is_primitive(left.type))
            {
                if (left.type == TypeKind::Float)
                {
                    return left.floating == right.floating;
                }
                if (left.type == TypeKind::Int)
                {
                    return left.integer == right.integer;
                }
                if (left.type == TypeKind::Bool)
                {
                    return left.boolean == right.boolean;
                }
                if (left.type == TypeKind::String)
                {
                    return left.string == right.string;
                }
                return true;
            }
            const ModuleType &desc = module.types[left.type.value];
            switch (desc.form)
            {
            case TypeForm::Enum:
                return left.tag == right.tag;
            case TypeForm::Variant:
                return left.tag == right.tag && left.items.size() == right.items.size() &&
                       (left.items.empty() || values_equal(module, left.items[0], right.items[0], visits));
            case TypeForm::Struct:
            {
                std::size_t cursor = 0;
                for (const StructFieldDesc &field : desc.fields)
                {
                    TypeForm form = type_form(module, field.type);
                    std::uint16_t count = field.word_count;
                    if (cursor + count > left.word_count || cursor + count > right.word_count)
                    {
                        return false;
                    }
                    if (field.type == TypeKind::Float)
                    {
                        if (float_from_bits(left.words[cursor]) != float_from_bits(right.words[cursor]))
                        {
                            return false;
                        }
                    }
                    else if (form == TypeForm::Struct)
                    {
                        Value nested_l;
                        Value nested_r;
                        nested_l.type = field.type;
                        nested_r.type = field.type;
                        nested_l.word_count = static_cast<std::uint8_t>(count);
                        nested_r.word_count = static_cast<std::uint8_t>(count);
                        for (std::uint16_t i = 0; i < count; ++i)
                        {
                            nested_l.words[i] = left.words[cursor + i];
                            nested_r.words[i] = right.words[cursor + i];
                        }
                        if (!values_equal(module, nested_l, nested_r, visits))
                        {
                            return false;
                        }
                    }
                    else if (left.words[cursor] != right.words[cursor])
                    {
                        return false;
                    }
                    cursor += count;
                }
                return true;
            }
            case TypeForm::Optional:
                if ((left.tag == 0) != (right.tag == 0))
                {
                    return false;
                }
                if (left.tag == 0)
                {
                    return true;
                }
                if (left.items.empty() || right.items.empty())
                {
                    return false;
                }
                return values_equal(module, left.items[0], right.items[0], visits);
            case TypeForm::Result:
                if ((left.tag == 0) != (right.tag == 0))
                {
                    return false;
                }
                if (left.items.empty() || right.items.empty())
                {
                    return left.items.empty() && right.items.empty();
                }
                return values_equal(module, left.items[0], right.items[0], visits);
            case TypeForm::Tuple:
                if (left.items.size() != right.items.size())
                {
                    return false;
                }
                for (std::size_t i = 0; i < left.items.size(); ++i)
                {
                    if (!values_equal(module, left.items[i], right.items[i], visits))
                    {
                        return false;
                    }
                }
                return true;
            case TypeForm::Array:
                if (!left.heap || !right.heap ||
                    left.heap->elements.size() != right.heap->elements.size())
                {
                    return false;
                }
                for (std::size_t i = 0; i < left.heap->elements.size(); ++i)
                {
                    if (!values_equal(module, left.heap->elements[i], right.heap->elements[i],
                                      visits))
                    {
                        return false;
                    }
                }
                return true;
            case TypeForm::Map:
                if (!left.heap || !right.heap ||
                    left.heap->entries.size() != right.heap->entries.size())
                {
                    return false;
                }
                for (const auto &entry : left.heap->entries)
                {
                    bool found = false;
                    for (const auto &other : right.heap->entries)
                    {
                        if (values_equal(module, entry.first, other.first, visits))
                        {
                            found = values_equal(module, entry.second, other.second, visits);
                            break;
                        }
                    }
                    if (!found)
                    {
                        return false;
                    }
                }
                return true;
            case TypeForm::Class:
            case TypeForm::Function:
                return left.integer == right.integer;
            case TypeForm::Handle:
                return left.type == right.type && left.integer == right.integer;
            case TypeForm::Primitive:
                return true;
            }
            return false;
        }

        lucid_status return_from_frame(const VmContext &context, VmExecution &execution, Value result,
                                       VmError &error)
        {
            if (execution.frames.empty())
            {
                execution.result = std::move(result);
                execution.done = true;
                return LUCID_OK;
            }
            Frame &frame = execution.frames.back();
            std::uint64_t charged = frame.charged;
            execution.frames.pop_back();
            if (charged <= execution.budget.used)
            {
                execution.budget.used -= charged;
            }
            if (execution.frames.empty())
            {
                execution.result = std::move(result);
                execution.done = true;
                return LUCID_OK;
            }
            Frame &caller = execution.frames.back();
            if (!push_value(execution, caller, std::move(result)))
            {
                if (caller.ip > 0)
                {
                    --caller.ip;
                }
                return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                            "instance memory limit exceeded", error);
            }
            return LUCID_OK;
        }

        bool floor_mod(std::int64_t a, std::int64_t b, std::int64_t &out)
        {
            if (b == 0)
            {
                return false;
            }
            if (a == std::numeric_limits<std::int64_t>::min() && b == -1)
            {
                return false;
            }
            std::int64_t r = a % b;
            if (r != 0 && ((r < 0) != (b < 0)))
            {
                r += b;
            }
            out = r;
            return true;
        }
    } // namespace

    Value Value::none()
    {
        Value v;
        v.type = TypeKind::None;
        return v;
    }

    Value Value::boolean_value(bool value)
    {
        Value v;
        v.type = TypeKind::Bool;
        v.boolean = value;
        return v;
    }

    Value Value::int_value(std::int64_t value)
    {
        Value v;
        v.type = TypeKind::Int;
        v.integer = value;
        return v;
    }

    Value Value::float_value(double value)
    {
        Value v;
        v.type = TypeKind::Float;
        v.floating = value;
        return v;
    }

    Value Value::string_value(std::string value)
    {
        Value v;
        v.type = TypeKind::String;
        v.string = std::move(value);
        return v;
    }

    Value Value::default_for(const Module &module, TypeId type)
    {
        if (is_primitive(type) || !type_index_valid(module, type))
        {
            switch (is_primitive(type) ? primitive_kind(type) : TypeKind::None)
            {
            case TypeKind::Bool:
                return boolean_value(false);
            case TypeKind::Int:
                return int_value(0);
            case TypeKind::Float:
                return float_value(0.0);
            case TypeKind::String:
                return string_value("");
            case TypeKind::None:
                return none();
            }
        }
        Value value;
        value.type = type;
        const ModuleType &desc = module.types[type.value];
        switch (desc.form)
        {
        case TypeForm::Enum:
            value.tag = 0;
            value.word_count = 1;
            value.words[0] = 0;
            break;
        case TypeForm::Variant:
            if (!desc.children.empty() && desc.children[0] != kTypeNone)
                value.items.push_back(default_for(module, desc.children[0]));
            break;
        case TypeForm::Struct:
            value.word_count = static_cast<std::uint8_t>(desc.word_count);
            break;
        case TypeForm::Optional:
            value.tag = 0;
            break;
        case TypeForm::Result:
            value.tag = 0;
            if (desc.children.size() == 2)
            {
                value.items.push_back(default_for(module, desc.children[1]));
            }
            break;
        case TypeForm::Tuple:
            for (TypeId child : desc.children)
            {
                value.items.push_back(default_for(module, child));
            }
            break;
        case TypeForm::Array:
        case TypeForm::Map:
            value.heap = std::make_shared<HeapObject>();
            break;
        case TypeForm::Class:
        case TypeForm::Function:
        case TypeForm::Handle:
            value.integer = 0;
            break;
        case TypeForm::Primitive:
            break;
            }
            return value;
        }

    Value Value::from_constant(const Module &module, const ConstantValue &constant)
    {
        if (is_primitive(constant.type) || !type_index_valid(module, constant.type))
        {
            switch (is_primitive(constant.type) ? primitive_kind(constant.type) : TypeKind::None)
            {
            case TypeKind::Bool:
                return boolean_value(constant.boolean);
            case TypeKind::Int:
                return int_value(constant.integer);
            case TypeKind::Float:
                return float_value(constant.floating);
            case TypeKind::String:
                return string_value(constant.string);
            case TypeKind::None:
                return none();
            }
        }
        Value value;
        value.type = constant.type;
        value.tag = constant.tag;
        const ModuleType &desc = module.types[constant.type.value];
        switch (desc.form)
        {
        case TypeForm::Enum:
            value.word_count = 1;
            value.words[0] = constant.tag;
            break;
        case TypeForm::Struct:
            value.word_count = static_cast<std::uint8_t>(
                std::min<std::size_t>(constant.words.size(), 8));
            for (std::uint8_t i = 0; i < value.word_count; ++i)
            {
                value.words[i] = constant.words[i];
            }
            break;
        case TypeForm::Optional:
        case TypeForm::Result:
        case TypeForm::Variant:
        case TypeForm::Tuple:
            for (const ConstantValue &item : constant.items)
            {
                value.items.push_back(from_constant(module, item));
            }
            break;
        case TypeForm::Array:
            value.heap = std::make_shared<HeapObject>();
            for (const ConstantValue &item : constant.items)
            {
                value.heap->elements.push_back(from_constant(module, item));
            }
            break;
        case TypeForm::Map:
            value.heap = std::make_shared<HeapObject>();
            for (std::size_t i = 0; i + 1 < constant.items.size(); i += 2)
            {
                value.heap->entries.emplace_back(from_constant(module, constant.items[i]),
                                                 from_constant(module, constant.items[i + 1]));
            }
            break;
        case TypeForm::Class:
        case TypeForm::Function:
            value.integer = 0;
            break;
        case TypeForm::Handle:
            value.integer = constant.integer;
            break;
        case TypeForm::Primitive:
            break;
        }
        return value;
    }

    lucid_status vm_start(const VmContext &context, std::uint32_t function_index,
                          const std::vector<Value> &args, VmExecution &execution, VmError &error)
    {
        error.clear();
        execution.frames.clear();
        execution.done = false;
        execution.budget.limit = context.memory_limit;
        execution.budget.used = 0;
        execution.string_charges = 0;
        if (!context.module || function_index >= context.module->functions.size())
        {
            error.status = LUCID_ERR_INTERNAL;
            error.message = "invalid function index";
            return error.status;
        }
        const Function &fn = context.module->functions[function_index];
        if (args.size() != fn.signature.params.size())
        {
            error.status = LUCID_ERR_TYPE_MISMATCH;
            error.message = "argument count does not match function signature";
            return error.status;
        }
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            if (args[i].type != fn.signature.params[i])
            {
                error.status = LUCID_ERR_TYPE_MISMATCH;
                error.message = "argument type does not match function signature";
                return error.status;
            }
        }
        if (context.heap == nullptr)
        {
            execution.heap = GcHeap{};
            execution.budget.used = context.base_memory;
        }
        else
        {
            collect_objects(context, execution);
            if (context.heap->used > context.memory_limit ||
                context.base_memory > context.memory_limit - context.heap->used)
            {
                error.status = LUCID_ERR_LIMIT_MEMORY;
                error.message = "instance memory limit exceeded";
                return error.status;
            }
            execution.budget.used = context.base_memory + context.heap->used;
        }
        lucid_status status = add_frame(context, execution, function_index, args, error);
        if (status != LUCID_OK)
        {
            error.status = status;
            error.source = context.module->sources.empty() ? std::string()
                                                           : context.module->sources[0];
            return status;
        }
        return LUCID_OK;
    }

    lucid_status vm_run(const VmContext &context, VmExecution &execution, std::uint64_t fuel,
                        VmError &error)
    {
        execution.suspended = false;
        if (execution.done)
        {
            return LUCID_OK;
        }
        if (!context.module)
        {
            error.status = LUCID_ERR_INTERNAL;
            error.message = "missing module context";
            return error.status;
        }
        const Module &module = *context.module;

        execution.debug_paused = false;
        while (!execution.done)
        {
            if (execution.frames.empty())
            {
                execution.done = true;
                execution.result = Value::none();
                break;
            }
            Frame &frame = execution.frames.back();
            if (frame.function >= module.functions.size())
            {
                return trap(context, execution, LUCID_ERR_INTERNAL, "invalid frame function",
                            error);
            }
            const Function &fn = module.functions[frame.function];
            if (frame.ip < fn.code_offset || frame.ip >= fn.code_offset + fn.code_count)
            {
                return trap(context, execution, LUCID_ERR_INTERNAL, "instruction pointer out of range",
                            error);
            }
            if (context.debug_enabled)
            {
                const bool resume_here = execution.debug_resume_ip == frame.ip;
                if (resume_here)
                {
                    execution.debug_resume_ip = 0xFFFFFFFFu;
                }
                else
                {
                    const std::uint32_t relative = frame.ip - fn.code_offset;
                    const std::uint32_t line =
                        relative < fn.lines.size() ? fn.lines[relative].line : 0;
                    const bool line_start =
                        relative == 0 || relative >= fn.lines.size() ||
                        fn.lines[relative - 1].line != line;
                    std::string source;
                    if (fn.source_index < module.sources.size())
                    {
                        source = module.sources[fn.source_index];
                    }
                    bool breakpoint = false;
                    if (line_start && line != 0 && context.debug_breakpoints)
                    {
                        for (const auto &stop : *context.debug_breakpoints)
                        {
                            if (stop.second == line && stop.first == source)
                            {
                                breakpoint = true;
                                break;
                            }
                        }
                    }
                    if (!breakpoint && context.debug_instruction_breakpoints)
                    {
                        for (const auto &stop : *context.debug_instruction_breakpoints)
                        {
                            if (stop.second == relative && stop.first == fn.name)
                            {
                                breakpoint = true;
                                break;
                            }
                        }
                    }
                    bool step_stop = false;
                    if (context.debug_stepping)
                    {
                        const std::uint32_t depth =
                            static_cast<std::uint32_t>(execution.frames.size());
                        if (context.debug_mode == 1)
                        {
                            step_stop = line != context.debug_origin_line ||
                                        depth != context.debug_origin_depth;
                        }
                        else if (context.debug_mode == 2)
                        {
                            if (depth < context.debug_origin_depth)
                            {
                                step_stop = true;
                            }
                            else if (depth == context.debug_origin_depth)
                            {
                                step_stop = line != context.debug_origin_line;
                            }
                        }
                        else if (context.debug_mode == 3)
                        {
                            step_stop = depth < context.debug_origin_depth;
                        }
                    }
                    if (breakpoint || step_stop)
                    {
                        execution.debug_paused = true;
                        execution.debug_resume_ip = frame.ip;
                        return LUCID_OK;
                    }
                }
            }
            if (fuel != kUnlimitedFuel)
            {
                if (fuel == 0)
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_FUEL,
                                "instruction fuel exhausted", error);
                }
                --fuel;
            }
            const Instruction ins = module.code[frame.ip];

            switch (ins.op)
            {
            case Op::Nop:
                ++frame.ip;
                break;
            case Op::Wait:
                if (ins.a != 0 || ins.b != 0)
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "Wait has a reserved operand",
                                error);
                }
                ++frame.ip;
                execution.suspended = true;
                return LUCID_OK;
            case Op::PushConst:
            {
                if (ins.b >= module.constants.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL,
                                "constant index out of range", error);
                }
                Value value = Value::from_constant(module, module.constants[ins.b]);
                if (!push_value(execution, frame, std::move(value)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::PushBool:
                if (!push_value(execution, frame, Value::boolean_value(ins.a != 0)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            case Op::LoadLocal:
            {
                if (ins.a >= frame.locals.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "local index out of range",
                                error);
                }
                Value loaded = frame.locals[ins.a];
                if (ins.a < frame.cells.size() && frame.cells[ins.a] != 0)
                {
                    std::uint32_t id = frame.cells[ins.a];
                    GcHeap &heap = vm_heap(context, execution);
                    if (id >= heap.objects.size() || !heap.objects[id].live ||
                        heap.objects[id].fields.empty())
                    {
                        return trap(context, execution, LUCID_ERR_INTERNAL, "missing capture cell",
                                    error);
                    }
                    loaded = heap.objects[id].fields[0];
                }
                if (!push_value(execution, frame, loaded))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::StoreLocal:
            {
                if (ins.a >= frame.locals.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "local index out of range",
                                error);
                }
                Value stored = pop_value(frame);
                if (ins.a < frame.cells.size() && frame.cells[ins.a] != 0)
                {
                    std::uint32_t id = frame.cells[ins.a];
                    GcHeap &heap = vm_heap(context, execution);
                    if (id >= heap.objects.size() || !heap.objects[id].live)
                    {
                        return trap(context, execution, LUCID_ERR_INTERNAL, "missing capture cell",
                                    error);
                    }
                    if (heap.objects[id].fields.empty())
                    {
                        heap.objects[id].fields.push_back(stored);
                    }
                    else
                    {
                        heap.objects[id].fields[0] = stored;
                    }
                }
                frame.locals[ins.a] = stored;
                ++frame.ip;
                break;
            }
            case Op::LoadState:
            {
                if (!context.state || ins.a >= context.state->size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "state index out of range",
                                error);
                }
                if (!push_value(execution, frame, (*context.state)[ins.a]))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::StoreState:
            {
                if (!context.state || ins.a >= context.state->size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "state index out of range",
                                error);
                }
                (*context.state)[ins.a] = pop_value(frame);
                ++frame.ip;
                break;
            }
            case Op::Pop:
                pop_value(frame);
                ++frame.ip;
                break;
            case Op::AddInt:
            case Op::SubInt:
            case Op::MulInt:
            case Op::DivInt:
            case Op::ModInt:
            {
                Value rhs = pop_value(frame);
                Value lhs = pop_value(frame);
                std::int64_t result = 0;
                bool ok = false;
                bool div_zero = false;
                if (ins.op == Op::AddInt)
                {
                    ok = checked_add(lhs.integer, rhs.integer, result);
                }
                else if (ins.op == Op::SubInt)
                {
                    ok = checked_sub(lhs.integer, rhs.integer, result);
                }
                else if (ins.op == Op::MulInt)
                {
                    ok = checked_mul(lhs.integer, rhs.integer, result);
                }
                else if (ins.op == Op::DivInt)
                {
                    div_zero = rhs.integer == 0;
                    ok = !div_zero && floor_div(lhs.integer, rhs.integer, result);
                }
                else
                {
                    div_zero = rhs.integer == 0;
                    ok = !div_zero && floor_mod(lhs.integer, rhs.integer, result);
                }
                if (!ok)
                {
                    if (div_zero)
                    {
                        return trap(context, execution, LUCID_ERR_TRAP_DIV_ZERO,
                                    "division by zero", error);
                    }
                    return trap(context, execution, LUCID_ERR_TRAP_OVERFLOW,
                                "integer arithmetic overflow", error);
                }
                if (!push_value(execution, frame, Value::int_value(result)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::NegInt:
            {
                Value operand = pop_value(frame);
                if (operand.integer == std::numeric_limits<std::int64_t>::min())
                {
                    return trap(context, execution, LUCID_ERR_TRAP_OVERFLOW,
                                "integer negation overflow", error);
                }
                if (!push_value(execution, frame, Value::int_value(-operand.integer)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::AddFloat:
            case Op::SubFloat:
            case Op::MulFloat:
            case Op::DivFloat:
            {
                Value rhs = pop_value(frame);
                Value lhs = pop_value(frame);
                double result = 0.0;
                if (ins.op == Op::AddFloat)
                {
                    result = lhs.floating + rhs.floating;
                }
                else if (ins.op == Op::SubFloat)
                {
                    result = lhs.floating - rhs.floating;
                }
                else if (ins.op == Op::MulFloat)
                {
                    result = lhs.floating * rhs.floating;
                }
                else
                {
                    result = lhs.floating / rhs.floating;
                }
                if (!push_value(execution, frame, Value::float_value(result)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::NegFloat:
            {
                Value operand = pop_value(frame);
                if (!push_value(execution, frame, Value::float_value(-operand.floating)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::AddString:
            {
                Value rhs = pop_value(frame);
                Value lhs = pop_value(frame);
                std::size_t total = 0;
                if (lhs.string.size() > std::numeric_limits<std::size_t>::max() - rhs.string.size())
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "string concatenation exceeds memory limit", error);
                }
                total = lhs.string.size() + rhs.string.size();
                if (!execution.charge_string(total))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                std::string result;
                result.reserve(total);
                result.append(lhs.string);
                result.append(rhs.string);
                if (!push_value(execution, frame, Value::string_value(std::move(result))))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::EqInt:
            case Op::NeInt:
            case Op::LtInt:
            case Op::LeInt:
            case Op::GtInt:
            case Op::GeInt:
            {
                Value rhs = pop_value(frame);
                Value lhs = pop_value(frame);
                bool result = false;
                switch (ins.op)
                {
                case Op::EqInt:
                    result = lhs.integer == rhs.integer;
                    break;
                case Op::NeInt:
                    result = lhs.integer != rhs.integer;
                    break;
                case Op::LtInt:
                    result = lhs.integer < rhs.integer;
                    break;
                case Op::LeInt:
                    result = lhs.integer <= rhs.integer;
                    break;
                case Op::GtInt:
                    result = lhs.integer > rhs.integer;
                    break;
                default:
                    result = lhs.integer >= rhs.integer;
                    break;
                }
                if (!push_value(execution, frame, Value::boolean_value(result)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::EqFloat:
            case Op::NeFloat:
            case Op::LtFloat:
            case Op::LeFloat:
            case Op::GtFloat:
            case Op::GeFloat:
            {
                Value rhs = pop_value(frame);
                Value lhs = pop_value(frame);
                bool result = false;
                switch (ins.op)
                {
                case Op::EqFloat:
                    result = lhs.floating == rhs.floating;
                    break;
                case Op::NeFloat:
                    result = lhs.floating != rhs.floating;
                    break;
                case Op::LtFloat:
                    result = lhs.floating < rhs.floating;
                    break;
                case Op::LeFloat:
                    result = lhs.floating <= rhs.floating;
                    break;
                case Op::GtFloat:
                    result = lhs.floating > rhs.floating;
                    break;
                default:
                    result = lhs.floating >= rhs.floating;
                    break;
                }
                if (!push_value(execution, frame, Value::boolean_value(result)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::EqBool:
            case Op::NeBool:
            {
                Value rhs = pop_value(frame);
                Value lhs = pop_value(frame);
                bool result = ins.op == Op::EqBool ? lhs.boolean == rhs.boolean
                                                    : lhs.boolean != rhs.boolean;
                if (!push_value(execution, frame, Value::boolean_value(result)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::EqString:
            case Op::NeString:
            case Op::LtString:
            case Op::LeString:
            case Op::GtString:
            case Op::GeString:
            {
                Value rhs = pop_value(frame);
                Value lhs = pop_value(frame);
                int cmp = lhs.string.compare(rhs.string);
                bool result = false;
                switch (ins.op)
                {
                case Op::EqString:
                    result = cmp == 0;
                    break;
                case Op::NeString:
                    result = cmp != 0;
                    break;
                case Op::LtString:
                    result = cmp < 0;
                    break;
                case Op::LeString:
                    result = cmp <= 0;
                    break;
                case Op::GtString:
                    result = cmp > 0;
                    break;
                default:
                    result = cmp >= 0;
                    break;
                }
                if (!push_value(execution, frame, Value::boolean_value(result)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::NotBool:
            {
                Value operand = pop_value(frame);
                if (!push_value(execution, frame, Value::boolean_value(!operand.boolean)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::IntToFloat:
            {
                Value operand = pop_value(frame);
                if (!push_value(execution, frame,
                                Value::float_value(static_cast<double>(operand.integer))))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::Jump:
                frame.ip = ins.b;
                break;
            case Op::JumpIfFalse:
            case Op::JumpIfTrue:
            {
                Value condition = pop_value(frame);
                bool take = ins.op == Op::JumpIfFalse ? !condition.boolean : condition.boolean;
                frame.ip = take ? ins.b : frame.ip + 1;
                break;
            }
            case Op::Call:
            {
                if (ins.b >= module.functions.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "call index out of range",
                                error);
                }
                const FunctionSig &sig = module.functions[ins.b].signature;
                std::vector<Value> args(sig.params.size());
                for (std::size_t i = sig.params.size(); i > 0; --i)
                {
                    args[i - 1] = pop_value(frame);
                }
                std::uint32_t call_ip = frame.ip;
                ++frame.ip;
                lucid_status status = add_frame(context, execution, ins.b, args, error);
                if (status != LUCID_OK)
                {
                    // Restore the call site so the trace points at the call.
                    execution.frames.back().ip = call_ip;
                    error.status = status;
                    error.message = status == LUCID_ERR_LIMIT_STACK
                                        ? "maximum call stack depth exceeded"
                                        : "instance memory limit exceeded";
                    fill_trace(context, execution, error);
                    return status;
                }
                break;
            }
            case Op::CallHost:
            {
                if (ins.b >= module.imports.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL,
                                "host call index out of range", error);
                }
                const HostImport &imp = module.imports[ins.b];
                const FunctionSig &sig = imp.signature;
                std::vector<Value> args(sig.params.size());
                for (std::size_t i = sig.params.size(); i > 0; --i)
                {
                    args[i - 1] = pop_value(frame);
                }
                if (!context.callbacks.call_host)
                {
                    return trap(context, execution, LUCID_ERR_HOST,
                                "host function '" + imp.name + "' is not bound", error);
                }
                Value result = Value::default_for(module, sig.ret);
                std::string message;
                lucid_status host_status = context.callbacks.call_host(
                    context.callbacks.context, ins.b, args.data(),
                    static_cast<std::uint32_t>(args.size()), result, message);
                if (host_status != LUCID_OK)
                {
                    if (message.empty())
                    {
                        message = "host function '" + imp.name + "' reported an error";
                    }
                    return trap(context, execution, LUCID_ERR_HOST, message, error);
                }
                if (result.type != sig.ret)
                {
                    return trap(context, execution, LUCID_ERR_HOST,
                                "host function '" + imp.name + "' returned the wrong type",
                                error);
                }
                if (result.type == TypeKind::String &&
                    !execution.charge_string(result.string.size()))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                if (!push_value(execution, frame, std::move(result)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::Return:
            case Op::ReturnNone:
            {
                Value result = ins.op == Op::Return ? pop_value(frame) : Value::none();
                std::uint64_t charged = frame.charged;
                execution.frames.pop_back();
                if (charged <= execution.budget.used)
                {
                    execution.budget.used -= charged;
                }
                if (execution.frames.empty())
                {
                    execution.result = std::move(result);
                    execution.done = true;
                    return LUCID_OK;
                }
                Frame &caller = execution.frames.back();
                if (!push_value(execution, caller, std::move(result)))
                {
                    if (caller.ip > 0)
                    {
                        --caller.ip;
                    }
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                break;
            }
            case Op::Dup:
            {
                if (frame.stack.empty())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "operand stack underflow",
                                error);
                }
                if (!push_copied(execution, frame, frame.stack.back()))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::NewStruct:
            {
                if (ins.b >= module.types.size() ||
                    module.types[ins.b].form != TypeForm::Struct)
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "NewStruct type is invalid",
                                error);
                }
                const ModuleType &desc = module.types[ins.b];
                if (frame.stack.size() < desc.fields.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "operand stack underflow",
                                error);
                }
                std::vector<Value> fields(desc.fields.size());
                for (std::size_t i = desc.fields.size(); i > 0; --i)
                {
                    fields[i - 1] = pop_value(frame);
                }
                std::vector<std::uint64_t> words;
                for (const Value &field : fields)
                {
                    append_field_words(module, words, field);
                }
                Value value;
                value.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                value.word_count = static_cast<std::uint8_t>(std::min<std::size_t>(words.size(), 8));
                for (std::uint8_t i = 0; i < value.word_count; ++i)
                {
                    value.words[i] = words[i];
                }
                if (!push_value(execution, frame, std::move(value)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::GetField:
            {
                if (ins.b >= module.types.size() ||
                    module.types[ins.b].form != TypeForm::Struct ||
                    ins.a >= module.types[ins.b].fields.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "GetField is invalid",
                                error);
                }
                const StructFieldDesc &field = module.types[ins.b].fields[ins.a];
                Value object = pop_value(frame);
                Value extracted;
                if (type_form(module, field.type) == TypeForm::Struct)
                {
                    extracted.type = field.type;
                    extracted.word_count = static_cast<std::uint8_t>(field.word_count);
                    for (std::uint16_t i = 0; i < field.word_count && i < 8; ++i)
                    {
                        std::size_t index = static_cast<std::size_t>(field.word_offset) + i;
                        if (index < object.word_count)
                        {
                            extracted.words[i] = object.words[index];
                        }
                    }
                }
                else
                {
                    std::uint64_t word = 0;
                    if (field.word_offset < object.word_count)
                    {
                        word = object.words[field.word_offset];
                    }
                    extracted = scalar_from_word(module, field.type, word);
                }
                if (!push_value(execution, frame, std::move(extracted)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::MakeEnum:
            {
                Value value;
                value.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                value.tag = ins.a;
                value.word_count = 1;
                value.words[0] = ins.a;
                if (!push_value(execution, frame, std::move(value)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::EqValue:
            case Op::NeValue:
            {
                if (frame.stack.size() < 2)
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "operand stack underflow",
                                error);
                }
                Value right = pop_value(frame);
                Value left = pop_value(frame);
                std::uint64_t visits = 0;
                bool equal = values_equal(module, left, right, visits);
                if (fuel != kUnlimitedFuel)
                {
                    std::uint64_t extra = visits > 0 ? visits - 1 : 0;
                    if (extra > fuel)
                    {
                        return trap(context, execution, LUCID_ERR_LIMIT_FUEL,
                                    "instruction fuel exhausted", error);
                    }
                    fuel -= extra;
                }
                bool result = ins.op == Op::EqValue ? equal : !equal;
                if (!push_value(execution, frame, Value::boolean_value(result)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::MakeVariant:
            case Op::TestVariant:
            case Op::UnpackVariant:
            {
                if (ins.op == Op::MakeVariant)
                {
                    Value value;
                    value.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                    value.tag = ins.a;
                    if (module.types[ins.b].children[ins.a] != kTypeNone)
                        value.items.push_back(pop_value(frame));
                    if (!push_copied(execution, frame, value))
                        return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                    "instance memory limit exceeded", error);
                }
                else
                {
                    Value value = pop_value(frame);
                    if (ins.op == Op::TestVariant)
                    {
                        if (!push_value(execution, frame, Value::boolean_value(value.tag == ins.a)))
                            return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                        "instance memory limit exceeded", error);
                    }
                    else
                    {
                        if (value.tag != ins.a || value.items.size() != 1)
                            return trap(context, execution, LUCID_ERR_INTERNAL,
                                        "payload enum variant does not match", error);
                        if (!push_copied(execution, frame, value.items[0]))
                            return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                        "instance memory limit exceeded", error);
                    }
                }
                ++frame.ip;
                break;
            }
            case Op::MakeSome:
            case Op::MakeOk:
            case Op::MakeErr:
            {
                Value payload = pop_value(frame);
                Value value;
                value.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                value.tag = ins.op == Op::MakeErr ? 0 : 1;
                value.items.push_back(std::move(payload));
                if (!push_copied(execution, frame, value))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::MakeNone:
            {
                Value value;
                value.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                value.tag = 0;
                if (!push_value(execution, frame, std::move(value)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::IsNone:
            {
                Value value = pop_value(frame);
                if (!push_value(execution, frame, Value::boolean_value(value.tag == 0)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::IsOk:
            {
                Value value = pop_value(frame);
                if (!push_value(execution, frame, Value::boolean_value(value.tag != 0)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::UnwrapOpt:
            {
                Value value = pop_value(frame);
                if (value.tag == 0 || value.items.empty())
                {
                    return trap(context, execution, LUCID_ERR_TRAP_OPTIONAL,
                                "unwrapped a None value", error);
                }
                if (!push_copied(execution, frame, value.items[0]))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::UnwrapOk:
            {
                Value value = pop_value(frame);
                if (value.tag == 0 || value.items.empty())
                {
                    return trap(context, execution, LUCID_ERR_TRAP_OPTIONAL, "unwrapped an Err value",
                                error);
                }
                if (!push_copied(execution, frame, value.items[0]))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::ReturnIfErr:
            {
                Value value = pop_value(frame);
                if (value.tag == 0)
                {
                    value.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                    lucid_status status =
                        return_from_frame(context, execution, std::move(value), error);
                    if (status != LUCID_OK)
                    {
                        return status;
                    }
                    break;
                }
                Value payload = value.items.empty() ? Value::none() : std::move(value.items[0]);
                if (!push_copied(execution, frame, payload))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::MakeTuple:
            {
                if (frame.stack.size() < ins.a)
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "operand stack underflow",
                                error);
                }
                Value value;
                value.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                value.items.resize(ins.a);
                for (std::uint16_t i = ins.a; i > 0; --i)
                {
                    value.items[i - 1] = pop_value(frame);
                }
                if (!push_copied(execution, frame, value))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::GetTuple:
            {
                Value value = pop_value(frame);
                if (ins.a >= value.items.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "tuple index out of range",
                                error);
                }
                if (!push_copied(execution, frame, value.items[ins.a]))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::NewArray:
            case Op::ArrayGet:
            case Op::ArraySet:
            case Op::ArrayPush:
            case Op::ArrayLen:
            case Op::NewMap:
            case Op::MapGet:
            case Op::MapSet:
            case Op::MapGetOpt:
            case Op::MapLen:
            case Op::MapKeyAt:
            case Op::MapValueAt:
            {
                auto charge_one = [&](const Value &element) -> bool {
                    std::uint64_t bytes = sizeof(Value) + value_heap_bytes(element);
                    if (!execution.budget.charge(bytes))
                    {
                        return false;
                    }
                    frame.charged += bytes;
                    return true;
                };
                auto spend = [&](std::uint64_t extra) -> lucid_status {
                    if (fuel == kUnlimitedFuel || extra == 0)
                    {
                        return LUCID_OK;
                    }
                    if (extra > fuel)
                    {
                        return LUCID_ERR_LIMIT_FUEL;
                    }
                    fuel -= extra;
                    return LUCID_OK;
                };
                if (ins.op == Op::NewArray)
                {
                    if (frame.stack.size() < ins.a)
                    {
                        return trap(context, execution, LUCID_ERR_INTERNAL, "operand stack underflow",
                                    error);
                    }
                    auto heap = std::make_shared<HeapObject>();
                    heap->elements.resize(ins.a);
                    for (std::uint16_t i = 0; i < ins.a; ++i)
                    {
                        heap->elements[ins.a - 1 - i] = pop_value(frame);
                    }
                    Value created;
                    created.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                    created.heap = heap;
                    std::uint64_t bytes = static_cast<std::uint64_t>(ins.a) * sizeof(Value);
                    for (const Value &element : heap->elements)
                    {
                        bytes += value_heap_bytes(element);
                    }
                    if (bytes != 0 && !execution.budget.charge(bytes))
                    {
                        return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                    "instance memory limit exceeded", error);
                    }
                    frame.charged += bytes;
                    if (!push_value(execution, frame, std::move(created)))
                    {
                        return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                    "instance memory limit exceeded", error);
                    }
                }
                else if (ins.op == Op::NewMap)
                {
                    Value created;
                    created.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                    created.heap = std::make_shared<HeapObject>();
                    if (!push_value(execution, frame, std::move(created)))
                    {
                        return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                    "instance memory limit exceeded", error);
                    }
                }
                else if (ins.op == Op::ArrayLen || ins.op == Op::MapLen)
                {
                    Value collection = pop_value(frame);
                    std::int64_t length = 0;
                    if (ins.op == Op::ArrayLen)
                    {
                        length = collection.heap
                                     ? static_cast<std::int64_t>(collection.heap->elements.size())
                                     : 0;
                    }
                    else
                    {
                        length = collection.heap
                                     ? static_cast<std::int64_t>(collection.heap->entries.size())
                                     : 0;
                    }
                    if (!push_value(execution, frame, Value::int_value(length)))
                    {
                        return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                    "instance memory limit exceeded", error);
                    }
                }
                else if (ins.op == Op::ArrayGet || ins.op == Op::ArraySet || ins.op == Op::ArrayPush)
                {
                    if (ins.op == Op::ArrayPush)
                    {
                        if (frame.stack.size() < 2)
                        {
                            return trap(context, execution, LUCID_ERR_INTERNAL,
                                        "operand stack underflow", error);
                        }
                        const Value &element = frame.stack[frame.stack.size() - 1];
                        if (!charge_one(element))
                        {
                            return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                        "instance memory limit exceeded", error);
                        }
                        Value pushed = pop_value(frame);
                        Value array = pop_value(frame);
                        if (!array.heap)
                        {
                            return trap(context, execution, LUCID_ERR_INTERNAL, "array is missing",
                                        error);
                        }
                        array.heap->elements.push_back(std::move(pushed));
                    }
                    else if (ins.op == Op::ArraySet)
                    {
                        Value element = pop_value(frame);
                        Value index = pop_value(frame);
                        Value array = pop_value(frame);
                        if (index.type != TypeKind::Int || index.integer < 0 || !array.heap ||
                            static_cast<std::uint64_t>(index.integer) >= array.heap->elements.size())
                        {
                            return trap(context, execution, LUCID_ERR_TRAP_INDEX,
                                        "index out of range", error);
                        }
                        if (!charge_one(element))
                        {
                            return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                        "instance memory limit exceeded", error);
                        }
                        array.heap->elements[static_cast<std::size_t>(index.integer)] =
                            std::move(element);
                    }
                    else
                    {
                        Value index = pop_value(frame);
                        Value array = pop_value(frame);
                        if (index.type != TypeKind::Int || index.integer < 0 || !array.heap ||
                            static_cast<std::uint64_t>(index.integer) >= array.heap->elements.size())
                        {
                            return trap(context, execution, LUCID_ERR_TRAP_INDEX,
                                        "index out of range", error);
                        }
                        if (!push_copied(execution, frame,
                                         array.heap->elements[static_cast<std::size_t>(index.integer)]))
                        {
                            return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                        "instance memory limit exceeded", error);
                        }
                    }
                }
                else
                {
                    Value key_or_index;
                    Value collection;
                    if (ins.op == Op::MapSet)
                    {
                        if (frame.stack.size() < 3)
                        {
                            return trap(context, execution, LUCID_ERR_INTERNAL,
                                        "operand stack underflow", error);
                        }
                    }
                    if (ins.op == Op::MapKeyAt || ins.op == Op::MapValueAt)
                    {
                        Value index = pop_value(frame);
                        collection = pop_value(frame);
                        if (index.type != TypeKind::Int || index.integer < 0 || !collection.heap ||
                            static_cast<std::uint64_t>(index.integer) >= collection.heap->entries.size())
                        {
                            return trap(context, execution, LUCID_ERR_TRAP_INDEX,
                                        "index out of range", error);
                        }
                        const auto &entry =
                            collection.heap->entries[static_cast<std::size_t>(index.integer)];
                        const Value &picked = ins.op == Op::MapKeyAt ? entry.first : entry.second;
                        if (!push_copied(execution, frame, picked))
                        {
                            return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                        "instance memory limit exceeded", error);
                        }
                    }
                    else if (ins.op == Op::MapSet)
                    {
                        Value mapped = pop_value(frame);
                        Value key = pop_value(frame);
                        collection = pop_value(frame);
                        if (!collection.heap)
                        {
                            return trap(context, execution, LUCID_ERR_INTERNAL, "map is missing",
                                        error);
                        }
                        std::uint64_t visits = 0;
                        int found = -1;
                        for (std::size_t i = 0; i < collection.heap->entries.size(); ++i)
                        {
                            if (values_equal(*context.module, collection.heap->entries[i].first, key,
                                             visits))
                            {
                                found = static_cast<int>(i);
                                break;
                            }
                        }
                        if (spend(collection.heap->entries.size()) != LUCID_OK)
                        {
                            return trap(context, execution, LUCID_ERR_LIMIT_FUEL,
                                        "instruction fuel exhausted", error);
                        }
                        if (!charge_one(mapped))
                        {
                            return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                        "instance memory limit exceeded", error);
                        }
                        if (found >= 0)
                        {
                            collection.heap->entries[static_cast<std::size_t>(found)].second =
                                std::move(mapped);
                        }
                        else
                        {
                            collection.heap->entries.emplace_back(std::move(key), std::move(mapped));
                        }
                    }
                    else
                    {
                        Value key = pop_value(frame);
                        collection = pop_value(frame);
                        if (!collection.heap)
                        {
                            return trap(context, execution, LUCID_ERR_INTERNAL, "map is missing",
                                        error);
                        }
                        std::uint64_t visits = 0;
                        int found = -1;
                        for (std::size_t i = 0; i < collection.heap->entries.size(); ++i)
                        {
                            if (values_equal(*context.module, collection.heap->entries[i].first, key,
                                             visits))
                            {
                                found = static_cast<int>(i);
                                break;
                            }
                        }
                        if (spend(collection.heap->entries.size()) != LUCID_OK)
                        {
                            return trap(context, execution, LUCID_ERR_LIMIT_FUEL,
                                        "instruction fuel exhausted", error);
                        }
                        if (ins.op == Op::MapGet)
                        {
                            if (found < 0)
                            {
                                return trap(context, execution, LUCID_ERR_TRAP_MISSING_KEY,
                                            "missing map key", error);
                            }
                            if (!push_copied(execution, frame,
                                             collection.heap->entries[static_cast<std::size_t>(found)]
                                                 .second))
                            {
                                return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                            "instance memory limit exceeded", error);
                            }
                        }
                        else
                        {
                            Value optional;
                            optional.type = TypeId{static_cast<std::uint16_t>(ins.a)};
                            if (found < 0)
                            {
                                optional.tag = 0;
                            }
                            else
                            {
                                optional.tag = 1;
                                optional.items.push_back(
                                    collection.heap->entries[static_cast<std::size_t>(found)].second);
                            }
                            if (!push_copied(execution, frame, optional))
                            {
                                return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                            "instance memory limit exceeded", error);
                            }
                        }
                    }
                }
                ++frame.ip;
                break;
            }
            case Op::NewObject:
            {
                if (!context.module || ins.b >= context.module->types.size() ||
                    context.module->types[ins.b].form != TypeForm::Class)
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "invalid class type", error);
                }
                const ModuleType &desc = context.module->types[ins.b];
                std::uint64_t bytes = class_object_bytes(desc.fields.size());
                auto commit = [&]() -> bool {
                    if (!execution.budget.charge(bytes))
                    {
                        return false;
                    }
                    GcHeap &heap = vm_heap(context, execution);
                    if (heap.objects.empty())
                    {
                        heap.objects.emplace_back();
                    }
                    std::uint32_t id = 0;
                    if (!heap.free_ids.empty())
                    {
                        id = heap.free_ids.back();
                        heap.free_ids.pop_back();
                    }
                    else
                    {
                        heap.objects.emplace_back();
                        id = static_cast<std::uint32_t>(heap.objects.size() - 1);
                    }
                    GcObject &object = heap.objects[id];
                    object = GcObject{};
                    object.live = true;
                    object.type = TypeId{static_cast<std::uint16_t>(ins.b)};
                    object.bytes = bytes;
                    object.fields.reserve(desc.fields.size());
                    for (const StructFieldDesc &field : desc.fields)
                    {
                        if (field.word_offset >= context.module->constants.size())
                        {
                            return false;
                        }
                        object.fields.push_back(Value::from_constant(
                            *context.module, context.module->constants[field.word_offset]));
                    }
                    heap.used += bytes;
                    Value created;
                    created.type = object.type;
                    created.integer = id;
                    if (!push_value(execution, frame, std::move(created)))
                    {
                        return false;
                    }
                    return true;
                };
                if (!commit())
                {
                    collect_objects(context, execution);
                    if (!commit())
                    {
                        return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                    "instance memory limit exceeded", error);
                    }
                }
                ++frame.ip;
                break;
            }
            case Op::GetObjectField:
            {
                Value object = pop_value(frame);
                if (object.integer <= 0 ||
                    static_cast<std::uint32_t>(object.integer) >= vm_heap(context, execution).objects.size() ||
                    !vm_heap(context, execution).objects[static_cast<std::uint32_t>(object.integer)].live ||
                    ins.a >=
                        vm_heap(context, execution).objects[static_cast<std::uint32_t>(object.integer)].fields.size())
                {
                    return trap(context, execution, LUCID_ERR_TRAP_INDEX, "null instance", error);
                }
                const Value &field =
                    vm_heap(context, execution).objects[static_cast<std::uint32_t>(object.integer)].fields[ins.a];
                if (!push_copied(execution, frame, field))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::SetObjectField:
            {
                Value value = pop_value(frame);
                Value object = pop_value(frame);
                if (object.integer <= 0 ||
                    static_cast<std::uint32_t>(object.integer) >= vm_heap(context, execution).objects.size() ||
                    !vm_heap(context, execution).objects[static_cast<std::uint32_t>(object.integer)].live ||
                    ins.a >=
                        vm_heap(context, execution).objects[static_cast<std::uint32_t>(object.integer)].fields.size())
                {
                    return trap(context, execution, LUCID_ERR_TRAP_INDEX, "null instance", error);
                }
                vm_heap(context, execution).objects[static_cast<std::uint32_t>(object.integer)].fields[ins.a] =
                    std::move(value);
                ++frame.ip;
                break;
            }
            case Op::CallMethod:
            {
                if (!context.module || ins.a >= context.module->types.size() ||
                    context.module->types[ins.a].form != TypeForm::Class ||
                    ins.b >= context.module->types[ins.a].methods.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "invalid method call", error);
                }
                std::uint16_t method_index = context.module->types[ins.a].methods[ins.b];
                if (method_index >= context.module->functions.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "invalid method call", error);
                }
                const FunctionSig &sig = context.module->functions[method_index].signature;
                if (sig.params.empty() || frame.stack.size() < sig.params.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "operand stack underflow",
                                error);
                }
                std::vector<Value> args(sig.params.size());
                for (std::size_t i = sig.params.size(); i > 0; --i)
                {
                    args[i - 1] = pop_value(frame);
                }
                const Value &self = args[0];
                if (!is_class_type(*context.module, self.type) || self.integer <= 0 ||
                    static_cast<std::uint32_t>(self.integer) >= vm_heap(context, execution).objects.size() ||
                    !vm_heap(context, execution).objects[static_cast<std::uint32_t>(self.integer)].live)
                {
                    return trap(context, execution, LUCID_ERR_TRAP_INDEX, "null instance", error);
                }
                const ModuleType &dynamic =
                    context.module->types[vm_heap(context, execution).objects[static_cast<std::uint32_t>(self.integer)]
                                             .type.value];
                if (ins.b >= dynamic.methods.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "invalid method call", error);
                }
                std::uint32_t target = dynamic.methods[ins.b];
                std::uint32_t call_ip = frame.ip;
                ++frame.ip;
                lucid_status status = add_frame(context, execution, target, args, error);
                if (status != LUCID_OK)
                {
                    execution.frames.back().ip = call_ip;
                    error.status = status;
                    error.message = status == LUCID_ERR_LIMIT_STACK
                                        ? "maximum call stack depth exceeded"
                                        : "instance memory limit exceeded";
                    fill_trace(context, execution, error);
                    return status;
                }
                break;
            }
            case Op::RenewCell:
            {
                if (ins.a >= frame.locals.size() || ins.a >= frame.cells.size() ||
                    frame.cells[ins.a] == 0)
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "RenewCell target is not a cell",
                                error);
                }
                Value initial = Value::default_for(module, module.functions[frame.function].locals[ins.a]);
                std::uint32_t id = 0;
                if (!alloc_cell(context, execution, initial, id))
                {
                    collect_objects(context, execution);
                    if (!alloc_cell(context, execution, initial, id))
                    {
                        return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                    "instance memory limit exceeded", error);
                    }
                }
                frame.cells[ins.a] = id;
                ++frame.ip;
                break;
            }
            case Op::NewClosure:
            {
                if (ins.a >= module.types.size() || module.types[ins.a].form != TypeForm::Function ||
                    ins.b >= module.functions.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "invalid closure", error);
                }
                const Function &target = module.functions[ins.b];
                auto commit = [&]() -> bool {
                    GcObject proto;
                    proto.kind = GcKind::Closure;
                    proto.type = TypeId{ins.a};
                    proto.function = ins.b;
                    proto.bytes = closure_object_bytes(target.capture_from.size());
                    proto.cells.reserve(target.capture_from.size());
                    for (std::uint16_t slot : target.capture_from)
                    {
                        if (slot >= frame.cells.size() || frame.cells[slot] == 0)
                        {
                            return false;
                        }
                        proto.cells.push_back(frame.cells[slot]);
                    }
                    std::uint32_t id = 0;
                    if (!alloc_gc(execution, vm_heap(context, execution), std::move(proto), id))
                    {
                        return false;
                    }
                    Value created;
                    created.type = TypeId{ins.a};
                    created.integer = id;
                    return push_value(execution, frame, std::move(created));
                };
                if (!commit())
                {
                    collect_objects(context, execution);
                    if (!commit())
                    {
                        return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                    "instance memory limit exceeded", error);
                    }
                }
                ++frame.ip;
                break;
            }
            case Op::CallValue:
            {
                if (ins.b >= module.types.size() ||
                    module.types[ins.b].form != TypeForm::Function ||
                    module.types[ins.b].children.empty())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL, "invalid function value",
                                error);
                }
                const ModuleType &fn_type = module.types[ins.b];
                const std::size_t arity = fn_type.children.size() - 1;
                std::vector<Value> args(arity);
                for (std::size_t i = arity; i > 0; --i)
                {
                    args[i - 1] = pop_value(frame);
                }
                Value callee = pop_value(frame);
                if (callee.integer <= 0)
                {
                    return trap(context, execution, LUCID_ERR_TRAP_INDEX, "null function", error);
                }
                auto id = static_cast<std::uint32_t>(callee.integer);
                GcHeap &heap = vm_heap(context, execution);
                if (id >= heap.objects.size() || !heap.objects[id].live ||
                    heap.objects[id].kind != GcKind::Closure)
                {
                    return trap(context, execution, LUCID_ERR_TRAP_INDEX, "null function", error);
                }
                const std::uint32_t target = heap.objects[id].function;
                std::vector<std::uint32_t> captured = heap.objects[id].cells;
                std::uint32_t call_ip = frame.ip;
                ++frame.ip;
                lucid_status status =
                    add_frame(context, execution, target, args, error, &captured);
                if (status != LUCID_OK)
                {
                    execution.frames.back().ip = call_ip;
                    error.status = status;
                    error.message = status == LUCID_ERR_LIMIT_STACK
                                        ? "maximum call stack depth exceeded"
                                        : "instance memory limit exceeded";
                    fill_trace(context, execution, error);
                    return status;
                }
                break;
            }
            case Op::Assert:
            {
                Value condition = pop_value(frame);
                if (condition.type != TypeKind::Bool || !condition.boolean)
                {
                    std::string message = "assertion failed";
                    if (ins.b != 0 && context.module && ins.b < context.module->constants.size() &&
                        context.module->constants[ins.b].type == TypeKind::String)
                    {
                        message = context.module->constants[ins.b].string;
                    }
                    return trap(context, execution, LUCID_ERR_TRAP_ASSERT, message, error);
                }
                ++frame.ip;
                break;
            }
            case Op::StringLen:
            {
                Value text = pop_value(frame);
                std::int64_t count = 0;
                std::size_t i = 0;
                while (i < text.string.size())
                {
                    unsigned char lead = static_cast<unsigned char>(text.string[i]);
                    std::size_t width = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
                    if (i + width > text.string.size())
                    {
                        break;
                    }
                    i += width;
                    ++count;
                }
                if (!push_value(execution, frame, Value::int_value(count)))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            case Op::StringGet:
            {
                Value index = pop_value(frame);
                Value text = pop_value(frame);
                if (index.type != TypeKind::Int || index.integer < 0)
                {
                    return trap(context, execution, LUCID_ERR_TRAP_INDEX, "index out of range",
                                error);
                }
                std::int64_t seen = 0;
                std::size_t i = 0;
                bool found = false;
                std::string piece;
                while (i < text.string.size())
                {
                    unsigned char lead = static_cast<unsigned char>(text.string[i]);
                    std::size_t width = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
                    if (i + width > text.string.size())
                    {
                        break;
                    }
                    if (seen == index.integer)
                    {
                        piece = text.string.substr(i, width);
                        found = true;
                        break;
                    }
                    i += width;
                    ++seen;
                }
                if (!found)
                {
                    return trap(context, execution, LUCID_ERR_TRAP_INDEX, "index out of range",
                                error);
                }
                if (!execution.charge_string(piece.size()))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                if (!push_value(execution, frame, Value::string_value(std::move(piece))))
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_MEMORY,
                                "instance memory limit exceeded", error);
                }
                ++frame.ip;
                break;
            }
            default:
                return trap(context, execution, LUCID_ERR_INTERNAL, "unknown bytecode opcode",
                            error);
            }
        }
        return LUCID_OK;
    }

} // namespace lucid
