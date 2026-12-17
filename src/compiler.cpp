#include "compiler.hpp"

#include "ast.hpp"
#include "hash.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace lucid
{
    namespace
    {
        struct LocalSlot
        {
            std::uint32_t slot = 0;
            TypeKind type = TypeKind::None;
        };

        struct FunctionInfo
        {
            std::uint32_t index = 0;
            FunctionSig sig;
        };

        struct ImportInfo
        {
            std::uint32_t index = 0;
            FunctionSig sig;
        };

        struct StateInfo
        {
            std::uint32_t index = 0;
            TypeKind type = TypeKind::None;
            bool is_const = false;
        };

        struct Compiler
        {
            Module &module;
            Diagnostic &diag;
            std::vector<Diagnostic> &warnings;
            bool naming_warnings = true;
            bool failed = false;

            std::unordered_map<std::string, FunctionInfo> functions;
            std::unordered_map<std::string, ImportInfo> imports;
            std::unordered_map<std::string, StateInfo> states;
            std::unordered_map<std::string, LocalSlot> locals;
            std::unordered_map<std::string, std::uint32_t> constant_map;

            struct LoopContext
            {
                std::uint32_t continue_target = 0;
                std::vector<std::uint32_t> break_patches;
            };
            std::vector<LoopContext> loops;

            Function *current = nullptr;
            TypeKind current_return = TypeKind::None;
            std::uint32_t current_offset = 0;

            Compiler(Module &out_module, Diagnostic &out_diag,
                     std::vector<Diagnostic> &out_warnings)
                : module(out_module), diag(out_diag), warnings(out_warnings)
            {
            }

            bool error(std::uint32_t line, std::uint32_t column, const std::string &message,
                       std::uint32_t start = 0, std::uint32_t end = 0)
            {
                if (!failed)
                {
                    failed = true;
                    diag.valid = true;
                    diag.message = message;
                    diag.line = line;
                    diag.column = column;
                    diag.start = start;
                    diag.end = end;
                }
                return false;
            }

            void warn(std::uint32_t line, std::uint32_t column, const std::string &message,
                      std::uint32_t start = 0, std::uint32_t end = 0)
            {
                if (!naming_warnings)
                {
                    return;
                }
                Diagnostic warning;
                warning.valid = true;
                warning.message = message;
                warning.line = line;
                warning.column = column;
                warning.start = start;
                warning.end = end;
                warnings.push_back(std::move(warning));
            }

            static bool is_pascal_case(const std::string &name)
            {
                if (name.empty() || name[0] < 'A' || name[0] > 'Z')
                {
                    return false;
                }
                for (char c : name)
                {
                    if (c == '_' || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                      (c >= '0' && c <= '9')))
                    {
                        return false;
                    }
                }
                return true;
            }

            static bool is_camel_case(const std::string &name)
            {
                if (name.empty() || name[0] < 'a' || name[0] > 'z')
                {
                    return false;
                }
                for (char c : name)
                {
                    if (c == '_' || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                      (c >= '0' && c <= '9')))
                    {
                        return false;
                    }
                }
                return true;
            }

            static bool is_screaming_snake_case(const std::string &name)
            {
                if (name.empty())
                {
                    return false;
                }
                bool has_letter = false;
                for (char c : name)
                {
                    if (c >= 'A' && c <= 'Z')
                    {
                        has_letter = true;
                        continue;
                    }
                    if ((c >= '0' && c <= '9') || c == '_')
                    {
                        continue;
                    }
                    return false;
                }
                return has_letter;
            }

            void warn_identifier(const Stmt &stmt, const std::string &name,
                                 const std::string &expected)
            {
                warn(stmt.line, stmt.column,
                     "naming convention: " + expected + " expected for '" + name + "'",
                     stmt.start, stmt.end);
            }

            bool error_expr(const Expr &expr, const std::string &message)
            {
                return error(expr.line, expr.column, message, expr.start, expr.end);
            }

            bool error_stmt(const Stmt &stmt, const std::string &message)
            {
                return error(stmt.line, stmt.column, message, stmt.start, stmt.end);
            }

            bool parse_type_name(const std::string &name, TypeKind &out, std::uint32_t line,
                                 std::uint32_t column)
            {
                if (!lucid::parse_type_name(name, out))
                {
                    if (name.rfind("Array<", 0) == 0 || name.rfind("Map<", 0) == 0)
                    {
                        return error(line, column, "collection types arrive in milestone 2b");
                    }
                    if (!name.empty() && name.back() == '?')
                    {
                        return error(line, column,
                                     "optional types arrive in milestone 2a");
                    }
                    if (name.rfind("Result<", 0) == 0)
                    {
                        return error(line, column, "Result types arrive in milestone 2a");
                    }
                    if (!name.empty() && name.front() == '(')
                    {
                        return error(line, column, "tuple types arrive in milestone 2a");
                    }
                    return error(line, column, "unknown type '" + name + "'");
                }
                return true;
            }

            bool parse_signature(const Stmt &stmt, FunctionSig &sig)
            {
                sig.params.clear();
                std::unordered_set<std::string> seen;
                for (const Param &param : stmt.params)
                {
                    if (!seen.insert(param.name).second)
                    {
                        return error(param.line, param.column,
                                     "duplicate parameter '" + param.name + "'");
                    }
                    TypeKind type = TypeKind::None;
                    if (!parse_type_name(param.type_name, type, param.line, param.column))
                    {
                        return false;
                    }
                    sig.params.push_back(type);
                }
                if (!stmt.has_type)
                {
                    return error_stmt(stmt, "function requires a return type");
                }
                if (!parse_type_name(stmt.type_name, sig.ret, stmt.line, stmt.column))
                {
                    return false;
                }
                return true;
            }

            bool is_int_literal(const Expr &expr) const
            {
                switch (expr.kind)
                {
                case ExprKind::IntLiteral:
                    return true;
                case ExprKind::Group:
                    return !expr.children.empty() && is_int_literal(*expr.children[0]);
                case ExprKind::Unary:
                    return expr.text == "-" && !expr.children.empty() &&
                           is_int_literal(*expr.children[0]);
                default:
                    return false;
                }
            }

            bool int_literal_value(const Expr &expr, std::int64_t &out) const
            {
                switch (expr.kind)
                {
                case ExprKind::IntLiteral:
                    out = expr.int_value;
                    return true;
                case ExprKind::Group:
                    return !expr.children.empty() && int_literal_value(*expr.children[0], out);
                case ExprKind::Unary:
                    if (expr.text == "-" && !expr.children.empty())
                    {
                        std::int64_t value = 0;
                        if (!int_literal_value(*expr.children[0], value))
                        {
                            return false;
                        }
                        if (value == std::numeric_limits<std::int64_t>::min())
                        {
                            return false;
                        }
                        out = -value;
                        return true;
                    }
                    return false;
                default:
                    return false;
                }
            }

            bool exact_int_to_float(std::int64_t value, double &out) const
            {
                double converted = static_cast<double>(value);
                // 2^63 is exactly representable; values outside this range do
                // not have an exact int64 round trip.
                if (converted >= 9223372036854775808.0 || converted < -9223372036854775808.0)
                {
                    return false;
                }
                if (static_cast<std::int64_t>(converted) != value)
                {
                    return false;
                }
                out = converted;
                return true;
            }

            std::uint32_t add_constant(const ConstantValue &value)
            {
                std::string key;
                key.push_back(static_cast<char>(value.type));
                switch (value.type)
                {
                case TypeKind::Int:
                {
                    char bytes[8];
                    std::memcpy(bytes, &value.integer, 8);
                    key.append(bytes, 8);
                    break;
                }
                case TypeKind::Float:
                {
                    char bytes[8];
                    std::memcpy(bytes, &value.floating, 8);
                    key.append(bytes, 8);
                    break;
                }
                case TypeKind::Bool:
                    key.push_back(value.boolean ? '\x01' : '\x00');
                    break;
                case TypeKind::String:
                {
                    std::uint64_t size = value.string.size();
                    char bytes[8];
                    std::memcpy(bytes, &size, 8);
                    key.append(bytes, 8);
                    key.append(value.string);
                    break;
                }
                case TypeKind::None:
                    break;
                }
                auto it = constant_map.find(key);
                if (it != constant_map.end())
                {
                    return it->second;
                }
                std::uint32_t index = static_cast<std::uint32_t>(module.constants.size());
                module.constants.push_back(value);
                constant_map.emplace(std::move(key), index);
                return index;
            }

            std::uint32_t emit(Op op, std::uint8_t flags, std::uint16_t a, std::uint32_t b,
                               std::uint32_t line, std::uint32_t column)
            {
                Instruction inst;
                inst.op = op;
                inst.flags = flags;
                inst.a = a;
                inst.b = b;
                module.code.push_back(inst);
                current->lines.push_back(LineInfo{line, column});
                return static_cast<std::uint32_t>(module.code.size() - 1);
            }

            void patch(std::uint32_t at, std::uint32_t target)
            {
                module.code[at].b = target;
            }

            TypeKind lookup_name_type(const Expr &expr, std::uint32_t &local_slot,
                                      std::uint32_t &state_index, bool &is_local)
            {
                auto lit = locals.find(expr.text);
                if (lit != locals.end())
                {
                    local_slot = lit->second.slot;
                    is_local = true;
                    return lit->second.type;
                }
                auto sit = states.find(expr.text);
                if (sit != states.end())
                {
                    state_index = sit->second.index;
                    is_local = false;
                    return sit->second.type;
                }
                error_expr(expr, "unknown name '" + expr.text + "'");
                return TypeKind::None;
            }

            bool check_assignable(TypeKind actual, TypeKind expected, const Expr &expr)
            {
                if (actual == expected)
                {
                    return true;
                }
                if (expected == TypeKind::Float && actual == TypeKind::Int && is_int_literal(expr))
                {
                    return true;
                }
                return error_expr(expr, std::string("expected ") + type_name(expected) +
                                            " but expression has type " + type_name(actual));
            }

            bool is_float_operand(const Expr &expr)
            {
                TypeKind type = infer_expr(expr);
                if (failed)
                {
                    return false;
                }
                if (type == TypeKind::Float)
                {
                    return true;
                }
                if (type == TypeKind::Int && is_int_literal(expr))
                {
                    return true;
                }
                return false;
            }

            TypeKind infer_expr(const Expr &expr)
            {
                switch (expr.kind)
                {
                case ExprKind::IntLiteral:
                    return TypeKind::Int;
                case ExprKind::FloatLiteral:
                    return TypeKind::Float;
                case ExprKind::BoolLiteral:
                    return TypeKind::Bool;
                case ExprKind::NoneLiteral:
                    return TypeKind::None;
                case ExprKind::StringLiteral:
                    return TypeKind::String;
                case ExprKind::TupleLiteral:
                    error_expr(expr, "tuple values arrive in milestone 2a");
                    return TypeKind::None;
                case ExprKind::ArrayLiteral:
                    error_expr(expr, "array literals arrive in milestone 2b");
                    return TypeKind::None;
                case ExprKind::Member:
                    error_expr(expr, "member access is not available for this type yet");
                    return TypeKind::None;
                case ExprKind::Index:
                    error_expr(expr, "indexing arrives in milestone 2b");
                    return TypeKind::None;
                case ExprKind::PostfixUnary:
                    if (expr.text == "!")
                    {
                        error_expr(expr, "postfix '!' requires an optional or Result value (milestone 2a)");
                    }
                    else
                    {
                        error_expr(expr, "postfix '?' requires a Result value (milestone 2a)");
                    }
                    return TypeKind::None;
                case ExprKind::Group:
                    if (expr.children.size() != 1)
                    {
                        error_expr(expr, "invalid grouped expression");
                        return TypeKind::None;
                    }
                    return infer_expr(*expr.children[0]);
                case ExprKind::Name:
                {
                    std::uint32_t i = 0;
                    bool local = false;
                    return lookup_name_type(expr, i, i, local);
                }
                case ExprKind::Unary:
                {
                    if (expr.children.size() != 1)
                    {
                        error_expr(expr, "invalid unary expression");
                        return TypeKind::None;
                    }
                    TypeKind operand = infer_expr(*expr.children[0]);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    if (expr.text == "-")
                    {
                        if (!is_numeric(operand))
                        {
                            error_expr(expr, "unary '-' requires Int or Float");
                            return TypeKind::None;
                        }
                        return operand;
                    }
                    if (expr.text == "not")
                    {
                        if (operand != TypeKind::Bool)
                        {
                            error_expr(expr, "'not' requires Bool");
                            return TypeKind::None;
                        }
                        return TypeKind::Bool;
                    }
                    if (expr.text == "#")
                    {
                        error_expr(expr, "the '#' length operator arrives in milestone 2b");
                        return TypeKind::None;
                    }
                    error_expr(expr, "unknown unary operator");
                    return TypeKind::None;
                }
                case ExprKind::Binary:
                {
                    if (expr.children.size() != 2)
                    {
                        error_expr(expr, "invalid binary expression");
                        return TypeKind::None;
                    }
                    Expr &left = *expr.children[0];
                    Expr &right = *expr.children[1];
                    const std::string &op = expr.text;
                    if (op == "??")
                    {
                        error_expr(expr, "the '??' operator requires an optional value (milestone 2a)");
                        return TypeKind::None;
                    }
                    if (op == "is None" || op == "is not None")
                    {
                        error_expr(expr, "'is None' narrowing arrives in milestone 2a");
                        return TypeKind::None;
                    }
                    if (op == "and" || op == "or")
                    {
                        TypeKind lt = infer_expr(left);
                        TypeKind rt = infer_expr(right);
                        if (failed)
                        {
                            return TypeKind::None;
                        }
                        if (lt != TypeKind::Bool || rt != TypeKind::Bool)
                        {
                            error_expr(expr, "'" + op + "' requires Bool operands");
                            return TypeKind::None;
                        }
                        return TypeKind::Bool;
                    }
                    TypeKind lt = infer_expr(left);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    TypeKind rt = infer_expr(right);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" ||
                        op == ">=")
                    {
                        bool ordering = op != "==" && op != "!=";
                        TypeKind operand = TypeKind::None;
                        if (lt == rt && (lt == TypeKind::Int || lt == TypeKind::Float ||
                                         lt == TypeKind::Bool || lt == TypeKind::String))
                        {
                            operand = lt;
                        }
                        else if (lt == TypeKind::Int && rt == TypeKind::Float &&
                                 is_int_literal(left))
                        {
                            operand = TypeKind::Float;
                        }
                        else if (rt == TypeKind::Int && lt == TypeKind::Float &&
                                 is_int_literal(right))
                        {
                            operand = TypeKind::Float;
                        }
                        else
                        {
                            error_expr(expr, "comparison operands have incompatible types " +
                                                 std::string(type_name(lt)) + " and " +
                                                 type_name(rt));
                            return TypeKind::None;
                        }
                        if (ordering && operand == TypeKind::Bool)
                        {
                            error_expr(expr, "Bool values only support == and !=");
                            return TypeKind::None;
                        }
                        return TypeKind::Bool;
                    }
                    if (op == "+")
                    {
                        if (lt == TypeKind::String && rt == TypeKind::String)
                        {
                            return TypeKind::String;
                        }
                        if (lt == TypeKind::Int && rt == TypeKind::Int)
                        {
                            return TypeKind::Int;
                        }
                        if (lt == TypeKind::Float && rt == TypeKind::Float)
                        {
                            return TypeKind::Float;
                        }
                        if ((lt == TypeKind::Int && is_int_literal(left) && rt == TypeKind::Float) ||
                            (rt == TypeKind::Int && is_int_literal(right) && lt == TypeKind::Float))
                        {
                            return TypeKind::Float;
                        }
                        error_expr(expr, "operator '+' requires two Ints, two Floats, or two Strings");
                        return TypeKind::None;
                    }
                    if (op == "-" || op == "*")
                    {
                        if (lt == TypeKind::Int && rt == TypeKind::Int)
                        {
                            return TypeKind::Int;
                        }
                        if (lt == TypeKind::Float && rt == TypeKind::Float)
                        {
                            return TypeKind::Float;
                        }
                        if ((lt == TypeKind::Int && is_int_literal(left) && rt == TypeKind::Float) ||
                            (rt == TypeKind::Int && is_int_literal(right) && lt == TypeKind::Float))
                        {
                            return TypeKind::Float;
                        }
                        error_expr(expr, "operator '" + op + "' requires numeric operands of the same type");
                        return TypeKind::None;
                    }
                    if (op == "/")
                    {
                        if (!is_float_operand(left) || !is_float_operand(right))
                        {
                            error_expr(expr, "'/' requires Float operands; use '//' for integer division");
                            return TypeKind::None;
                        }
                        return TypeKind::Float;
                    }
                    if (op == "//" || op == "%")
                    {
                        if (lt != TypeKind::Int || rt != TypeKind::Int)
                        {
                            error_expr(expr, "operator '" + op + "' requires Int operands");
                            return TypeKind::None;
                        }
                        return TypeKind::Int;
                    }
                    error_expr(expr, "unknown binary operator '" + op + "'");
                    return TypeKind::None;
                }
                case ExprKind::Call:
                {
                    auto fit = functions.find(expr.text);
                    if (fit == functions.end())
                    {
                        auto iit = imports.find(expr.text);
                        if (iit == imports.end())
                        {
                            error_expr(expr, "unknown function '" + expr.text + "'");
                            return TypeKind::None;
                        }
                        if (expr.children.size() != iit->second.sig.params.size())
                        {
                            error_expr(expr, "function '" + expr.text + "' expects " +
                                                 std::to_string(iit->second.sig.params.size()) +
                                                 " arguments");
                            return TypeKind::None;
                        }
                        for (std::size_t i = 0; i < expr.children.size(); ++i)
                        {
                            TypeKind actual = infer_expr(*expr.children[i]);
                            if (failed)
                            {
                                return TypeKind::None;
                            }
                            if (!check_assignable(actual, iit->second.sig.params[i],
                                                  *expr.children[i]))
                            {
                                return TypeKind::None;
                            }
                        }
                        return iit->second.sig.ret;
                    }
                    if (expr.children.size() != fit->second.sig.params.size())
                    {
                        error_expr(expr, "function '" + expr.text + "' expects " +
                                             std::to_string(fit->second.sig.params.size()) +
                                             " arguments");
                        return TypeKind::None;
                    }
                    for (std::size_t i = 0; i < expr.children.size(); ++i)
                    {
                        TypeKind actual = infer_expr(*expr.children[i]);
                        if (failed)
                        {
                            return TypeKind::None;
                        }
                        if (!check_assignable(actual, fit->second.sig.params[i], *expr.children[i]))
                        {
                            return TypeKind::None;
                        }
                    }
                    return fit->second.sig.ret;
                }
                }
                error_expr(expr, "invalid expression");
                return TypeKind::None;
            }

            void compile_expr(Expr &expr, bool has_expected, TypeKind expected)
            {
                if (failed)
                {
                    return;
                }
                TypeKind actual = infer_expr(expr);
                if (failed)
                {
                    return;
                }
                if (has_expected && actual != expected)
                {
                    if (expected == TypeKind::Float && actual == TypeKind::Int &&
                        is_int_literal(expr))
                    {
                        std::int64_t value = 0;
                        if (!int_literal_value(expr, value))
                        {
                            error_expr(expr, "integer literal is out of range");
                            return;
                        }
                        double converted = 0.0;
                        if (!exact_int_to_float(value, converted))
                        {
                            error_expr(expr, "integer literal is not exactly representable as Float");
                            return;
                        }
                        std::uint32_t index = add_constant(ConstantValue::float_value(converted));
                        emit(Op::PushConst, 0, 0, index, expr.line, expr.column);
                        return;
                    }
                    error_expr(expr, std::string("expected ") + type_name(expected) +
                                         " but expression has type " + type_name(actual));
                    return;
                }

                switch (expr.kind)
                {
                case ExprKind::IntLiteral:
                {
                    std::uint32_t index =
                        add_constant(ConstantValue::int_value(expr.int_value));
                    emit(Op::PushConst, 0, 0, index, expr.line, expr.column);
                    return;
                }
                case ExprKind::FloatLiteral:
                {
                    std::uint32_t index =
                        add_constant(ConstantValue::float_value(expr.float_value));
                    emit(Op::PushConst, 0, 0, index, expr.line, expr.column);
                    return;
                }
                case ExprKind::BoolLiteral:
                    emit(Op::PushBool, 0, expr.bool_value ? 1u : 0u, 0, expr.line, expr.column);
                    return;
                case ExprKind::NoneLiteral:
                {
                    std::uint32_t index = add_constant(ConstantValue::none_value());
                    emit(Op::PushConst, 0, 0, index, expr.line, expr.column);
                    return;
                }
                case ExprKind::StringLiteral:
                {
                    std::uint32_t index =
                        add_constant(ConstantValue::string_value(expr.text));
                    emit(Op::PushConst, 0, 0, index, expr.line, expr.column);
                    return;
                }
                case ExprKind::TupleLiteral:
                case ExprKind::ArrayLiteral:
                case ExprKind::Member:
                case ExprKind::Index:
                case ExprKind::PostfixUnary:
                    return;
                case ExprKind::Group:
                    compile_expr(*expr.children[0], true, actual);
                    return;
                case ExprKind::Name:
                {
                    std::uint32_t local_slot = 0;
                    std::uint32_t state_index = 0;
                    bool is_local = false;
                    lookup_name_type(expr, local_slot, state_index, is_local);
                    if (failed)
                    {
                        return;
                    }
                    if (local_slot > 0xFFFF || state_index > 0xFFFF)
                    {
                        error_expr(expr, "too many locals or state fields");
                        return;
                    }
                    if (is_local)
                    {
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(local_slot), 0,
                             expr.line, expr.column);
                    }
                    else
                    {
                        emit(Op::LoadState, 0, static_cast<std::uint16_t>(state_index), 0,
                             expr.line, expr.column);
                    }
                    return;
                }
                case ExprKind::Unary:
                {
                    if (expr.text == "-")
                    {
                        Expr &operand = *expr.children[0];
                        TypeKind operand_type = infer_expr(operand);
                        compile_expr(operand, true, operand_type);
                        emit(operand_type == TypeKind::Float ? Op::NegFloat : Op::NegInt, 0, 0, 0,
                             expr.line, expr.column);
                        return;
                    }
                    if (expr.text == "not")
                    {
                        compile_expr(*expr.children[0], true, TypeKind::Bool);
                        emit(Op::NotBool, 0, 0, 0, expr.line, expr.column);
                        return;
                    }
                    return;
                }
                case ExprKind::Binary:
                {
                    Expr &left = *expr.children[0];
                    Expr &right = *expr.children[1];
                    const std::string &op = expr.text;
                    if (op == "and" || op == "or")
                    {
                        compile_expr(left, true, TypeKind::Bool);
                        std::uint32_t jump = emit(op == "and" ? Op::JumpIfFalse : Op::JumpIfTrue,
                                                  0, 0, 0, expr.line, expr.column);
                        compile_expr(right, true, TypeKind::Bool);
                        std::uint32_t end_jump =
                            emit(Op::Jump, 0, 0, 0, expr.line, expr.column);
                        patch(jump, static_cast<std::uint32_t>(module.code.size()));
                        emit(Op::PushBool, 0, op == "and" ? 0u : 1u, 0, expr.line, expr.column);
                        patch(end_jump, static_cast<std::uint32_t>(module.code.size()));
                        return;
                    }
                    if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" ||
                        op == ">=")
                    {
                        TypeKind operand_type = TypeKind::None;
                        TypeKind lt = infer_expr(left);
                        TypeKind rt = infer_expr(right);
                        if (lt == rt)
                        {
                            operand_type = lt;
                        }
                        else if (lt == TypeKind::Int && rt == TypeKind::Float &&
                                 is_int_literal(left))
                        {
                            operand_type = TypeKind::Float;
                        }
                        else
                        {
                            operand_type = TypeKind::Float;
                        }
                        compile_expr(left, true, operand_type);
                        compile_expr(right, true, operand_type);
                        Op opcode = Op::EqInt;
                        if (op == "==")
                        {
                            opcode = operand_type == TypeKind::Int
                                         ? Op::EqInt
                                         : operand_type == TypeKind::Float
                                               ? Op::EqFloat
                                               : operand_type == TypeKind::Bool ? Op::EqBool
                                                                                : Op::EqString;
                        }
                        else if (op == "!=")
                        {
                            opcode = operand_type == TypeKind::Int
                                         ? Op::NeInt
                                         : operand_type == TypeKind::Float
                                               ? Op::NeFloat
                                               : operand_type == TypeKind::Bool ? Op::NeBool
                                                                                : Op::NeString;
                        }
                        else if (op == "<")
                        {
                            opcode = operand_type == TypeKind::Int
                                         ? Op::LtInt
                                         : operand_type == TypeKind::Float ? Op::LtFloat
                                                                           : Op::LtString;
                        }
                        else if (op == "<=")
                        {
                            opcode = operand_type == TypeKind::Int
                                         ? Op::LeInt
                                         : operand_type == TypeKind::Float ? Op::LeFloat
                                                                           : Op::LeString;
                        }
                        else if (op == ">")
                        {
                            opcode = operand_type == TypeKind::Int
                                         ? Op::GtInt
                                         : operand_type == TypeKind::Float ? Op::GtFloat
                                                                           : Op::GtString;
                        }
                        else
                        {
                            opcode = operand_type == TypeKind::Int
                                         ? Op::GeInt
                                         : operand_type == TypeKind::Float ? Op::GeFloat
                                                                           : Op::GeString;
                        }
                        emit(opcode, 0, 0, 0, expr.line, expr.column);
                        return;
                    }
                    TypeKind lt = infer_expr(left);
                    TypeKind rt = infer_expr(right);
                    TypeKind operand_type = TypeKind::Int;
                    if (op == "+")
                    {
                        operand_type = lt; // Int, Float, or String
                    }
                    else if (op == "-" || op == "*")
                    {
                        operand_type = (lt == TypeKind::Float || rt == TypeKind::Float)
                                           ? TypeKind::Float
                                           : TypeKind::Int;
                    }
                    else if (op == "/")
                    {
                        operand_type = TypeKind::Float;
                    }
                    else
                    {
                        operand_type = TypeKind::Int;
                    }
                    compile_expr(left, true, operand_type);
                    compile_expr(right, true, operand_type);
                    Op opcode = Op::AddInt;
                    if (op == "+")
                    {
                        opcode = operand_type == TypeKind::String
                                     ? Op::AddString
                                     : operand_type == TypeKind::Float ? Op::AddFloat : Op::AddInt;
                    }
                    else if (op == "-")
                    {
                        opcode = operand_type == TypeKind::Float ? Op::SubFloat : Op::SubInt;
                    }
                    else if (op == "*")
                    {
                        opcode = operand_type == TypeKind::Float ? Op::MulFloat : Op::MulInt;
                    }
                    else if (op == "/")
                    {
                        opcode = Op::DivFloat;
                    }
                    else if (op == "//")
                    {
                        opcode = Op::DivInt;
                    }
                    else
                    {
                        opcode = Op::ModInt;
                    }
                    emit(opcode, 0, 0, 0, expr.line, expr.column);
                    return;
                }
                case ExprKind::Call:
                {
                    auto fit = functions.find(expr.text);
                    if (fit != functions.end())
                    {
                        const FunctionSig &sig = fit->second.sig;
                        for (std::size_t i = 0; i < expr.children.size(); ++i)
                        {
                            compile_expr(*expr.children[i], true, sig.params[i]);
                        }
                        emit(Op::Call, 0, 0, fit->second.index, expr.line, expr.column);
                        return;
                    }
                    auto iit = imports.find(expr.text);
                    const FunctionSig &sig = iit->second.sig;
                    for (std::size_t i = 0; i < expr.children.size(); ++i)
                    {
                        compile_expr(*expr.children[i], true, sig.params[i]);
                    }
                    emit(Op::CallHost, 0, 0, iit->second.index, expr.line, expr.column);
                    return;
                }
                }
                error_expr(expr, "invalid expression");
            }

            bool compile_stmt(Stmt &stmt)
            {
                if (failed)
                {
                    return false;
                }
                switch (stmt.kind)
                {
                case StmtKind::Pass:
                    return true;
                case StmtKind::Break:
                {
                    if (loops.empty())
                    {
                        return error_stmt(stmt, "'break' outside loop");
                    }
                    std::uint32_t at = emit(Op::Jump, 0, 0, 0, stmt.line, stmt.column);
                    loops.back().break_patches.push_back(at);
                    return false;
                }
                case StmtKind::Continue:
                {
                    if (loops.empty())
                    {
                        return error_stmt(stmt, "'continue' outside loop");
                    }
                    emit(Op::Jump, 0, 0, loops.back().continue_target, stmt.line, stmt.column);
                    return false;
                }
                case StmtKind::Return:
                {
                    if (!stmt.expr)
                    {
                        if (current_return != TypeKind::None)
                        {
                            return error_stmt(stmt, std::string("missing return value of type ") +
                                                         type_name(current_return));
                        }
                        emit(Op::ReturnNone, 0, 0, 0, stmt.line, stmt.column);
                        return false;
                    }
                    TypeKind actual = infer_expr(*stmt.expr);
                    if (failed)
                    {
                        return false;
                    }
                    if (!check_assignable(actual, current_return, *stmt.expr))
                    {
                        return false;
                    }
                    compile_expr(*stmt.expr, true, current_return);
                    emit(Op::Return, 0, 0, 0, stmt.line, stmt.column);
                    return false;
                }
                case StmtKind::ExprStmt:
                {
                    compile_expr(*stmt.expr, false, TypeKind::None);
                    emit(Op::Pop, 0, 0, 0, stmt.line, stmt.column);
                    return true;
                }
                case StmtKind::Assign:
                {
                    if (stmt.names.size() > 1)
                    {
                        return error_stmt(stmt, "tuple destructuring arrives in milestone 2a");
                    }
                    bool target_local = false;
                    std::uint32_t slot = 0;
                    TypeKind target_type = TypeKind::None;
                    std::uint32_t state_index = 0;
                    auto lit = locals.find(stmt.name);
                    auto sit = states.find(stmt.name);
                    if (stmt.has_type)
                    {
                        if (!parse_type_name(stmt.type_name, target_type, stmt.line, stmt.column))
                        {
                            return false;
                        }
                        if (lit != locals.end())
                        {
                            if (lit->second.type != target_type)
                            {
                                return error_stmt(stmt, "cannot redeclare local '" + stmt.name +
                                                            "' with a different type");
                            }
                            target_local = true;
                            slot = lit->second.slot;
                        }
                        else if (sit != states.end())
                        {
                            if (sit->second.type != target_type)
                            {
                                return error_stmt(stmt, "state '" + stmt.name + "' has type " +
                                                            type_name(sit->second.type));
                            }
                            target_local = false;
                            state_index = sit->second.index;
                        }
                        else
                        {
                            target_local = true;
                            slot = static_cast<std::uint32_t>(current->locals.size());
                            if (slot > 0xFFFF)
                            {
                                return error_stmt(stmt, "too many locals in function");
                            }
                            current->locals.push_back(target_type);
                            locals[stmt.name] = LocalSlot{slot, target_type};
                        }
                    }
                    else
                    {
                        if (lit != locals.end())
                        {
                            target_local = true;
                            slot = lit->second.slot;
                            target_type = lit->second.type;
                        }
                        else if (sit != states.end())
                        {
                            target_local = false;
                            state_index = sit->second.index;
                            target_type = sit->second.type;
                        }
                        else
                        {
                            target_type = infer_expr(*stmt.expr);
                            if (failed)
                            {
                                return false;
                            }
                            target_local = true;
                            slot = static_cast<std::uint32_t>(current->locals.size());
                            if (slot > 0xFFFF)
                            {
                                return error_stmt(stmt, "too many locals in function");
                            }
                            current->locals.push_back(target_type);
                            locals[stmt.name] = LocalSlot{slot, target_type};
                        }
                    }
                    if (!target_local)
                    {
                        auto cs = states.find(stmt.name);
                        if (cs != states.end() && cs->second.is_const)
                        {
                            return error_stmt(stmt, "cannot assign to constant '" + stmt.name + "'");
                        }
                    }
                    compile_expr(*stmt.expr, true, target_type);
                    if (target_local)
                    {
                        emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(slot), 0, stmt.line,
                             stmt.column);
                    }
                    else
                    {
                        emit(Op::StoreState, 0, static_cast<std::uint16_t>(state_index), 0,
                             stmt.line, stmt.column);
                    }
                    return true;
                }
                case StmtKind::If:
                {
                    compile_expr(*stmt.expr, true, TypeKind::Bool);
                    std::uint32_t jump_false =
                        emit(Op::JumpIfFalse, 0, 0, 0, stmt.line, stmt.column);
                    bool then_flow = compile_block(stmt.body);
                    std::uint32_t jump_end = 0;
                    bool has_end_jump = false;
                    if (then_flow)
                    {
                        jump_end = emit(Op::Jump, 0, 0, 0, stmt.line, stmt.column);
                        has_end_jump = true;
                    }
                    patch(jump_false, static_cast<std::uint32_t>(module.code.size()));
                    bool else_flow = true;
                    if (!stmt.else_body.empty())
                    {
                        else_flow = compile_block(stmt.else_body);
                    }
                    if (has_end_jump)
                    {
                        patch(jump_end, static_cast<std::uint32_t>(module.code.size()));
                    }
                    return then_flow || else_flow;
                }
                case StmtKind::While:
                {
                    std::uint32_t loop_start = static_cast<std::uint32_t>(module.code.size());
                    compile_expr(*stmt.expr, true, TypeKind::Bool);
                    std::uint32_t jump_false =
                        emit(Op::JumpIfFalse, 0, 0, 0, stmt.line, stmt.column);
                    LoopContext ctx;
                    ctx.continue_target = loop_start;
                    loops.push_back(std::move(ctx));
                    compile_block(stmt.body);
                    emit(Op::Jump, 0, 0, loop_start, stmt.line, stmt.column);
                    std::uint32_t loop_end = static_cast<std::uint32_t>(module.code.size());
                    patch(jump_false, loop_end);
                    for (std::uint32_t patch_at : loops.back().break_patches)
                    {
                        patch(patch_at, loop_end);
                    }
                    loops.pop_back();
                    return true;
                }
                case StmtKind::For:
                    return error_stmt(stmt, "for loops arrive in milestone 2b");
                case StmtKind::StructDef:
                case StmtKind::EnumDef:
                    return error_stmt(stmt, "declaration is not allowed inside a function");
                default:
                    return error_stmt(stmt, "declaration is not allowed inside a function");
                }
            }

            bool compile_block(std::vector<StmtPtr> &body)
            {
                bool flow = true;
                for (StmtPtr &stmt : body)
                {
                    bool stmt_flow = compile_stmt(*stmt);
                    if (failed)
                    {
                        return false;
                    }
                    if (flow)
                    {
                        flow = stmt_flow;
                    }
                }
                return flow;
            }

            std::vector<Stmt *> function_ast;

            bool build_declarations(AstModule &ast)
            {
                function_ast.clear();
                for (StmtPtr &item_ptr : ast.items)
                {
                    Stmt &item = *item_ptr;
                    if (item.kind == StmtKind::State)
                    {
                        if (states.find(item.name) != states.end())
                        {
                            return error_stmt(item, "duplicate state field '" + item.name + "'");
                        }
                        if (functions.find(item.name) != functions.end() ||
                            imports.find(item.name) != imports.end())
                        {
                            return error_stmt(
                                item, "name '" + item.name + "' is already used by a function");
                        }
                        if (item.is_const)
                        {
                            if (!is_screaming_snake_case(item.name))
                            {
                                warn_identifier(item, item.name, "SCREAMING_SNAKE_CASE");
                            }
                        }
                        else if (!is_camel_case(item.name))
                        {
                            warn_identifier(item, item.name, "camelCase");
                        }
                        TypeKind type = TypeKind::None;
                        if (!parse_type_name(item.type_name, type, item.line, item.column))
                        {
                            return false;
                        }
                        StateField field;
                        field.name = item.name;
                        field.type = type;
                        if (item.expr)
                        {
                            ConstantValue value;
                            if (!eval_constant(*item.expr, type, value))
                            {
                                return false;
                            }
                            field.default_value = value;
                            field.has_default = true;
                        }
                        else
                        {
                            field.default_value = zero_value(type);
                            field.has_default = false;
                        }
                        field.serializable = true;
                        field.abi_compatible = is_abi_type(type);
                        std::uint32_t index = static_cast<std::uint32_t>(module.states.size());
                        module.states.push_back(std::move(field));
                        states[item.name] = StateInfo{index, type, item.is_const};
                        continue;
                    }
                    if (item.kind == StmtKind::ExternDef)
                    {
                        if (imports.find(item.name) != imports.end())
                        {
                            return error_stmt(item, "duplicate extern function '" + item.name + "'");
                        }
                        if (!is_camel_case(item.name))
                        {
                            warn_identifier(item, item.name, "camelCase");
                        }
                        if (functions.find(item.name) != functions.end())
                        {
                            return error_stmt(item, "name '" + item.name +
                                                        "' is already used by a function");
                        }
                        if (states.find(item.name) != states.end())
                        {
                            return error_stmt(item, "name '" + item.name +
                                                        "' is already used by a state field");
                        }
                        FunctionSig sig;
                        if (!parse_signature(item, sig))
                        {
                            return false;
                        }
                        HostImport imp;
                        imp.name = item.name;
                        imp.signature = sig;
                        std::uint32_t index = static_cast<std::uint32_t>(module.imports.size());
                        module.imports.push_back(std::move(imp));
                        imports[item.name] = ImportInfo{index, sig};
                        continue;
                    }
                    if (item.kind == StmtKind::FunctionDef)
                    {
                        if (functions.find(item.name) != functions.end())
                        {
                            return error_stmt(item, "duplicate function '" + item.name + "'");
                        }
                        if (imports.find(item.name) != imports.end())
                        {
                            return error_stmt(item, "name '" + item.name +
                                                        "' is already used by an extern function");
                        }
                        if (states.find(item.name) != states.end())
                        {
                            return error_stmt(item, "name '" + item.name +
                                                        "' is already used by a state field");
                        }
                        if (item.exported)
                        {
                            if (!is_pascal_case(item.name))
                            {
                                warn_identifier(item, item.name, "PascalCase");
                            }
                        }
                        else if (!is_camel_case(item.name))
                        {
                            warn_identifier(item, item.name, "camelCase");
                        }
                        FunctionSig sig;
                        if (!parse_signature(item, sig))
                        {
                            return false;
                        }
                        Function fn;
                        fn.name = item.name;
                        fn.signature = sig;
                        std::uint32_t index = static_cast<std::uint32_t>(module.functions.size());
                        module.functions.push_back(std::move(fn));
                        functions[item.name] = FunctionInfo{index, sig};
                        if (item.exported)
                        {
                            Export ex;
                            ex.name = item.name;
                            ex.function = index;
                            module.exports.push_back(std::move(ex));
                        }
                        function_ast.push_back(&item);
                        continue;
                    }
                    if (item.kind == StmtKind::StructDef)
                    {
                        if (!is_pascal_case(item.name))
                        {
                            warn_identifier(item, item.name, "PascalCase");
                        }
                        return error_stmt(item, "struct definitions arrive in milestone 2a");
                    }
                    if (item.kind == StmtKind::EnumDef)
                    {
                        if (!is_pascal_case(item.name))
                        {
                            warn_identifier(item, item.name, "PascalCase");
                        }
                        for (const std::string &member : item.names)
                        {
                            if (!is_pascal_case(member))
                            {
                                warn_identifier(item, member, "PascalCase");
                            }
                        }
                        return error_stmt(item, "enum definitions arrive in milestone 2a");
                    }
                    error_stmt(item, "declaration is not allowed at top level");
                    return false;
                }
                return true;
            }

            ConstantValue zero_value(TypeKind type)
            {
                switch (type)
                {
                case TypeKind::Bool:
                    return ConstantValue::bool_value(false);
                case TypeKind::Int:
                    return ConstantValue::int_value(0);
                case TypeKind::Float:
                    return ConstantValue::float_value(0.0);
                case TypeKind::String:
                    return ConstantValue::string_value("");
                default:
                    return ConstantValue::none_value();
                }
            }

            bool eval_constant(Expr &expr, TypeKind expected, ConstantValue &out)
            {
                if (expr.kind == ExprKind::Group)
                {
                    return eval_constant(*expr.children[0], expected, out);
                }
                if (expr.kind == ExprKind::IntLiteral)
                {
                    if (expected == TypeKind::Int)
                    {
                        out = ConstantValue::int_value(expr.int_value);
                        return true;
                    }
                    if (expected == TypeKind::Float)
                    {
                        double converted = 0.0;
                        if (!exact_int_to_float(expr.int_value, converted))
                        {
                            return error_expr(expr, "integer literal is not exactly representable as Float");
                        }
                        out = ConstantValue::float_value(converted);
                        return true;
                    }
                    return error_expr(expr, std::string("expected ") + type_name(expected) +
                                                 " constant but found Int");
                }
                if (expr.kind == ExprKind::FloatLiteral)
                {
                    if (expected != TypeKind::Float)
                    {
                        return error_expr(expr, std::string("expected ") + type_name(expected) +
                                                     " constant but found Float");
                    }
                    out = ConstantValue::float_value(expr.float_value);
                    return true;
                }
                if (expr.kind == ExprKind::BoolLiteral)
                {
                    if (expected != TypeKind::Bool)
                    {
                        return error_expr(expr, std::string("expected ") + type_name(expected) +
                                                     " constant but found Bool");
                    }
                    out = ConstantValue::bool_value(expr.bool_value);
                    return true;
                }
                if (expr.kind == ExprKind::StringLiteral)
                {
                    if (expected != TypeKind::String)
                    {
                        return error_expr(expr, std::string("expected ") + type_name(expected) +
                                                     " constant but found String");
                    }
                    out = ConstantValue::string_value(expr.text);
                    return true;
                }
                if (expr.kind == ExprKind::NoneLiteral)
                {
                    if (expected != TypeKind::None)
                    {
                        return error_expr(expr, std::string("expected ") + type_name(expected) +
                                                     " constant but found None");
                    }
                    out = ConstantValue::none_value();
                    return true;
                }
                if (expr.kind == ExprKind::Unary && expr.text == "-" && !expr.children.empty() &&
                    expected == TypeKind::Int && is_int_literal(*expr.children[0]))
                {
                    std::int64_t value = 0;
                    if (!int_literal_value(expr, value))
                    {
                        return error_expr(expr, "integer literal is out of range");
                    }
                    out = ConstantValue::int_value(value);
                    return true;
                }
                if (expr.kind == ExprKind::Unary && expr.text == "-" && !expr.children.empty() &&
                    expected == TypeKind::Float)
                {
                    Expr &child = *expr.children[0];
                    if (child.kind == ExprKind::FloatLiteral)
                    {
                        out = ConstantValue::float_value(-child.float_value);
                        return true;
                    }
                    if (is_int_literal(child))
                    {
                        std::int64_t value = 0;
                        if (!int_literal_value(child, value))
                        {
                            return error_expr(expr, "integer literal is out of range");
                        }
                        double converted = 0.0;
                        if (!exact_int_to_float(value, converted))
                        {
                            return error_expr(expr, "integer literal is not exactly representable as Float");
                        }
                        out = ConstantValue::float_value(-converted);
                        return true;
                    }
                }
                return error_expr(expr, "state default must be a constant literal");
            }

            void compile_function(std::uint32_t index, Stmt &stmt)
            {
                Function &fn = module.functions[index];
                current = &fn;
                current_return = fn.signature.ret;
                current_offset = static_cast<std::uint32_t>(module.code.size());
                fn.code_offset = current_offset;
                fn.lines.clear();
                locals.clear();
                loops.clear();

                for (std::size_t i = 0; i < stmt.params.size(); ++i)
                {
                    const Param &param = stmt.params[i];
                    TypeKind type = fn.signature.params[i];
                    fn.locals.push_back(type);
                    locals[param.name] = LocalSlot{static_cast<std::uint32_t>(i), type};
                }

                bool flow = compile_block(stmt.body);
                if (failed)
                {
                    return;
                }
                if (flow)
                {
                    if (fn.signature.ret == TypeKind::None)
                    {
                        std::uint32_t line = stmt.end ? stmt.line : stmt.line;
                        emit(Op::ReturnNone, 0, 0, 0, line, stmt.column);
                    }
                    else
                    {
                        error_stmt(stmt, "function '" + fn.name +
                                             "' may finish without returning a value");
                        return;
                    }
                }
                fn.code_count = static_cast<std::uint32_t>(module.code.size() - current_offset);
                std::uint32_t max_stack = fn.code_count + 16;
                if (max_stack > 65535)
                {
                    max_stack = 65535;
                }
                if (max_stack < 8)
                {
                    max_stack = 8;
                }
                fn.max_stack = max_stack;
                current = nullptr;
            }

            bool run(AstModule &ast)
            {
                if (module.name.empty())
                {
                    return error(1, 1, "module name must not be empty");
                }
                if (!is_valid_utf8(module.name))
                {
                    return error(1, 1, "module name must be valid UTF-8");
                }
                if (!build_declarations(ast))
                {
                    return false;
                }
                if (function_ast.size() != module.functions.size())
                {
                    return error(1, 1, "internal error: function table mismatch");
                }
                for (std::size_t i = 0; i < function_ast.size(); ++i)
                {
                    compile_function(static_cast<std::uint32_t>(i), *function_ast[i]);
                    if (failed)
                    {
                        return false;
                    }
                }
                return true;
            }
        };

    } // namespace

    CompileResult compile_source(const std::string &source, const std::string &module_name,
                                 const std::string &source_name, const CompileOptions &options)
    {
        CompileResult result;
        if (!is_valid_utf8(source))
        {
            result.ok = false;
            result.diagnostic.valid = true;
            result.diagnostic.message = "source is not valid UTF-8";
            result.diagnostic.line = 1;
            result.diagnostic.column = 1;
            return result;
        }

        LexResult lexed = lex(source);
        if (!lexed.ok)
        {
            result.ok = false;
            result.diagnostic.valid = true;
            result.diagnostic.message = lexed.message;
            result.diagnostic.line = lexed.line;
            result.diagnostic.column = lexed.column;
            result.diagnostic.start = static_cast<std::uint32_t>(lexed.start);
            result.diagnostic.end = static_cast<std::uint32_t>(lexed.end);
            return result;
        }
        ParseResult parsed = parse(lexed.tokens);
        if (!parsed.ok)
        {
            result.ok = false;
            result.diagnostic.valid = true;
            result.diagnostic.message = parsed.message;
            result.diagnostic.line = parsed.line;
            result.diagnostic.column = parsed.column;
            result.diagnostic.start = parsed.start;
            result.diagnostic.end = parsed.end;
            return result;
        }

        Module module;
        module.name = module_name;
        module.source_hash = sha256_source_hash(source);
        module.sources.push_back(source_name.empty() ? module_name + ".luc" : source_name);
        module.flags = 0;

        Diagnostic diag;
        std::vector<Diagnostic> warnings;
        Compiler compiler(module, diag, warnings);
        compiler.naming_warnings = options.naming_warnings;
        if (!options.include_debug_lines)
        {
            // Line tables are still emitted; the flag only controls whether
            // full local debug tables are advertised (not present in M1).
        }
        if (!compiler.run(parsed.module))
        {
            result.ok = false;
            result.diagnostic = diag;
            if (!result.diagnostic.valid)
            {
                result.diagnostic.valid = true;
                result.diagnostic.message = "compilation failed";
            }
            result.warnings = std::move(warnings);
            return result;
        }

        result.ok = true;
        result.module = std::move(module);
        result.warnings = std::move(warnings);
        return result;
    }

} // namespace lucid
