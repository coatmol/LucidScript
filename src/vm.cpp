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

        lucid_status add_frame(const VmContext &context, VmExecution &execution,
                               std::uint32_t function_index, const std::vector<Value> &args,
                               VmError &error)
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
                    frame.locals.push_back(Value::default_for(fn.locals[i]));
                }
            }
            frame.stack.reserve(8);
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

    Value Value::default_for(TypeKind type)
    {
        switch (type)
        {
        case TypeKind::Bool:
            return boolean_value(false);
        case TypeKind::Int:
            return int_value(0);
        case TypeKind::Float:
            return float_value(0.0);
        case TypeKind::String:
            return string_value("");
        default:
            return none();
        }
    }

    Value Value::from_constant(const ConstantValue &constant)
    {
        switch (constant.type)
        {
        case TypeKind::Bool:
            return boolean_value(constant.boolean);
        case TypeKind::Int:
            return int_value(constant.integer);
        case TypeKind::Float:
            return float_value(constant.floating);
        case TypeKind::String:
            return string_value(constant.string);
        default:
            return none();
        }
    }

    lucid_status vm_start(const VmContext &context, std::uint32_t function_index,
                          const std::vector<Value> &args, VmExecution &execution, VmError &error)
    {
        error.clear();
        execution.frames.clear();
        execution.done = false;
        execution.budget.limit = context.memory_limit;
        execution.budget.used = context.base_memory;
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

        while (!execution.done)
        {
            if (fuel != kUnlimitedFuel)
            {
                if (fuel == 0)
                {
                    return trap(context, execution, LUCID_ERR_LIMIT_FUEL,
                                "instruction fuel exhausted", error);
                }
                --fuel;
            }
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
            const Instruction ins = module.code[frame.ip];

            switch (ins.op)
            {
            case Op::Nop:
                ++frame.ip;
                break;
            case Op::PushConst:
            {
                if (ins.b >= module.constants.size())
                {
                    return trap(context, execution, LUCID_ERR_INTERNAL,
                                "constant index out of range", error);
                }
                Value value = Value::from_constant(module.constants[ins.b]);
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
                if (!push_value(execution, frame, frame.locals[ins.a]))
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
                frame.locals[ins.a] = pop_value(frame);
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
                Value result = Value::default_for(sig.ret);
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
                if (result.type == TypeKind::String && !execution.charge_string(result.string.size()))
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
            default:
                return trap(context, execution, LUCID_ERR_INTERNAL, "unknown bytecode opcode",
                            error);
            }
        }
        return LUCID_OK;
    }

} // namespace lucid
