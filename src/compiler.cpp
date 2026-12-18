#include "compiler.hpp"

#include "ast.hpp"
#include "module_io.hpp"
#include "hash.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <sstream>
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
            TypeId type = TypeKind::None;
        };

        struct FunctionInfo
        {
            std::uint32_t index = 0;
            FunctionSig sig;
            std::vector<char> has_default;
            std::vector<std::uint32_t> default_const;
            bool exported = false;
        };

        struct ImportInfo
        {
            std::uint32_t index = 0;
            FunctionSig sig;
        };

        struct StateInfo
        {
            std::uint32_t index = 0;
            TypeId type = TypeKind::None;
            bool is_const = false;
            bool exported = false;
        };

        struct Compiler
        {
            Module &module;
            Diagnostic &diag;
            std::vector<Diagnostic> &warnings;
            bool naming_warnings = true;
            bool keep_locals = true;
            std::unordered_map<const Expr *, TypeId> *expression_types = nullptr;
            std::vector<Diagnostic> *analysis_errors = nullptr;
            std::string source_name;
            bool failed = false;
            bool fresh_error = false;
            std::vector<std::string> previous_state_names;
            struct StateSpan
            {
                std::string name;
                std::uint32_t start = 0;
                std::uint32_t line = 1;
                std::uint32_t column = 1;
                std::vector<std::string> formerly;
                TypeId type = kTypeNone;
            };
            std::vector<StateSpan> state_spans;

            std::unordered_map<std::string, FunctionInfo> functions;
            std::unordered_map<std::string, ImportInfo> imports;
            std::unordered_map<std::string, StateInfo> states;
            std::unordered_map<std::string, LocalSlot> locals;
            std::unordered_map<std::string, std::uint32_t> constant_map;
            std::unordered_map<std::string, TypeId> named_types;
            std::unordered_map<std::string, TypeId> tuple_types;
            std::unordered_map<std::string, TypeId> optional_types;
            std::unordered_map<std::string, TypeId> result_types;
            std::unordered_map<std::string, TypeId> array_types;
            std::unordered_map<std::string, TypeId> map_types;
            using TypeBindings = std::unordered_map<std::string, TypeId>;
            TypeBindings type_bindings;
            std::unordered_map<std::string, Stmt *> generic_structs;
            std::unordered_map<std::string, Stmt *> generic_functions;
            std::unordered_map<std::string, TypeId> struct_specializations;
            std::unordered_map<std::string, FunctionInfo> function_specializations;
            std::unordered_map<std::uint16_t, const Stmt *> pending_struct_layouts;
            std::unordered_set<std::uint16_t> active_struct_layouts;
            std::unordered_set<std::uint16_t> completed_struct_layouts;

            struct BindTypes
            {
                TypeBindings &current;
                TypeBindings previous;
                BindTypes(TypeBindings &scope, const TypeBindings &substitutions)
                    : current(scope), previous(std::exchange(scope, substitutions)) {}
                ~BindTypes() { current = std::move(previous); }
            };

            struct ClassInfo
            {
                TypeId type = TypeKind::None;
                std::uint32_t init_function = 0xFFFFFFFFu;
            };
            std::unordered_map<std::string, ClassInfo> classes;

            struct UnitExports
            {
                std::unordered_map<std::string, FunctionInfo> functions;
                std::unordered_map<std::string, TypeId> types;
                std::unordered_map<std::string, StateInfo> states;
                std::unordered_map<std::string, ClassInfo> classes;
                std::unordered_map<std::string, std::uint32_t> attributes;
            };
            std::unordered_map<std::string, UnitExports> unit_exports;
            std::unordered_map<std::uint32_t, FunctionInfo> function_info;
            std::unordered_map<std::string, std::string> visible_modules;
            struct BindingUse
            {
                std::string name;
                std::uint32_t line, column, start;
                bool used = false;
            };
            std::vector<BindingUse> imported_bindings;
            std::vector<std::pair<std::uint32_t, BindingUse>> local_bindings;
            std::unordered_set<std::uint32_t> read_slots;
            bool lint_reachable = true;
            std::unordered_set<std::string> exported_types;
            std::unordered_map<std::string, std::uint32_t> unit_attributes;
            std::unordered_set<std::string> exported_attributes;
            std::string unit_name;
            bool unit_is_root = true;

            struct MethodMeta
            {
                TypeId class_type = TypeKind::None;
                bool is_init = false;
                bool needs_super = false;
            };
            std::unordered_map<std::uint32_t, MethodMeta> method_meta;
            bool in_method = false;
            TypeId method_class = TypeKind::None;
            bool self_ready = true;

            struct NarrowInfo
            {
                std::uint32_t slot = 0;
                TypeId optional_type = kTypeNone;
                TypeId inner = kTypeNone;
            };
            std::unordered_map<std::string, NarrowInfo> narrowed;

            struct LoopContext
            {
                std::uint32_t continue_target = 0;
                std::vector<std::uint32_t> break_patches;
                std::vector<std::uint32_t> continue_patches;
            };
            std::vector<LoopContext> loops;

            Function *current = nullptr;
            std::uint32_t current_index = 0;
            TypeId current_return = TypeKind::None;
            std::uint32_t current_offset = 0;

            struct PendingLambda
            {
                std::uint32_t index = 0;
                const Expr *expr = nullptr;
                std::vector<std::string> captures;
                TypeBindings bindings;
            };
            std::vector<PendingLambda> pending_lambdas;

            // Only module-wide tables cross unit boundaries. Local slots, AST
            // worklists, diagnostics and the current function never do.
            struct Checkpoint
            {
                decltype(unit_exports) exports;
                decltype(function_info) function_details;
                decltype(method_meta) methods;
                decltype(constant_map) constants;
                decltype(tuple_types) tuples;
                decltype(optional_types) optionals;
                decltype(result_types) results;
                decltype(array_types) arrays;
                decltype(map_types) maps;
                decltype(state_spans) state_declarations;
            };

            Checkpoint checkpoint() const
            {
                return {unit_exports, function_info, method_meta, constant_map, tuple_types,
                        optional_types, result_types, array_types, map_types, state_spans};
            }

            void restore(const Checkpoint &saved)
            {
                unit_exports = saved.exports;
                function_info = saved.function_details;
                method_meta = saved.methods;
                constant_map = saved.constants;
                tuple_types = saved.tuples;
                optional_types = saved.optionals;
                result_types = saved.results;
                array_types = saved.arrays;
                map_types = saved.maps;
                state_spans = saved.state_declarations;
            }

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
                    diag.severity = "error";
                    diag.message = message;
                    diag.code = classify_code(message);
                    diag.explanation = classify_explanation(message);
                    diag.line = line;
                    diag.column = column;
                    diag.start = start;
                    diag.end = end;
                    diag.source_name = source_name;
                    fresh_error = true;
                }
                return false;
            }

            static std::string classify_code(const std::string &message)
            {
                if (message.find("unknown name") != std::string::npos)
                {
                    return "unknown-name";
                }
                if (message.find("unknown attribute") != std::string::npos ||
                    message.find("unknown state field") != std::string::npos ||
                    message.find("has no member") != std::string::npos)
                {
                    return "unknown-name";
                }
                if (message.find("may finish without returning") != std::string::npos)
                {
                    return "missing-return";
                }
                if (message.find("override of") != std::string::npos)
                {
                    return "override-mismatch";
                }
                if (message.find("must be a constant") != std::string::npos ||
                    message.find("not a constant") != std::string::npos)
                {
                    return "non-constant";
                }
                if (message.find("boundary-compatible") != std::string::npos)
                {
                    return "host-import";
                }
                if (message.find("must be Bool") != std::string::npos)
                {
                    return "condition-not-bool";
                }
                return "error";
            }

            static std::string classify_explanation(const std::string &message)
            {
                if (message.find("may finish without returning") != std::string::npos)
                {
                    return "Every path must return a value of the declared type.";
                }
                if (message.find("override of") != std::string::npos)
                {
                    return "An override must keep the base method's parameter and return types.";
                }
                if (message.find("must be a constant") != std::string::npos ||
                    message.find("not a constant") != std::string::npos)
                {
                    return "Defaults and attribute arguments are compile-time constants.";
                }
                if (message.find("boundary-compatible") != std::string::npos)
                {
                    return "A host import must use a boundary type the declaration makes visible.";
                }
                if (message.find("must be Bool") != std::string::npos)
                {
                    return "Conditions must be Bool.";
                }
                return {};
            }

            void suggest(std::uint32_t start, std::uint32_t end, const std::string &replacement,
                         const std::string &explanation = {})
            {
                if (!fresh_error)
                {
                    return;
                }
                fresh_error = false;
                if (!explanation.empty())
                {
                    diag.explanation = explanation;
                }
                if (!replacement.empty() || start != end)
                {
                    DiagnosticEdit edit;
                    edit.start = start;
                    edit.end = end;
                    edit.replacement = replacement;
                    diag.suggestions.push_back(std::move(edit));
                }
            }

            static int edit_distance(const std::string &left, const std::string &right)
            {
                if (left.size() > 64 || right.size() > 64)
                {
                    return 99;
                }
                std::vector<int> row(right.size() + 1);
                for (std::size_t i = 0; i < row.size(); ++i)
                {
                    row[i] = static_cast<int>(i);
                }
                for (std::size_t i = 1; i <= left.size(); ++i)
                {
                    int previous = row[0];
                    row[0] = static_cast<int>(i);
                    for (std::size_t j = 1; j <= right.size(); ++j)
                    {
                        int current = row[j];
                        int cost = left[i - 1] == right[j - 1] ? 0 : 1;
                        int inserted = row[j] + 1;
                        int deleted = row[j - 1] + 1;
                        int replaced = previous + cost;
                        row[j] = inserted < deleted ? inserted : deleted;
                        if (replaced < row[j])
                        {
                            row[j] = replaced;
                        }
                        previous = current;
                    }
                }
                return row.back();
            }

            std::string closest_name(const std::string &name,
                                     const std::vector<std::string> &candidates) const
            {
                std::string best;
                int distance = 3;
                for (const std::string &candidate : candidates)
                {
                    if (candidate.empty() || candidate == name)
                    {
                        continue;
                    }
                    int next = edit_distance(name, candidate);
                    if (next > 0 && next < distance)
                    {
                        distance = next;
                        best = candidate;
                    }
                }
                return best;
            }

            void warn(std::uint32_t line, std::uint32_t column, const std::string &message,
                      std::uint32_t start = 0, std::uint32_t end = 0, const char *code = "naming")
            {
                if (!naming_warnings && std::string_view(code) == "naming")
                {
                    return;
                }
                Diagnostic warning;
                warning.valid = true;
                warning.severity = "warning";
                warning.code = code;
                warning.message = message;
                warning.line = line;
                warning.column = column;
                warning.start = start;
                warning.end = end;
                warning.source_name = source_name;
                warnings.push_back(std::move(warning));
            }

            void note_import(const std::string &name)
            {
                const auto base = name.substr(0, name.find('.'));
                for (auto &binding : imported_bindings)
                    if (binding.name == base) binding.used = true;
            }

            void lint_binding(const char *code, const BindingUse &binding, const std::string &message)
            {
                warn(binding.line, binding.column, message, binding.start,
                     binding.start + static_cast<std::uint32_t>(binding.name.size()), code);
            }

            void lint_local(const std::string &name, std::uint32_t slot, std::uint32_t line,
                            std::uint32_t column, std::uint32_t start, bool unused = true)
            {
                if (!lint_reachable || name.empty() || name.front() == '_') return;
                BindingUse binding{name, line, column, start};
                if (locals.count(name) || states.count(name) || functions.count(name) ||
                    imports.count(name) || visible_modules.count(name) || named_types.count(name))
                    lint_binding("shadowing", binding, "local '" + name + "' shadows an existing binding");
                if (unused) local_bindings.emplace_back(slot, std::move(binding));
            }

            void lint_loop_local(const Stmt &stmt, std::size_t index, std::uint32_t slot)
            {
                const auto start = stmt.name_starts[index];
                lint_local(stmt.names[index], slot, stmt.line, stmt.column + start - stmt.start, start);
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

            std::string format_type(TypeId id) const
            {
                return type_name(module, id);
            }

            std::string qualify(const std::string &name) const
            {
                if (unit_is_root || unit_name.empty())
                {
                    return name;
                }
                return unit_name + "." + name;
            }

            bool names_type(TypeId type, const std::string &text) const
            {
                if (!type_index_valid(module, type))
                {
                    return false;
                }
                if (module.types[type.value].name == text)
                {
                    return true;
                }
                auto named = named_types.find(text);
                return named != named_types.end() && named->second == type;
            }

            bool is_composite(TypeId id) const
            {
                return type_index_valid(module, id) && !is_primitive(id);
            }

            bool struct_field_allowed(TypeId id) const
            {
                if (id == TypeKind::Int || id == TypeKind::Float || id == TypeKind::Bool)
                {
                    return true;
                }
                if (!type_index_valid(module, id))
                {
                    return false;
                }
                TypeForm form = type_form(module, id);
                return form == TypeForm::Struct || form == TypeForm::Enum;
            }

            static std::string trim_copy(const std::string &text)
            {
                std::size_t begin = 0;
                while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t'))
                {
                    ++begin;
                }
                std::size_t end = text.size();
                while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t'))
                {
                    --end;
                }
                return text.substr(begin, end - begin);
            }

            bool is_optional_type(TypeId id) const
            {
                return type_index_valid(module, id) && type_form(module, id) == TypeForm::Optional &&
                       module.types[id.value].children.size() == 1;
            }

            TypeId optional_inner(TypeId id) const
            {
                return module.types[id.value].children[0];
            }

            bool is_result_type(TypeId id) const
            {
                return type_index_valid(module, id) && type_form(module, id) == TypeForm::Result &&
                       module.types[id.value].children.size() == 2;
            }

            TypeId result_ok(TypeId id) const
            {
                return module.types[id.value].children[0];
            }

            TypeId result_err(TypeId id) const
            {
                return module.types[id.value].children[1];
            }

            bool require_abi_signature(const Stmt &item, const FunctionSig &sig)
            {
                for (TypeId type : sig.params)
                {
                    if (!is_abi_type(module, type))
                    {
                        return error_stmt(item, "type " + format_type(type) +
                                                     " is not ABI-compatible");
                    }
                }
                if (!is_abi_type(module, sig.ret))
                {
                    return error_stmt(item, "type " + format_type(sig.ret) +
                                                 " is not ABI-compatible");
                }
                return true;
            }

            bool intern_result(TypeId ok_type, TypeId err_type, TypeId &out, std::uint32_t line,
                               std::uint32_t column)
            {
                std::string key;
                TypeId parts[2] = {ok_type, err_type};
                for (TypeId part : parts)
                {
                    key.push_back(static_cast<char>(part.value & 0xFF));
                    key.push_back(static_cast<char>((part.value >> 8) & 0xFF));
                }
                auto found = result_types.find(key);
                if (found != result_types.end())
                {
                    out = found->second;
                    return true;
                }
                if (module.types.size() >= kMaxModuleTypes)
                {
                    return error(line, column, "module exceeds 256 types");
                }
                ModuleType desc;
                desc.form = TypeForm::Result;
                desc.children.push_back(ok_type);
                desc.children.push_back(err_type);
                out = TypeId{static_cast<std::uint16_t>(module.types.size())};
                module.types.push_back(std::move(desc));
                result_types.emplace(std::move(key), out);
                return true;
            }

            bool intern_array(TypeId element, TypeId &out, std::uint32_t line, std::uint32_t column)
            {
                std::string key;
                key.push_back(static_cast<char>(element.value & 0xFF));
                key.push_back(static_cast<char>((element.value >> 8) & 0xFF));
                auto found = array_types.find(key);
                if (found != array_types.end())
                {
                    out = found->second;
                    return true;
                }
                if (module.types.size() >= kMaxModuleTypes)
                {
                    return error(line, column, "module exceeds 256 types");
                }
                ModuleType desc;
                desc.form = TypeForm::Array;
                desc.children.push_back(element);
                out = TypeId{static_cast<std::uint16_t>(module.types.size())};
                module.types.push_back(std::move(desc));
                array_types.emplace(std::move(key), out);
                return true;
            }

            bool intern_map(TypeId key_type, TypeId value_type, TypeId &out, std::uint32_t line,
                            std::uint32_t column)
            {
                bool key_ok = key_type == TypeKind::Int || key_type == TypeKind::Bool ||
                              key_type == TypeKind::String ||
                              (type_index_valid(module, key_type) &&
                               module.types[key_type.value].form == TypeForm::Enum);
                if (!key_ok)
                {
                    return error(line, column, "map keys must be Int, Bool, String, or an enum");
                }
                std::string key;
                TypeId parts[2] = {key_type, value_type};
                for (TypeId part : parts)
                {
                    key.push_back(static_cast<char>(part.value & 0xFF));
                    key.push_back(static_cast<char>((part.value >> 8) & 0xFF));
                }
                auto found = map_types.find(key);
                if (found != map_types.end())
                {
                    out = found->second;
                    return true;
                }
                if (module.types.size() >= kMaxModuleTypes)
                {
                    return error(line, column, "module exceeds 256 types");
                }
                ModuleType desc;
                desc.form = TypeForm::Map;
                desc.children.push_back(key_type);
                desc.children.push_back(value_type);
                out = TypeId{static_cast<std::uint16_t>(module.types.size())};
                module.types.push_back(std::move(desc));
                map_types.emplace(std::move(key), out);
                return true;
            }

            bool is_array_type(TypeId type) const
            {
                return type_index_valid(module, type) &&
                       module.types[type.value].form == TypeForm::Array;
            }

            bool is_map_type(TypeId type) const
            {
                return type_index_valid(module, type) &&
                       module.types[type.value].form == TypeForm::Map;
            }

            TypeId array_element(TypeId type) const
            {
                return module.types[type.value].children[0];
            }

            TypeId map_key(TypeId type) const
            {
                return module.types[type.value].children[0];
            }

            TypeId map_value(TypeId type) const
            {
                return module.types[type.value].children[1];
            }

            bool parse_result_type(const std::string &name, TypeId &out, std::uint32_t line,
                                   std::uint32_t column)
            {
                if (name.size() < 9 || name.back() != '>' || name.rfind("Result<", 0) != 0)
                {
                    return error(line, column, "invalid Result type '" + name + "'");
                }
                const std::string inner = name.substr(7, name.size() - 8);
                std::vector<std::string> parts;
                std::string piece;
                int depth = 0;
                for (char c : inner)
                {
                    if (c == '(' || c == '<')
                    {
                        ++depth;
                    }
                    else if ((c == ')' || c == '>') && depth > 0)
                    {
                        --depth;
                    }
                    if (c == ',' && depth == 0)
                    {
                        parts.push_back(trim_copy(piece));
                        piece.clear();
                        continue;
                    }
                    piece.push_back(c);
                }
                piece = trim_copy(piece);
                if (!piece.empty())
                {
                    parts.push_back(piece);
                }
                std::vector<std::string> args;
                for (const std::string &part : parts)
                {
                    if (!part.empty())
                    {
                        args.push_back(part);
                    }
                }
                if (args.size() != 2)
                {
                    return error(line, column, "Result expects two type arguments");
                }
                TypeId ok_type = TypeKind::None;
                TypeId err_type = TypeKind::None;
                if (!parse_type_name(args[0], ok_type, line, column) ||
                    !parse_type_name(args[1], err_type, line, column))
                {
                    return false;
                }
                return intern_result(ok_type, err_type, out, line, column);
            }

            bool intern_optional(TypeId child, TypeId &out, std::uint32_t line, std::uint32_t column)
            {
                std::string key;
                key.push_back(static_cast<char>(child.value & 0xFF));
                key.push_back(static_cast<char>((child.value >> 8) & 0xFF));
                auto found = optional_types.find(key);
                if (found != optional_types.end())
                {
                    out = found->second;
                    return true;
                }
                if (module.types.size() >= kMaxModuleTypes)
                {
                    return error(line, column, "module exceeds 256 types");
                }
                ModuleType desc;
                desc.form = TypeForm::Optional;
                desc.children.push_back(child);
                out = TypeId{static_cast<std::uint16_t>(module.types.size())};
                module.types.push_back(std::move(desc));
                optional_types.emplace(std::move(key), out);
                return true;
            }

            bool intern_tuple(const std::vector<TypeId> &children, TypeId &out, std::uint32_t line,
                              std::uint32_t column)
            {
                if (children.empty() || children.size() > 256)
                {
                    return error(line, column, "tuple length is out of range");
                }
                std::string key;
                for (TypeId child : children)
                {
                    key.push_back(static_cast<char>(child.value & 0xFF));
                    key.push_back(static_cast<char>((child.value >> 8) & 0xFF));
                }
                auto found = tuple_types.find(key);
                if (found != tuple_types.end())
                {
                    out = found->second;
                    return true;
                }
                if (module.types.size() >= kMaxModuleTypes)
                {
                    return error(line, column, "module exceeds 256 types");
                }
                ModuleType desc;
                desc.form = TypeForm::Tuple;
                desc.children = children;
                out = TypeId{static_cast<std::uint16_t>(module.types.size())};
                module.types.push_back(std::move(desc));
                tuple_types.emplace(std::move(key), out);
                return true;
            }

            bool parse_tuple_type(const std::string &name, TypeId &out, std::uint32_t line,
                                  std::uint32_t column)
            {
                if (name == "()")
                {
                    return error(line, column, "() is not a tuple type");
                }
                if (name.size() < 3 || name.front() != '(' || name.back() != ')')
                {
                    return error(line, column, "invalid tuple type '" + name + "'");
                }
                const std::string inner = name.substr(1, name.size() - 2);
                std::vector<std::string> parts;
                std::string piece;
                int depth = 0;
                for (char c : inner)
                {
                    if (c == '(' || c == '<')
                    {
                        ++depth;
                    }
                    else if ((c == ')' || c == '>') && depth > 0)
                    {
                        --depth;
                    }
                    if (c == ',' && depth == 0)
                    {
                        parts.push_back(trim_copy(piece));
                        piece.clear();
                        continue;
                    }
                    piece.push_back(c);
                }
                piece = trim_copy(piece);
                if (!piece.empty())
                {
                    parts.push_back(piece);
                }
                std::vector<TypeId> children;
                for (const std::string &part : parts)
                {
                    if (part.empty())
                    {
                        continue;
                    }
                    TypeId child = TypeKind::None;
                    if (!parse_type_name(part, child, line, column))
                    {
                        return false;
                    }
                    children.push_back(child);
                }
                if (children.empty())
                {
                    return error(line, column, "() is not a tuple type");
                }
                return intern_tuple(children, out, line, column);
            }

            bool parse_type_name(const std::string &name, TypeId &out, std::uint32_t line,
                                 std::uint32_t column)
            {
                if (auto found = type_bindings.find(name); found != type_bindings.end())
                {
                    out = found->second;
                    return true;
                }
                TypeKind primitive = TypeKind::None;
                if (!lucid::parse_type_name(name, primitive))
                {
                    if (name.rfind("Array<", 0) == 0 && !name.empty() && name.back() == '>')
                    {
                        TypeId element = TypeKind::None;
                        if (!parse_type_name(name.substr(6, name.size() - 7), element, line, column))
                        {
                            return false;
                        }
                        return intern_array(element, out, line, column);
                    }
                    if (name.rfind("Map<", 0) == 0 && !name.empty() && name.back() == '>')
                    {
                        const std::string inner = name.substr(4, name.size() - 5);
                        std::string piece;
                        int depth = 0;
                        std::vector<std::string> args;
                        for (char c : inner)
                        {
                            if (c == '(' || c == '<')
                            {
                                ++depth;
                            }
                            else if ((c == ')' || c == '>') && depth > 0)
                            {
                                --depth;
                            }
                            if (c == ',' && depth == 0)
                            {
                                args.push_back(trim_copy(piece));
                                piece.clear();
                                continue;
                            }
                            piece.push_back(c);
                        }
                        args.push_back(trim_copy(piece));
                        if (args.size() != 2 || args[0].empty() || args[1].empty())
                        {
                            return error(line, column, "Map expects two type arguments");
                        }
                        TypeId key_type = TypeKind::None;
                        TypeId value_type = TypeKind::None;
                        if (!parse_type_name(args[0], key_type, line, column) ||
                            !parse_type_name(args[1], value_type, line, column))
                        {
                            return false;
                        }
                        return intern_map(key_type, value_type, out, line, column);
                    }
                    if (!name.empty() && name.back() == '?')
                    {
                        TypeId child = TypeKind::None;
                        if (!parse_type_name(name.substr(0, name.size() - 1), child, line, column))
                        {
                            return false;
                        }
                        return intern_optional(child, out, line, column);
                    }
                    if (name.rfind("Result<", 0) == 0)
                    {
                        return parse_result_type(name, out, line, column);
                    }
                    std::string function_params;
                    std::string function_return;
                    if (split_function_syntax(name, function_params, function_return))
                    {
                        return parse_function_type(function_params, function_return, out, line,
                                                   column);
                    }
                    if (!name.empty() && name.front() == '(')
                    {
                        return parse_tuple_type(name, out, line, column);
                    }
                    if (name.rfind("Handle<", 0) == 0 && !name.empty() && name.back() == '>')
                    {
                        TypeId inner = TypeKind::None;
                        if (!parse_type_name(name.substr(7, name.size() - 8), inner, line, column))
                        {
                            return false;
                        }
                        if (!type_index_valid(module, inner) ||
                            type_form(module, inner) != TypeForm::Handle)
                        {
                            return error(line, column, "Handle<T> requires an extern handle type");
                        }
                        out = inner;
                        return true;
                    }
                    const auto angle = name.find('<');
                    if (angle != std::string::npos && name.back() == '>')
                    {
                        auto definition = generic_structs.find(name.substr(0, angle));
                        if (definition != generic_structs.end())
                        {
                            std::vector<std::string> arguments;
                            std::size_t start = angle + 1;
                            int nesting = 0;
                            for (std::size_t i = start; i + 1 < name.size(); ++i)
                            {
                                const char c = name[i];
                                if (c == '<' || c == '(') ++nesting;
                                else if ((c == '>' && name[i - 1] != '-') || c == ')') --nesting;
                                else if (c == ',' && nesting == 0)
                                {
                                    arguments.push_back(trim_copy(name.substr(start, i - start)));
                                    start = i + 1;
                                }
                            }
                            arguments.push_back(trim_copy(name.substr(start, name.size() - start - 1)));
                            return specialize_struct(*definition->second, arguments, out, line, column);
                        }
                    }
                    auto named = named_types.find(name);
                    if (named == named_types.end())
                    {
                        return error(line, column, "unknown type '" + name + "'");
                    }
                    note_import(name);
                    out = named->second;
                    return true;
                }
                out = primitive;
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
                    TypeId type = TypeKind::None;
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

            const FunctionInfo *specialize_function(const Expr &expr, Stmt &stmt)
            {
                if (expr.children.size() != stmt.params.size())
                {
                    error_expr(expr, "wrong number of arguments for '" + stmt.name + "'");
                    return nullptr;
                }
                TypeBindings bindings;
                if (!expr.type_arguments.empty())
                {
                    if (expr.type_arguments.size() != stmt.type_parameters.size())
                    {
                        error_expr(expr, "wrong number of type arguments for '" + stmt.name + "'");
                        return nullptr;
                    }
                    for (std::size_t i = 0; i < expr.type_arguments.size(); ++i)
                    {
                        TypeId type = kTypeNone;
                        if (!parse_type_name(expr.type_arguments[i], type, expr.line, expr.column))
                            return nullptr;
                        bindings.emplace(stmt.type_parameters[i], type);
                    }
                }
                else
                {
                    for (std::size_t i = 0; i < stmt.params.size(); ++i)
                    {
                        const auto &name = stmt.params[i].type_name;
                        if (std::find(stmt.type_parameters.begin(), stmt.type_parameters.end(), name) ==
                            stmt.type_parameters.end()) continue;
                        const auto type = infer_expr(*expr.children[i]);
                        if (failed) return nullptr;
                        auto [entry, added] = bindings.emplace(name, type);
                        if (!added && entry->second != type)
                        {
                            error_expr(expr, "conflicting inferred types for '" + name + "'");
                            return nullptr;
                        }
                    }
                    if (bindings.size() != stmt.type_parameters.size())
                    {
                        error_expr(expr, "cannot infer all type arguments; use " + stmt.name + "::<...>(...)");
                        return nullptr;
                    }
                }
                const auto name = specialized_name(stmt, bindings);
                if (auto found = function_specializations.find(name); found != function_specializations.end())
                    return &found->second;
                if (function_specializations.size() >= 256)
                {
                    error_expr(expr, "module exceeds 256 generic function specializations");
                    return nullptr;
                }
                FunctionInfo info;
                {
                    BindTypes scope(type_bindings, bindings);
                    if (!parse_signature(stmt, info.sig)) return nullptr;
                }
                info.index = static_cast<std::uint32_t>(module.functions.size());
                Function fn;
                fn.name = name;
                fn.signature = info.sig;
                const bool compiling = current != nullptr;
                module.functions.push_back(std::move(fn));
                if (compiling) current = &module.functions[current_index];
                function_ast.push_back({info.index, &stmt, std::move(bindings)});
                return &function_specializations.emplace(name, std::move(info)).first->second;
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

            void append_constant_key(std::string &key, const ConstantValue &value)
            {
                key.push_back(static_cast<char>(value.type.value & 0xFF));
                key.push_back(static_cast<char>((value.type.value >> 8) & 0xFF));
                if (!is_primitive(value.type))
                {
                    char tag[2];
                    std::memcpy(tag, &value.tag, 2);
                    key.append(tag, 2);
                    key.push_back(static_cast<char>(value.words.size()));
                    for (std::uint64_t word : value.words)
                    {
                        char bytes[8];
                        std::memcpy(bytes, &word, 8);
                        key.append(bytes, 8);
                    }
                    key.push_back(static_cast<char>(std::min<std::size_t>(value.items.size(), 255)));
                    for (const ConstantValue &item : value.items)
                    {
                        append_constant_key(key, item);
                    }
                    return;
                }
                switch (primitive_kind(value.type))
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
            }

            std::uint32_t add_constant(const ConstantValue &value)
            {
                std::string key;
                append_constant_key(key, value);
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
                if (lint_reachable && op == Op::LoadLocal)
                    read_slots.insert(a);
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

            TypeId lookup_name_type(const Expr &expr, std::uint32_t &local_slot,
                                      std::uint32_t &state_index, bool &is_local)
            {
                auto lit = locals.find(expr.text);
                if (lit != locals.end())
                {
                    local_slot = lit->second.slot;
                    is_local = true;
                    auto narrow = narrowed.find(expr.text);
                    if (narrow != narrowed.end() && narrow->second.slot == lit->second.slot)
                    {
                        return narrow->second.inner;
                    }
                    return lit->second.type;
                }
                auto sit = states.find(expr.text);
                if (sit != states.end())
                {
                    note_import(expr.text);
                    state_index = sit->second.index;
                    is_local = false;
                    return sit->second.type;
                }
                auto fit = functions.find(expr.text);
                if (fit != functions.end())
                {
                    note_import(expr.text);
                    is_local = false;
                    state_index = 0xFFFFFFFFu;
                    TypeId type = TypeKind::None;
                    if (!intern_function(fit->second.sig, type, expr.line, expr.column))
                    {
                        return TypeKind::None;
                    }
                    return type;
                }
                error_expr(expr, "unknown name '" + expr.text + "'");
                std::vector<std::string> candidates;
                for (const auto &local : locals)
                {
                    candidates.push_back(local.first);
                }
                for (const auto &fn : functions)
                {
                    candidates.push_back(fn.first);
                }
                for (const auto &state : states)
                {
                    candidates.push_back(state.first);
                }
                for (const auto &type : named_types)
                {
                    candidates.push_back(type.first);
                }
                const std::string near = closest_name(expr.text, candidates);
                if (!near.empty())
                {
                    suggest(expr.start, expr.end, near,
                            "Did you mean '" + near + "'?");
                }
                return TypeKind::None;
            }

            bool check_assignable(TypeId actual, TypeId expected, const Expr &expr)
            {
                if (actual == expected)
                {
                    return true;
                }
                if (is_subclass(module, actual, expected))
                {
                    return true;
                }
                if (expected == TypeKind::Float && actual == TypeKind::Int && is_int_literal(expr))
                {
                    return true;
                }
                if (is_optional_type(actual) && optional_inner(actual) == expected)
                {
                    error_expr(expr, "expected " + format_type(expected) +
                                         " but expression has type " + format_type(actual));
                    if (fresh_error)
                    {
                        diag.code = "unchecked-optional";
                        suggest(expr.end, expr.end, "!",
                                "An optional must be tested or unwrapped with '!'.");
                    }
                    return false;
                }
                error_expr(expr, "expected " + format_type(expected) +
                                     " but expression has type " + format_type(actual));
                if (!fresh_error)
                {
                    return false;
                }
                if ((expected == TypeKind::Int && actual == TypeKind::Float) ||
                    (expected == TypeKind::Float && actual == TypeKind::Int))
                {
                    diag.code = "int-float-mix";
                    std::string replacement;
                    if (expected == TypeKind::Float && expr.kind == ExprKind::IntLiteral)
                    {
                        replacement = std::to_string(expr.int_value) + ".0";
                    }
                    suggest(expr.start, expr.end, replacement,
                            "Int and Float do not mix. Write a literal of the expected type.");
                }
                else if (expected == TypeKind::Bool && actual != TypeKind::Bool)
                {
                    diag.code = "condition-not-bool";
                    suggest(0, 0, {}, "Conditions must be Bool.");
                }
                return false;
            }

            bool class_field(TypeId type, const std::string &name, std::uint16_t &slot,
                             TypeId &field_type, TypeId &declaring)
            {
                if (!is_class_type(module, type))
                {
                    return false;
                }
                const ModuleType &desc = module.types[type.value];
                for (std::size_t i = 0; i < desc.fields.size(); ++i)
                {
                    if (desc.fields[i].name == name)
                    {
                        slot = static_cast<std::uint16_t>(i);
                        field_type = desc.fields[i].type;
                        declaring = type;
                        TypeId cursor = type;
                        while (is_class_type(module, cursor))
                        {
                            const ModuleType &current_desc = module.types[cursor.value];
                            std::size_t inherited = current_desc.base == 0xFFFF
                                                        ? 0
                                                        : module.types[current_desc.base].fields.size();
                            if (i >= inherited)
                            {
                                declaring = cursor;
                                break;
                            }
                            cursor = TypeId{current_desc.base};
                        }
                        return true;
                    }
                }
                return false;
            }

            bool can_access_field(TypeId declaring)
            {
                return in_method && is_subclass(module, method_class, declaring);
            }

            int method_slot(TypeId type, const std::string &name)
            {
                if (!is_class_type(module, type))
                {
                    return -1;
                }
                const ModuleType &desc = module.types[type.value];
                for (std::size_t i = 0; i < desc.members.size(); ++i)
                {
                    if (desc.members[i] == name)
                    {
                        return static_cast<int>(i);
                    }
                }
                return -1;
            }

            bool type_contains_runtime_only_value(TypeId type, int depth = 0)
            {
                if (depth > 32) return true;
                if (!type_index_valid(module, type))
                {
                    return false;
                }
                const ModuleType &desc = module.types[type.value];
                if (desc.form == TypeForm::Class || desc.form == TypeForm::Variant)
                {
                    return true;
                }
                if (desc.form == TypeForm::Function)
                {
                    return false;
                }
                for (TypeId child : desc.children)
                {
                    if (type_contains_runtime_only_value(child, depth + 1))
                    {
                        return true;
                    }
                }
                if (desc.form == TypeForm::Struct)
                {
                    for (const StructFieldDesc &field : desc.fields)
                    {
                        if (type_contains_runtime_only_value(field.type, depth + 1))
                        {
                            return true;
                        }
                    }
                }
                return false;
            }

            TypeId infer_method_call(const Expr &expr, const Expr &member, TypeId receiver)
            {
                bool is_super = member.children.size() == 1 &&
                                member.children[0]->kind == ExprKind::Call &&
                                member.children[0]->text == "super";
                if (member.text == "init" && !is_super)
                {
                    error_expr(expr, "init cannot be called directly");
                    return TypeKind::None;
                }
                int slot = method_slot(receiver, member.text);
                if (slot < 0)
                {
                    error_expr(expr, "class '" + module.types[receiver.value].name +
                                         "' has no method '" + member.text + "'");
                    return TypeKind::None;
                }
                const Function &method =
                    module.functions[module.types[receiver.value].methods[static_cast<std::size_t>(slot)]];
                const FunctionSig sig = method.signature;
                std::size_t user = sig.params.size() - 1;
                std::size_t argc = expr.children.size() - 1;
                if (argc > user)
                {
                    error_expr(expr, "method '" + member.text + "' expects " + std::to_string(user) +
                                         " arguments");
                    return TypeKind::None;
                }
                const FunctionInfo *info = function_details(method);
                for (std::size_t i = 0; i < user; ++i)
                {
                    bool provided = i < argc;
                    if (!provided)
                    {
                        if (!info || info->has_default.size() <= i + 1 || !info->has_default[i + 1])
                        {
                            error_expr(expr, "method '" + member.text + "' expects " +
                                                 std::to_string(user) + " arguments");
                            return TypeKind::None;
                        }
                        continue;
                    }
                    TypeId actual = infer_expr(*expr.children[i + 1], true, sig.params[i + 1]);
                    if (failed || !check_assignable(actual, sig.params[i + 1], *expr.children[i + 1]))
                    {
                        return TypeKind::None;
                    }
                }
                if (is_super && member.text == "init")
                {
                    self_ready = true;
                }
                else if (is_super && !self_ready)
                {
                    error_expr(expr, "init must call super().init before using self");
                    return TypeKind::None;
                }
                return sig.ret;
            }

            bool bind_user_args(const Function &method, const Expr &expr,
                                const std::vector<Expr *> &args, bool emit_code)
            {
                const FunctionSig sig = method.signature;
                if (sig.params.empty())
                {
                    error_expr(expr, "method is missing its receiver");
                    return false;
                }
                std::size_t user = sig.params.size() - 1;
                if (args.size() > user)
                {
                    error_expr(expr, "too many arguments");
                    return false;
                }
                const FunctionInfo *info = function_details(method);
                for (std::size_t i = 0; i < user; ++i)
                {
                    if (i < args.size())
                    {
                        Expr &arg = *args[i];
                        if (emit_code)
                        {
                            compile_expr(arg, true, sig.params[i + 1]);
                        }
                        else
                        {
                            TypeId actual = infer_expr(arg, true, sig.params[i + 1]);
                            if (failed || !check_assignable(actual, sig.params[i + 1], arg))
                            {
                                return false;
                            }
                        }
                    }
                    else if (!info || info->has_default.size() <= i + 1 || !info->has_default[i + 1])
                    {
                        error_expr(expr, "missing argument");
                        return false;
                    }
                    else if (emit_code)
                    {
                        emit(Op::PushConst, 0, 0, info->default_const[i + 1], expr.line,
                             expr.column);
                    }
                }
                return !failed;
            }

            std::vector<Expr *> call_args(Expr &expr, bool skip_first)
            {
                std::vector<Expr *> args;
                for (std::size_t i = skip_first ? 1 : 0; i < expr.children.size(); ++i)
                {
                    args.push_back(expr.children[i].get());
                }
                return args;
            }

            TypeId infer_class_constructor(const Expr &expr, const ClassInfo &info,
                                           bool skip_first = false)
            {
                const std::size_t begin = skip_first ? 1 : 0;
                if (info.init_function == 0xFFFFFFFFu)
                {
                    if (expr.children.size() > begin)
                    {
                        error_expr(expr, "class '" + module.types[info.type.value].name +
                                             "' takes no constructor arguments");
                        return TypeKind::None;
                    }
                    return info.type;
                }
                const Function &method = module.functions[info.init_function];
                Expr &mutable_expr = const_cast<Expr &>(expr);
                if (!bind_user_args(method, expr, call_args(mutable_expr, skip_first), false))
                {
                    return TypeKind::None;
                }
                return info.type;
            }

            void compile_class_constructor(Expr &expr, const ClassInfo &info, bool skip_first = false)
            {
                emit(Op::NewObject, 0, 0, info.type.value, expr.line, expr.column);
                if (info.init_function == 0xFFFFFFFFu)
                {
                    return;
                }
                emit(Op::Dup, 0, 0, 0, expr.line, expr.column);
                const Function &method = module.functions[info.init_function];
                if (!bind_user_args(method, expr, call_args(expr, skip_first), true))
                {
                    return;
                }
                emit(Op::Call, 0, 0, info.init_function, expr.line, expr.column);
                emit(Op::Pop, 0, 0, 0, expr.line, expr.column);
            }

            void compile_method_call(Expr &expr, const Expr &member, TypeId receiver)
            {
                bool is_super = member.children.size() == 1 &&
                                member.children[0]->kind == ExprKind::Call &&
                                member.children[0]->text == "super";
                int slot = method_slot(receiver, member.text);
                if (slot < 0)
                {
                    return;
                }
                const ModuleType &desc = module.types[receiver.value];
                const auto method_index = desc.methods[static_cast<std::size_t>(slot)];
                if (is_super)
                {
                    emit(Op::LoadLocal, 0, 0, 0, expr.line, expr.column);
                }
                else
                {
                    compile_expr(*member.children[0], true, receiver);
                }
                if (!bind_user_args(module.functions[method_index], expr, call_args(expr, true), true))
                {
                    return;
                }
                if (is_super)
                {
                    emit(Op::Call, 0, 0, method_index, expr.line, expr.column);
                }
                else
                {
                    emit(Op::CallMethod, 0, static_cast<std::uint16_t>(receiver.value),
                         static_cast<std::uint32_t>(slot), expr.line, expr.column);
                }
            }

            bool struct_constructor(const Expr &expr, TypeId &out)
            {
                auto it = named_types.find(expr.text);
                if (it == named_types.end() ||
                    type_form(module, it->second) != TypeForm::Struct)
                {
                    return false;
                }
                note_import(expr.text);
                out = it->second;
                const ModuleType &desc = module.types[out.value];
                if (expr.children.size() != desc.fields.size())
                {
                    error_expr(expr, "struct '" + desc.name + "' expects " +
                                         std::to_string(desc.fields.size()) + " arguments");
                    return true;
                }
                for (std::size_t i = 0; i < expr.children.size(); ++i)
                {
                    TypeId actual = infer_expr(*expr.children[i], true, desc.fields[i].type);
                    if (failed)
                    {
                        return true;
                    }
                    if (!check_assignable(actual, desc.fields[i].type, *expr.children[i]))
                    {
                        return true;
                    }
                }
                return true;
            }

            bool is_enum(TypeId type) const
            {
                const auto form = type_form(module, type);
                return form == TypeForm::Enum || form == TypeForm::Variant;
            }

            TypeId enum_payload(TypeId type, std::uint16_t member) const
            {
                const auto &desc = module.types[type.value];
                return desc.form == TypeForm::Variant ? desc.children[member] : kTypeNone;
            }

            bool enum_member(const Expr &base, const std::string &member, TypeId &type,
                             std::uint16_t &ordinal)
            {
                if (base.kind != ExprKind::Name || locals.find(base.text) != locals.end() ||
                    states.find(base.text) != states.end())
                {
                    return false;
                }
                auto it = named_types.find(base.text);
                if (it == named_types.end() || !is_enum(it->second))
                {
                    return false;
                }
                type = it->second;
                note_import(base.text);
                const ModuleType &desc = module.types[type.value];
                for (std::size_t i = 0; i < desc.members.size(); ++i)
                {
                    if (desc.members[i] == member)
                    {
                        ordinal = static_cast<std::uint16_t>(i);
                        return true;
                    }
                }
                error_expr(base, "enum '" + desc.name + "' has no member '" + member + "'");
                return false;
            }

            bool struct_field(TypeId base, const std::string &name, std::uint16_t &index,
                              TypeId &field_type) const
            {
                if (!type_index_valid(module, base) ||
                    type_form(module, base) != TypeForm::Struct)
                {
                    return false;
                }
                const ModuleType &desc = module.types[base.value];
                for (std::size_t i = 0; i < desc.fields.size(); ++i)
                {
                    if (desc.fields[i].name == name)
                    {
                        index = static_cast<std::uint16_t>(i);
                        field_type = desc.fields[i].type;
                        return true;
                    }
                }
                return false;
            }

            TypeId infer_tuple(const Expr &expr)
            {
                if (expr.children.empty())
                {
                    error_expr(expr, "() is not a tuple");
                    return TypeKind::None;
                }
                std::vector<TypeId> children;
                children.reserve(expr.children.size());
                for (const ExprPtr &child : expr.children)
                {
                    TypeId child_type = infer_expr(*child);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    children.push_back(child_type);
                }
                TypeId type = TypeKind::None;
                if (!intern_tuple(children, type, expr.line, expr.column))
                {
                    return TypeKind::None;
                }
                return type;
            }

            const FunctionInfo *function_details(const Function &fn) const
            {
                if (module.functions.empty())
                {
                    return nullptr;
                }
                const Function *data = module.functions.data();
                if (&fn < data || &fn >= data + module.functions.size())
                {
                    return nullptr;
                }
                auto it = function_info.find(static_cast<std::uint32_t>(&fn - data));
                if (it == function_info.end())
                {
                    return nullptr;
                }
                return &it->second;
            }

            bool state_namespace_hidden() const
            {
                return visible_modules.find("state") != visible_modules.end() ||
                       locals.find("state") != locals.end() ||
                       functions.find("state") != functions.end() ||
                       states.find("state") != states.end() ||
                       imports.find("state") != imports.end() ||
                       named_types.find("state") != named_types.end();
            }

            int resolve_state_member(const Expr &expr, StateInfo &info)
            {
                if (expr.kind != ExprKind::Member || expr.children.size() != 1)
                {
                    return 0;
                }
                const Expr &base = *expr.children[0];
                if (base.kind == ExprKind::Name && base.text == "state" && !state_namespace_hidden())
                {
                    auto it = states.find(expr.text);
                    if (it == states.end())
                    {
                        error_expr(expr, "unknown state field '" + expr.text + "'");
                        return -1;
                    }
                    info = it->second;
                    return 1;
                }
                if (base.kind == ExprKind::Member && base.text == "state" &&
                    base.children.size() == 1 && base.children[0]->kind == ExprKind::Name &&
                    module_visible(base.children[0]->text))
                {
                    const std::string &mod = base.children[0]->text;
                    auto unit = unit_exports.find(visible_modules.at(mod));
                    if (unit == unit_exports.end())
                    {
                        error_expr(expr, "unknown module '" + mod + "'");
                        return -1;
                    }
                    auto it = unit->second.states.find(expr.text);
                    if (it == unit->second.states.end())
                    {
                        error_expr(expr, "module '" + mod + "' has no state field '" + expr.text +
                                             "'");
                        return -1;
                    }
                    info = it->second;
                    return 1;
                }
                return 0;
            }

            bool module_visible(const std::string &name)
            {
                if (locals.count(name) || !visible_modules.count(name)) return false;
                note_import(name);
                return true;
            }

            bool module_member_base(const Expr &member, std::string &mod)
            {
                if (member.children.size() != 1 || member.children[0]->kind != ExprKind::Name)
                {
                    return false;
                }
                if (!module_visible(member.children[0]->text))
                {
                    return false;
                }
                mod = member.children[0]->text;
                return true;
            }

            bool bind_direct_call(const Expr &expr, const FunctionInfo &info,
                                  const std::string &label, std::size_t begin, bool emit_code)
            {
                if (expr.children.size() < begin)
                {
                    error_expr(expr, "invalid call");
                    return false;
                }
                const std::size_t nargs = expr.children.size() - begin;
                if (nargs > info.sig.params.size())
                {
                    error_expr(expr, "function '" + label + "' expects " +
                                         std::to_string(info.sig.params.size()) + " arguments");
                    return false;
                }
                for (std::size_t i = nargs; i < info.sig.params.size(); ++i)
                {
                    if (info.has_default.size() <= i || !info.has_default[i])
                    {
                        error_expr(expr, "function '" + label + "' expects " +
                                             std::to_string(info.sig.params.size()) + " arguments");
                        return false;
                    }
                }
                for (std::size_t i = 0; i < nargs; ++i)
                {
                    Expr &arg = *const_cast<Expr *>(expr.children[begin + i].get());
                    TypeId actual = infer_expr(arg, true, info.sig.params[i]);
                    if (failed || !check_assignable(actual, info.sig.params[i], arg))
                    {
                        return false;
                    }
                    if (emit_code)
                    {
                        compile_expr(arg, true, info.sig.params[i]);
                        if (failed)
                        {
                            return false;
                        }
                    }
                }
                if (emit_code)
                {
                    for (std::size_t i = nargs; i < info.sig.params.size(); ++i)
                    {
                        emit(Op::PushConst, 0, 0, info.default_const[i], expr.line, expr.column);
                    }
                    emit(Op::Call, 0, 0, info.index, expr.line, expr.column);
                }
                return true;
            }

            bool bind_struct_call(const Expr &expr, TypeId type, std::size_t begin, bool emit_code)
            {
                const ModuleType &desc = module.types[type.value];
                if (expr.children.size() < begin || expr.children.size() - begin != desc.fields.size())
                {
                    error_expr(expr, "struct '" + desc.name + "' expects " +
                                         std::to_string(desc.fields.size()) + " arguments");
                    return false;
                }
                for (std::size_t i = 0; i < desc.fields.size(); ++i)
                {
                    Expr &arg = *const_cast<Expr *>(expr.children[begin + i].get());
                    TypeId actual = infer_expr(arg, true, desc.fields[i].type);
                    if (failed || !check_assignable(actual, desc.fields[i].type, arg))
                    {
                        return false;
                    }
                    if (emit_code)
                    {
                        compile_expr(arg, true, desc.fields[i].type);
                        if (failed)
                        {
                            return false;
                        }
                    }
                }
                if (emit_code)
                {
                    emit(Op::NewStruct, 0, 0, type.value, expr.line, expr.column);
                }
                return true;
            }

            TypeId infer_module_call(const Expr &expr, const Expr &member, const std::string &mod)
            {
                auto unit = unit_exports.find(visible_modules.at(mod));
                if (unit == unit_exports.end())
                {
                    error_expr(expr, "unknown module '" + mod + "'");
                    return TypeKind::None;
                }
                auto fn = unit->second.functions.find(member.text);
                if (fn != unit->second.functions.end())
                {
                    if (!bind_direct_call(expr, fn->second, mod + "." + member.text, 1, false))
                    {
                        return TypeKind::None;
                    }
                    return fn->second.sig.ret;
                }
                auto klass = classes.find(mod + "." + member.text);
                if (klass != classes.end())
                {
                    return infer_class_constructor(expr, klass->second, true);
                }
                auto named = named_types.find(mod + "." + member.text);
                if (named != named_types.end() &&
                    type_form(module, named->second) == TypeForm::Struct)
                {
                    if (!bind_struct_call(expr, named->second, 1, false))
                    {
                        return TypeKind::None;
                    }
                    return named->second;
                }
                error_expr(expr, "module '" + mod + "' has no member '" + member.text + "'");
                return TypeKind::None;
            }

            void compile_module_call(Expr &expr, const Expr &member, const std::string &mod)
            {
                auto unit = unit_exports.find(visible_modules.at(mod));
                if (unit == unit_exports.end())
                {
                    return;
                }
                auto fn = unit->second.functions.find(member.text);
                if (fn != unit->second.functions.end())
                {
                    bind_direct_call(expr, fn->second, mod + "." + member.text, 1, true);
                    return;
                }
                auto klass = classes.find(mod + "." + member.text);
                if (klass != classes.end())
                {
                    compile_class_constructor(expr, klass->second, true);
                    return;
                }
                auto named = named_types.find(mod + "." + member.text);
                if (named != named_types.end() &&
                    type_form(module, named->second) == TypeForm::Struct)
                {
                    bind_struct_call(expr, named->second, 1, true);
                }
            }

            bool resolve_qualified_enum(const Expr &expr, TypeId &type, std::uint16_t &ordinal)
            {
                if (expr.children.size() != 1)
                {
                    return false;
                }
                const Expr &mid = *expr.children[0];
                if (mid.kind != ExprKind::Member || mid.text == "state" || mid.children.size() != 1 ||
                    mid.children[0]->kind != ExprKind::Name)
                {
                    return false;
                }
                const std::string &mod = mid.children[0]->text;
                if (!module_visible(mod))
                {
                    return false;
                }
                auto named = named_types.find(mod + "." + mid.text);
                if (named == named_types.end() || !is_enum(named->second))
                {
                    return false;
                }
                type = named->second;
                const ModuleType &desc = module.types[type.value];
                for (std::size_t i = 0; i < desc.members.size(); ++i)
                {
                    if (desc.members[i] == expr.text)
                    {
                        ordinal = static_cast<std::uint16_t>(i);
                        return true;
                    }
                }
                error_expr(expr, "enum '" + desc.name + "' has no member '" + expr.text + "'");
                return false;
            }

            bool enum_pattern(const Expr &expr, TypeId &type, std::uint16_t &ordinal)
            {
                return expr.kind == ExprKind::Member && expr.children.size() == 1 &&
                       (enum_member(*expr.children[0], expr.text, type, ordinal) ||
                        (!failed && resolve_qualified_enum(expr, type, ordinal)));
            }

            bool bind_variant_call(const Expr &expr, TypeId &type, std::uint16_t &ordinal)
            {
                if (!enum_pattern(*expr.children[0], type, ordinal)) return false;
                const TypeId payload = enum_payload(type, ordinal);
                if (payload == kTypeNone || expr.children.size() != 2)
                    return error_expr(expr, payload == kTypeNone ? "enum member has no constructor arguments"
                                                                 : "enum variant expects one payload argument");
                const TypeId actual = infer_expr(*expr.children[1], true, payload);
                return !failed && check_assignable(actual, payload, *expr.children[1]);
            }

            bool imported_function_value(const Expr &expr, FunctionInfo &info, TypeId &type)
            {
                std::string mod;
                if (!module_member_base(expr, mod))
                {
                    return false;
                }
                auto unit = unit_exports.find(visible_modules.at(mod));
                if (unit == unit_exports.end())
                {
                    error_expr(expr, "unknown module '" + mod + "'");
                    return false;
                }
                auto fn = unit->second.functions.find(expr.text);
                if (fn == unit->second.functions.end())
                {
                    error_expr(expr, "module '" + mod + "' has no member '" + expr.text + "'");
                    return false;
                }
                info = fn->second;
                if (!intern_function(info.sig, type, expr.line, expr.column))
                {
                    return false;
                }
                return true;
            }

            TypeId infer_member(const Expr &expr)
            {
                if (expr.children.size() != 1)
                {
                    error_expr(expr, "invalid member access");
                    return TypeKind::None;
                }
                const Expr &base = *expr.children[0];
                std::uint16_t ordinal = 0;
                TypeId enum_type = TypeKind::None;
                if (enum_member(base, expr.text, enum_type, ordinal))
                {
                    if (enum_payload(enum_type, ordinal) != kTypeNone)
                        error_expr(expr, "enum variant requires a payload argument");
                    return enum_type;
                }
                if (failed)
                {
                    return TypeKind::None;
                }
                StateInfo state_info;
                const int state_path = resolve_state_member(expr, state_info);
                if (state_path < 0)
                {
                    return TypeKind::None;
                }
                if (state_path > 0)
                {
                    return state_info.type;
                }
                if (resolve_qualified_enum(expr, enum_type, ordinal))
                {
                    if (enum_payload(enum_type, ordinal) != kTypeNone)
                        error_expr(expr, "enum variant requires a payload argument");
                    return enum_type;
                }
                if (failed)
                {
                    return TypeKind::None;
                }
                FunctionInfo imported;
                TypeId imported_type = TypeKind::None;
                std::string imported_module;
                if (module_member_base(expr, imported_module))
                {
                    if (!imported_function_value(expr, imported, imported_type))
                    {
                        return TypeKind::None;
                    }
                    return imported_type;
                }
                TypeId base_type = infer_expr(base);
                if (failed)
                {
                    return TypeKind::None;
                }
                std::uint16_t index = 0;
                TypeId field_type = TypeKind::None;
                if (type_index_valid(module, base_type) &&
                    type_form(module, base_type) == TypeForm::Struct)
                {
                    if (!struct_field(base_type, expr.text, index, field_type))
                    {
                        error_expr(expr, "struct '" + module.types[base_type.value].name +
                                             "' has no field '" + expr.text + "'");
                        return TypeKind::None;
                    }
                    return field_type;
                }
                if (is_class_type(module, base_type))
                {
                    std::uint16_t slot = 0;
                    TypeId declaring = TypeKind::None;
                    if (!class_field(base_type, expr.text, slot, field_type, declaring))
                    {
                        error_expr(expr, "class '" + module.types[base_type.value].name +
                                             "' has no field '" + expr.text + "'");
                        return TypeKind::None;
                    }
                    if (!can_access_field(declaring))
                    {
                        error_expr(expr, "field '" + expr.text + "' is private");
                        return TypeKind::None;
                    }
                    return field_type;
                }
                error_expr(expr, "member access is not available for this type yet");
                return TypeKind::None;
            }

            void compile_member(Expr &expr)
            {
                Expr &base = *expr.children[0];
                std::uint16_t ordinal = 0;
                TypeId enum_type = TypeKind::None;
                if (enum_member(base, expr.text, enum_type, ordinal))
                {
                    emit(type_form(module, enum_type) == TypeForm::Variant ? Op::MakeVariant : Op::MakeEnum,
                         0, ordinal, enum_type.value, expr.line, expr.column);
                    return;
                }
                if (failed)
                {
                    return;
                }
                StateInfo state_info;
                const int state_path = resolve_state_member(expr, state_info);
                if (state_path < 0)
                {
                    return;
                }
                if (state_path > 0)
                {
                    emit(Op::LoadState, 0, static_cast<std::uint16_t>(state_info.index), 0, expr.line,
                         expr.column);
                    return;
                }
                if (resolve_qualified_enum(expr, enum_type, ordinal))
                {
                    emit(type_form(module, enum_type) == TypeForm::Variant ? Op::MakeVariant : Op::MakeEnum,
                         0, ordinal, enum_type.value, expr.line, expr.column);
                    return;
                }
                if (failed)
                {
                    return;
                }
                FunctionInfo imported;
                TypeId imported_type = TypeKind::None;
                std::string imported_module;
                if (module_member_base(expr, imported_module))
                {
                    if (!imported_function_value(expr, imported, imported_type))
                    {
                        return;
                    }
                    emit(Op::NewClosure, 0, static_cast<std::uint16_t>(imported_type.value),
                         imported.index, expr.line, expr.column);
                    return;
                }
                TypeId base_type = infer_expr(base);
                std::uint16_t index = 0;
                TypeId field_type = TypeKind::None;
                if (is_class_type(module, base_type))
                {
                    TypeId declaring = TypeKind::None;
                    if (!class_field(base_type, expr.text, index, field_type, declaring))
                    {
                        return;
                    }
                    compile_expr(base, true, base_type);
                    emit(Op::GetObjectField, 0, index, base_type.value, expr.line, expr.column);
                    return;
                }
                if (!struct_field(base_type, expr.text, index, field_type))
                {
                    return;
                }
                compile_expr(base, true, base_type);
                emit(Op::GetField, 0, index, base_type.value, expr.line, expr.column);
            }

            bool is_float_operand(const Expr &expr)
            {
                TypeId type = infer_expr(expr);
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

            TypeId infer_constructor(const Expr &expr, bool has_expected, TypeId expected)
            {
                TypeId payload = TypeKind::None;
                if (expr.text == "Some")
                {
                    if (!has_expected || !is_optional_type(expected))
                    {
                        error_expr(expr, "Some requires an expected optional type");
                        return TypeKind::None;
                    }
                    payload = optional_inner(expected);
                }
                else if (!has_expected || !is_result_type(expected))
                {
                    error_expr(expr, expr.text + " requires an expected Result type");
                    return TypeKind::None;
                }
                else
                {
                    payload = expr.text == "Ok" ? result_ok(expected) : result_err(expected);
                }
                if (expr.children.size() != 1)
                {
                    error_expr(expr, expr.text + " expects 1 argument");
                    return TypeKind::None;
                }
                TypeId inner = payload;
                TypeId actual = infer_expr(*expr.children[0], true, inner);
                if (failed)
                {
                    return TypeKind::None;
                }
                if (!check_assignable(actual, inner, *expr.children[0]))
                {
                    return TypeKind::None;
                }
                return expected;
            }

            TypeId infer_expr(const Expr &expr, bool has_expected = false,
                              TypeId expected = kTypeNone)
            {
                TypeId type = infer_expr_impl(expr, has_expected, expected);
                if (expression_types && !failed)
                {
                    (*expression_types)[&expr] = type;
                }
                return type;
            }

            TypeId infer_expr_impl(const Expr &expr, bool has_expected, TypeId expected)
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
                    if (has_expected && is_optional_type(expected))
                    {
                        return expected;
                    }
                    return TypeKind::None;
                case ExprKind::StringLiteral:
                    return TypeKind::String;
                case ExprKind::TupleLiteral:
                    return infer_tuple(expr);
                case ExprKind::ArrayLiteral:
                {
                    if (expr.children.empty())
                    {
                        if (!has_expected || !is_array_type(expected))
                        {
                            error_expr(expr, "empty array literal needs an expected array type");
                            return TypeKind::None;
                        }
                        return expected;
                    }
                    TypeId element = TypeKind::None;
                    if (has_expected && is_array_type(expected))
                    {
                        element = array_element(expected);
                    }
                    TypeId first = infer_expr(*expr.children[0], element != TypeKind::None, element);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    if (element == TypeKind::None)
                    {
                        element = first;
                    }
                    for (std::size_t i = 0; i < expr.children.size(); ++i)
                    {
                        TypeId actual = i == 0 ? first
                                               : infer_expr(*expr.children[i], true, element);
                        if (failed)
                        {
                            return TypeKind::None;
                        }
                        if (!check_assignable(actual, element, *expr.children[i]))
                        {
                            return TypeKind::None;
                        }
                    }
                    TypeId array = TypeKind::None;
                    if (!intern_array(element, array, expr.line, expr.column))
                    {
                        return TypeKind::None;
                    }
                    if (has_expected && expected != array &&
                        !check_assignable(array, expected, expr))
                    {
                        return TypeKind::None;
                    }
                    return array;
                }
                case ExprKind::Member:
                    return infer_member(expr);
                case ExprKind::Index:
                {
                    if (expr.children.size() != 2)
                    {
                        error_expr(expr, "indexing requires a collection and an index");
                        return TypeKind::None;
                    }
                    TypeId base = infer_expr(*expr.children[0]);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    if (is_array_type(base))
                    {
                        TypeId index = infer_expr(*expr.children[1], true, TypeKind::Int);
                        if (failed || !check_assignable(index, TypeKind::Int, *expr.children[1]))
                        {
                            return TypeKind::None;
                        }
                        return array_element(base);
                    }
                    if (is_map_type(base))
                    {
                        TypeId key = map_key(base);
                        TypeId actual = infer_expr(*expr.children[1], true, key);
                        if (failed || !check_assignable(actual, key, *expr.children[1]))
                        {
                            return TypeKind::None;
                        }
                        return map_value(base);
                    }
                    if (base == TypeKind::String)
                    {
                        TypeId index = infer_expr(*expr.children[1], true, TypeKind::Int);
                        if (failed || !check_assignable(index, TypeKind::Int, *expr.children[1]))
                        {
                            return TypeKind::None;
                        }
                        return TypeKind::String;
                    }
                    error_expr(expr, "indexing requires an array, map, or string");
                    return TypeKind::None;
                }
                case ExprKind::PostfixUnary:
                {
                    if (expr.text == "!")
                    {
                        if (expr.children.size() != 1)
                        {
                            error_expr(expr, "invalid postfix expression");
                            return TypeKind::None;
                        }
                        TypeId operand = infer_expr(*expr.children[0]);
                        if (failed)
                        {
                            return TypeKind::None;
                        }
                        if (is_optional_type(operand))
                        {
                            return optional_inner(operand);
                        }
                        if (is_result_type(operand))
                        {
                            return result_ok(operand);
                        }
                        error_expr(expr, "postfix '!' requires an optional or Result value");
                        return TypeKind::None;
                    }
                    if (expr.children.size() != 1)
                    {
                        error_expr(expr, "invalid postfix expression");
                        return TypeKind::None;
                    }
                    TypeId operand = infer_expr(*expr.children[0]);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    if (!is_result_type(operand))
                    {
                        error_expr(expr, "postfix '?' requires a Result value");
                        return TypeKind::None;
                    }
                    if (!is_result_type(current_return) ||
                        result_err(current_return) != result_err(operand))
                    {
                        error_expr(expr, "postfix '?' requires the enclosing function to return "
                                         "Result<_, E> with the same error type");
                        return TypeKind::None;
                    }
                    return result_ok(operand);
                }
                case ExprKind::Group:
                    if (expr.children.size() != 1)
                    {
                        error_expr(expr, "invalid grouped expression");
                        return TypeKind::None;
                    }
                    return infer_expr(*expr.children[0]);
                case ExprKind::Lambda:
                    return infer_lambda(expr, has_expected, expected);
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
                    TypeId operand = infer_expr(*expr.children[0]);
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
                        if (!is_array_type(operand) && !is_map_type(operand) &&
                            operand != TypeKind::String)
                        {
                            error_expr(expr, "'#' requires an array, map, or string");
                            return TypeKind::None;
                        }
                        return TypeKind::Int;
                    }
                    error_expr(expr, "unknown unary operator");
                    return TypeKind::None;
                }
                case ExprKind::Binary:
                {
                    const std::string &op = expr.text;
                    if (op == "is None" || op == "is not None")
                    {
                        if (expr.children.size() != 1)
                        {
                            error_expr(expr, "invalid 'is None' expression");
                            return TypeKind::None;
                        }
                        TypeId operand = infer_expr(*expr.children[0]);
                        if (failed)
                        {
                            return TypeKind::None;
                        }
                        if (!is_optional_type(operand))
                        {
                            error_expr(expr, "'is None' requires an optional value");
                            return TypeKind::None;
                        }
                        return TypeKind::Bool;
                    }
                    if (expr.children.size() != 2)
                    {
                        error_expr(expr, "invalid binary expression");
                        return TypeKind::None;
                    }
                    Expr &left = *expr.children[0];
                    Expr &right = *expr.children[1];
                    if (op == "??")
                    {
                        if (expr.children.size() != 2)
                        {
                            error_expr(expr, "invalid binary expression");
                            return TypeKind::None;
                        }
                        TypeId left_type = infer_expr(*expr.children[0]);
                        if (failed)
                        {
                            return TypeKind::None;
                        }
                        if (!is_optional_type(left_type))
                        {
                            error_expr(expr, "the '??' operator requires an optional value");
                            return TypeKind::None;
                        }
                        TypeId inner = optional_inner(left_type);
                        TypeId right_type = infer_expr(*expr.children[1], true, inner);
                        if (failed)
                        {
                            return TypeKind::None;
                        }
                        if (!check_assignable(right_type, inner, *expr.children[1]))
                        {
                            return TypeKind::None;
                        }
                        return inner;
                    }
                    if (op == "and" || op == "or")
                    {
                        TypeId lt = infer_expr(left);
                        TypeId rt = infer_expr(right);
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
                    TypeId lt = infer_expr(left);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    TypeId rt = infer_expr(right);
                    if (failed)
                    {
                        return TypeKind::None;
                    }
                    if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" ||
                        op == ">=")
                    {
                        bool ordering = op != "==" && op != "!=";
                        TypeId operand = TypeKind::None;
                        if (lt == rt && is_composite(lt))
                        {
                            if (ordering)
                            {
                                TypeForm form = type_form(module, lt);
                                const char *kind = form == TypeForm::Enum       ? "enum"
                                                    : form == TypeForm::Struct    ? "struct"
                                                    : form == TypeForm::Tuple     ? "tuple"
                                                    : form == TypeForm::Optional  ? "optional"
                                                    : form == TypeForm::Result    ? "result"
                                                    : form == TypeForm::Handle    ? "handle"
                                                                                  : "value";
                                error_expr(expr, std::string(kind) +
                                                     " values only support == and !=");
                                return TypeKind::None;
                            }
                            return TypeKind::Bool;
                        }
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
                                                 format_type(lt) + " and " + format_type(rt));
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
                    if (auto generic = generic_functions.find(expr.text);
                        generic != generic_functions.end() && !locals.count(expr.text))
                    {
                        const auto *info = specialize_function(expr, *generic->second);
                        if (!info || !bind_direct_call(expr, *info, expr.text, 0, false))
                            return kTypeNone;
                        return info->sig.ret;
                    }
                    if (!expr.type_arguments.empty())
                    {
                        auto generic = generic_structs.find(expr.text);
                        if (generic == generic_structs.end())
                        {
                            error_expr(expr, "'" + expr.text + "' is not a generic function or struct");
                            return kTypeNone;
                        }
                        TypeId type = kTypeNone;
                        if (!specialize_struct(*generic->second, expr.type_arguments, type,
                                               expr.line, expr.column) ||
                            !bind_struct_call(expr, type, 0, false))
                            return kTypeNone;
                        return type;
                    }
                    if (expr.text.empty() && !expr.children.empty() &&
                        expr.children[0]->kind == ExprKind::Member)
                    {
                        const Expr &member = *expr.children[0];
                        TypeId variant = kTypeNone;
                        std::uint16_t ordinal = 0;
                        if (bind_variant_call(expr, variant, ordinal)) return variant;
                        if (failed) return kTypeNone;
                        bool is_super = member.children.size() == 1 &&
                                        member.children[0]->kind == ExprKind::Call &&
                                        member.children[0]->text == "super" &&
                                        member.children[0]->children.empty();
                        TypeId receiver = TypeKind::None;
                        if (is_super)
                        {
                            if (!in_method || !is_class_type(module, method_class) ||
                                module.types[method_class.value].base == 0xFFFF)
                            {
                                error_expr(expr, "super() is only valid in a subclass method");
                                return TypeKind::None;
                            }
                            receiver = TypeId{module.types[method_class.value].base};
                        }
                        else
                        {
                            std::string mod;
                            if (module_member_base(member, mod))
                            {
                                return infer_module_call(expr, member, mod);
                            }
                            receiver = infer_expr(*member.children[0]);
                            if (failed)
                            {
                                return TypeKind::None;
                            }
                        }
                        if (member.text == "len" && expr.children.size() == 1 &&
                            (is_array_type(receiver) || is_map_type(receiver) ||
                             receiver == TypeKind::String))
                        {
                            return TypeKind::Int;
                        }
                        if (member.text == "push" && is_array_type(receiver) &&
                            expr.children.size() == 2)
                        {
                            TypeId element = array_element(receiver);
                            TypeId actual = infer_expr(*expr.children[1], true, element);
                            if (failed || !check_assignable(actual, element, *expr.children[1]))
                            {
                                return TypeKind::None;
                            }
                            return TypeKind::None;
                        }
                        if (member.text == "get" && is_map_type(receiver) && expr.children.size() == 2)
                        {
                            TypeId key = map_key(receiver);
                            TypeId actual = infer_expr(*expr.children[1], true, key);
                            if (failed || !check_assignable(actual, key, *expr.children[1]))
                            {
                                return TypeKind::None;
                            }
                            TypeId optional = TypeKind::None;
                            if (!intern_optional(map_value(receiver), optional, expr.line, expr.column))
                            {
                                return TypeKind::None;
                            }
                            return optional;
                        }
                        if (is_class_type(module, receiver) ||
                            (member.children[0]->kind == ExprKind::Call &&
                             member.children[0]->text == "super"))
                        {
                            return infer_method_call(expr, member, receiver);
                        }
                        error_expr(expr, "unknown collection method '" + member.text + "'");
                        return TypeKind::None;
                    }
                    if ((expr.text == "Array" || expr.text == "Map") && expr.children.empty())
                    {
                        if (expr.text == "Array" && has_expected && is_array_type(expected))
                        {
                            return expected;
                        }
                        if (expr.text == "Map" && has_expected && is_map_type(expected))
                        {
                            return expected;
                        }
                        error_expr(expr, expr.text + "() needs an expected collection type");
                        return TypeKind::None;
                    }
                    if (expr.text == "Some" || expr.text == "Ok" || expr.text == "Err")
                    {
                        return infer_constructor(expr, has_expected, expected);
                    }
                    auto class_it = classes.find(expr.text);
                    if (class_it != classes.end())
                    {
                        note_import(expr.text);
                        return infer_class_constructor(expr, class_it->second);
                    }
                    TypeId constructed = TypeKind::None;
                    if (struct_constructor(expr, constructed))
                    {
                        if (failed)
                        {
                            return TypeKind::None;
                        }
                        return constructed;
                    }
                    if (expr.text.empty())
                    {
                        return infer_value_call(expr);
                    }
                    auto local_fn = locals.find(expr.text);
                    if (local_fn != locals.end() &&
                        is_function_type(module, local_fn->second.type))
                    {
                        return infer_typed_call(expr, local_fn->second.type, 0);
                    }
                    auto state_fn = states.find(expr.text);
                    if (state_fn != states.end() &&
                        is_function_type(module, state_fn->second.type))
                    {
                        note_import(expr.text);
                        return infer_typed_call(expr, state_fn->second.type, 0);
                    }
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
                            TypeId actual = infer_expr(*expr.children[i], true,
                                                       iit->second.sig.params[i]);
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
                    note_import(expr.text);
                    if (expr.children.size() > fit->second.sig.params.size())
                    {
                        error_expr(expr, "function '" + expr.text + "' expects " +
                                             std::to_string(fit->second.sig.params.size()) +
                                             " arguments");
                        return TypeKind::None;
                    }
                    for (std::size_t i = expr.children.size(); i < fit->second.sig.params.size(); ++i)
                    {
                        if (fit->second.has_default.size() <= i || !fit->second.has_default[i])
                        {
                            error_expr(expr, "function '" + expr.text + "' expects " +
                                                 std::to_string(fit->second.sig.params.size()) +
                                                 " arguments");
                            return TypeKind::None;
                        }
                    }
                    for (std::size_t i = 0; i < expr.children.size(); ++i)
                    {
                        TypeId actual =
                            infer_expr(*expr.children[i], true, fit->second.sig.params[i]);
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

            void compile_expr(Expr &expr, bool has_expected, TypeId expected)
            {
                if (failed)
                {
                    return;
                }
                if (expr.kind == ExprKind::NoneLiteral && has_expected &&
                    is_optional_type(expected))
                {
                    if (expression_types)
                    {
                        (*expression_types)[&expr] = expected;
                    }
                    emit(Op::MakeNone, 0, 0, expected.value, expr.line, expr.column);
                    return;
                }
                TypeId actual = infer_expr(expr, has_expected, expected);
                if (failed)
                {
                    return;
                }
                if (has_expected && actual != expected && !is_subclass(module, actual, expected))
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
                        if (expression_types)
                        {
                            (*expression_types)[&expr] = expected;
                        }
                        emit(Op::PushConst, 0, 0, index, expr.line, expr.column);
                        return;
                    }
                    error_expr(expr, "expected " + format_type(expected) +
                                         " but expression has type " + format_type(actual));
                    if (fresh_error)
                    {
                        if (is_optional_type(actual) && optional_inner(actual) == expected)
                        {
                            diag.code = "unchecked-optional";
                            suggest(expr.end, expr.end, "!",
                                    "An optional must be tested or unwrapped with '!'.");
                        }
                        else if ((expected == TypeKind::Int && actual == TypeKind::Float) ||
                                 (expected == TypeKind::Float && actual == TypeKind::Int))
                        {
                            diag.code = "int-float-mix";
                            suggest(expr.start, expr.end, {},
                                    "Int and Float do not mix. Write a literal of the expected type.");
                        }
                        else if (expected == TypeKind::Bool && actual != TypeKind::Bool)
                        {
                            diag.code = "condition-not-bool";
                            suggest(0, 0, {}, "Conditions must be Bool.");
                        }
                    }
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
                {
                    if (!type_index_valid(module, actual) ||
                        type_form(module, actual) != TypeForm::Tuple)
                    {
                        return;
                    }
                    const ModuleType &desc = module.types[actual.value];
                    if (desc.children.size() != expr.children.size())
                    {
                        error_expr(expr, "tuple length mismatch");
                        return;
                    }
                    for (std::size_t i = 0; i < expr.children.size(); ++i)
                    {
                        compile_expr(*expr.children[i], true, desc.children[i]);
                    }
                    emit(Op::MakeTuple, 0, static_cast<std::uint16_t>(expr.children.size()),
                         actual.value, expr.line, expr.column);
                    return;
                }
                case ExprKind::ArrayLiteral:
                {
                    TypeId array = infer_expr(expr, has_expected, expected);
                    if (failed || !is_array_type(array))
                    {
                        return;
                    }
                    TypeId element = array_element(array);
                    for (const ExprPtr &child : expr.children)
                    {
                        compile_expr(*child, true, element);
                    }
                    emit(Op::NewArray, 0, static_cast<std::uint16_t>(expr.children.size()),
                         array.value, expr.line, expr.column);
                    return;
                }
                case ExprKind::Index:
                {
                    TypeId base = infer_expr(*expr.children[0]);
                    if (failed)
                    {
                        return;
                    }
                    compile_expr(*expr.children[0], true, base);
                    if (is_array_type(base))
                    {
                        compile_expr(*expr.children[1], true, TypeKind::Int);
                        emit(Op::ArrayGet, 0, 0, base.value, expr.line, expr.column);
                    }
                    else if (is_map_type(base))
                    {
                        compile_expr(*expr.children[1], true, map_key(base));
                        emit(Op::MapGet, 0, 0, base.value, expr.line, expr.column);
                    }
                    else if (base == TypeKind::String)
                    {
                        compile_expr(*expr.children[1], true, TypeKind::Int);
                        emit(Op::StringGet, 0, 0, 0, expr.line, expr.column);
                    }
                    return;
                }
                case ExprKind::PostfixUnary:
                {
                    TypeId operand = infer_expr(*expr.children[0]);
                    if (failed)
                    {
                        return;
                    }
                    compile_expr(*expr.children[0], true, operand);
                    if (expr.text == "?" && is_result_type(operand))
                    {
                        emit(Op::ReturnIfErr, 0, 0, current_return.value, expr.line, expr.column);
                        return;
                    }
                    if (is_optional_type(operand))
                    {
                        emit(Op::UnwrapOpt, 0, 0, operand.value, expr.line, expr.column);
                        return;
                    }
                    if (is_result_type(operand))
                    {
                        emit(Op::UnwrapOk, 0, 0, operand.value, expr.line, expr.column);
                        return;
                    }
                }
                case ExprKind::Member:
                    compile_member(expr);
                    return;
                case ExprKind::Group:
                    compile_expr(*expr.children[0], true, actual);
                    return;
                case ExprKind::Lambda:
                    compile_lambda_value(expr, actual);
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
                    if (!is_local && state_index == 0xFFFFFFFFu)
                    {
                        auto fit = functions.find(expr.text);
                        if (fit == functions.end())
                        {
                            error_expr(expr, "unknown function '" + expr.text + "'");
                            return;
                        }
                        TypeId type = TypeKind::None;
                        if (!intern_function(fit->second.sig, type, expr.line, expr.column))
                        {
                            return;
                        }
                        emit(Op::NewClosure, 0, static_cast<std::uint16_t>(type.value),
                             fit->second.index, expr.line, expr.column);
                        return;
                    }
                    if (local_slot > 0xFFFF || state_index > 0xFFFF)
                    {
                        error_expr(expr, "too many locals or state fields");
                        return;
                    }
                    if (is_local)
                    {
                        if (expr.text == "self" && in_method && !self_ready)
                        {
                            error_expr(expr, "init must call super().init before using self");
                            return;
                        }
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(local_slot), 0,
                             expr.line, expr.column);
                        auto narrow = narrowed.find(expr.text);
                        if (narrow != narrowed.end())
                        {
                            emit(Op::UnwrapOpt, 0, 0, narrow->second.optional_type.value,
                                 expr.line, expr.column);
                        }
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
                        TypeId operand_type = infer_expr(operand);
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
                    if (expr.text == "#")
                    {
                        TypeId operand = infer_expr(*expr.children[0]);
                        compile_expr(*expr.children[0], true, operand);
                        if (operand == TypeKind::String)
                        {
                            emit(Op::StringLen, 0, 0, 0, expr.line, expr.column);
                        }
                        else
                        {
                            emit(is_array_type(operand) ? Op::ArrayLen : Op::MapLen, 0, 0,
                                 operand.value, expr.line, expr.column);
                        }
                        return;
                    }
                    return;
                }
                case ExprKind::Binary:
                {
                    const std::string &op = expr.text;
                    if (op == "is None" || op == "is not None")
                    {
                        TypeId operand = infer_expr(*expr.children[0]);
                        compile_expr(*expr.children[0], true, operand);
                        emit(Op::IsNone, 0, 0, operand.value, expr.line, expr.column);
                        if (op == "is not None")
                        {
                            emit(Op::NotBool, 0, 0, 0, expr.line, expr.column);
                        }
                        return;
                    }
                    if (op == "??")
                    {
                        TypeId left_type = infer_expr(*expr.children[0]);
                        TypeId inner = optional_inner(left_type);
                        compile_expr(*expr.children[0], true, left_type);
                        emit(Op::Dup, 0, 0, 0, expr.line, expr.column);
                        emit(Op::IsNone, 0, 0, left_type.value, expr.line, expr.column);
                        std::uint32_t jump_some =
                            emit(Op::JumpIfFalse, 0, 0, 0, expr.line, expr.column);
                        emit(Op::Pop, 0, 0, 0, expr.line, expr.column);
                        compile_expr(*expr.children[1], true, inner);
                        std::uint32_t jump_end = emit(Op::Jump, 0, 0, 0, expr.line, expr.column);
                        patch(jump_some, static_cast<std::uint32_t>(module.code.size()));
                        emit(Op::UnwrapOpt, 0, 0, left_type.value, expr.line, expr.column);
                        patch(jump_end, static_cast<std::uint32_t>(module.code.size()));
                        return;
                    }
                    Expr &left = *expr.children[0];
                    Expr &right = *expr.children[1];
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
                        TypeId operand_type = TypeKind::None;
                        TypeId lt = infer_expr(left);
                        TypeId rt = infer_expr(right);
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
                        if (is_composite(operand_type))
                        {
                            emit(op == "==" ? Op::EqValue : Op::NeValue, 0, 0, operand_type.value,
                                 expr.line, expr.column);
                            return;
                        }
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
                    TypeId lt = infer_expr(left);
                    TypeId rt = infer_expr(right);
                    TypeId operand_type = TypeKind::Int;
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
                    if (auto generic = generic_functions.find(expr.text);
                        generic != generic_functions.end() && !locals.count(expr.text))
                    {
                        const auto *info = specialize_function(expr, *generic->second);
                        if (info) bind_direct_call(expr, *info, expr.text, 0, true);
                        return;
                    }
                    if (!expr.type_arguments.empty())
                    {
                        bind_struct_call(expr, actual, 0, true);
                        return;
                    }
                    if (expr.text.empty() && !expr.children.empty() &&
                        expr.children[0]->kind == ExprKind::Member)
                    {
                        const Expr &member = *expr.children[0];
                        TypeId variant = kTypeNone;
                        std::uint16_t ordinal = 0;
                        if (bind_variant_call(expr, variant, ordinal))
                        {
                            compile_expr(*expr.children[1], true, enum_payload(variant, ordinal));
                            emit(Op::MakeVariant, 0, ordinal, variant.value, expr.line, expr.column);
                            return;
                        }
                        if (failed) return;
                        bool is_super = member.children.size() == 1 &&
                                        member.children[0]->kind == ExprKind::Call &&
                                        member.children[0]->text == "super" &&
                                        member.children[0]->children.empty();
                        TypeId receiver = TypeKind::None;
                        if (is_super)
                        {
                            receiver = TypeId{module.types[method_class.value].base};
                        }
                        else
                        {
                            std::string mod;
                            if (module_member_base(member, mod))
                            {
                                compile_module_call(expr, member, mod);
                                return;
                            }
                            receiver = infer_expr(*member.children[0]);
                            const bool collection_method =
                                (member.text == "len" && expr.children.size() == 1 &&
                                 (is_array_type(receiver) || is_map_type(receiver) ||
                                  receiver == TypeKind::String)) ||
                                (member.text == "push" && is_array_type(receiver) &&
                                 expr.children.size() == 2) ||
                                (member.text == "get" && is_map_type(receiver) &&
                                 expr.children.size() == 2);
                            if (collection_method || !is_class_type(module, receiver))
                            {
                                compile_expr(*member.children[0], true, receiver);
                            }
                            if (member.text == "len" && collection_method)
                            {
                                if (receiver == TypeKind::String)
                                {
                                    emit(Op::StringLen, 0, 0, 0, expr.line, expr.column);
                                }
                                else
                                {
                                    emit(is_array_type(receiver) ? Op::ArrayLen : Op::MapLen, 0, 0,
                                         receiver.value, expr.line, expr.column);
                                }
                                return;
                            }
                            if (member.text == "push" && collection_method)
                            {
                                compile_expr(*expr.children[1], true, array_element(receiver));
                                emit(Op::ArrayPush, 0, 0, receiver.value, expr.line, expr.column);
                                std::uint32_t none_const = add_constant(ConstantValue::none_value());
                                emit(Op::PushConst, 0, 0, none_const, expr.line, expr.column);
                                return;
                            }
                            if (member.text == "get" && collection_method)
                            {
                                TypeId optional = TypeKind::None;
                                intern_optional(map_value(receiver), optional, expr.line,
                                                expr.column);
                                compile_expr(*expr.children[1], true, map_key(receiver));
                                emit(Op::MapGetOpt, 0, static_cast<std::uint16_t>(optional.value),
                                     receiver.value, expr.line, expr.column);
                                return;
                            }
                        }
                        if (is_class_type(module, receiver) ||
                            (member.children.size() == 1 &&
                             member.children[0]->kind == ExprKind::Call &&
                             member.children[0]->text == "super"))
                        {
                            TypeId static_receiver = receiver;
                            if (member.children[0]->kind == ExprKind::Call &&
                                member.children[0]->text == "super")
                            {
                                static_receiver = TypeId{module.types[method_class.value].base};
                            }
                            compile_method_call(expr, member, static_receiver);
                            return;
                        }
                        return;
                    }
                    if (expr.text == "Array" && has_expected && is_array_type(expected))
                    {
                        emit(Op::NewArray, 0, 0, expected.value, expr.line, expr.column);
                        return;
                    }
                    if (expr.text == "Map" && has_expected && is_map_type(expected))
                    {
                        emit(Op::NewMap, 0, 0, expected.value, expr.line, expr.column);
                        return;
                    }
                    if (expr.text == "Some" && has_expected && is_optional_type(expected))
                    {
                        compile_expr(*expr.children[0], true, optional_inner(expected));
                        emit(Op::MakeSome, 0, 0, expected.value, expr.line, expr.column);
                        return;
                    }
                    if ((expr.text == "Ok" || expr.text == "Err") && has_expected &&
                        is_result_type(expected))
                    {
                        TypeId payload = expr.text == "Ok" ? result_ok(expected) : result_err(expected);
                        compile_expr(*expr.children[0], true, payload);
                        emit(expr.text == "Ok" ? Op::MakeOk : Op::MakeErr, 0, 0, expected.value,
                             expr.line, expr.column);
                        return;
                    }
                    auto class_it = classes.find(expr.text);
                    if (class_it != classes.end())
                    {
                        compile_class_constructor(expr, class_it->second);
                        return;
                    }
                    TypeId constructed = TypeKind::None;
                    if (struct_constructor(expr, constructed))
                    {
                        const ModuleType &desc = module.types[constructed.value];
                        for (std::size_t i = 0; i < expr.children.size(); ++i)
                        {
                            compile_expr(*expr.children[i], true, desc.fields[i].type);
                        }
                        emit(Op::NewStruct, 0, 0, constructed.value, expr.line, expr.column);
                        return;
                    }
                    if (expr.text.empty())
                    {
                        compile_value_call(expr);
                        return;
                    }
                    auto local_fn = locals.find(expr.text);
                    if (local_fn != locals.end() &&
                        is_function_type(module, local_fn->second.type))
                    {
                        compile_loaded_call(expr, local_fn->second.type, true, local_fn->second.slot);
                        return;
                    }
                    auto state_fn = states.find(expr.text);
                    if (state_fn != states.end() &&
                        is_function_type(module, state_fn->second.type))
                    {
                        compile_loaded_call(expr, state_fn->second.type, false,
                                            state_fn->second.index);
                        return;
                    }
                    auto fit = functions.find(expr.text);
                    if (fit != functions.end())
                    {
                        const FunctionSig &sig = fit->second.sig;
                        for (std::size_t i = 0; i < expr.children.size(); ++i)
                        {
                            compile_expr(*expr.children[i], true, sig.params[i]);
                        }
                        for (std::size_t i = expr.children.size(); i < sig.params.size(); ++i)
                        {
                            emit(Op::PushConst, 0, 0, fit->second.default_const[i], expr.line,
                                 expr.column);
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

            bool match_optional_narrow(const Expr &cond, std::string &name, bool &when_none,
                                        NarrowInfo &info) const
            {
                if (cond.kind != ExprKind::Binary ||
                    (cond.text != "is None" && cond.text != "is not None") ||
                    cond.children.size() != 1 || cond.children[0]->kind != ExprKind::Name)
                {
                    return false;
                }
                auto lit = locals.find(cond.children[0]->text);
                if (lit == locals.end() || !is_optional_type(lit->second.type))
                {
                    return false;
                }
                name = cond.children[0]->text;
                when_none = cond.text == "is None";
                info.slot = lit->second.slot;
                info.optional_type = lit->second.type;
                info.inner = optional_inner(lit->second.type);
                return true;
            }

            bool compile_match(Stmt &stmt)
            {
                const TypeId type = infer_expr(*stmt.expr);
                if (failed) return false;
                if (!is_enum(type))
                    return error_stmt(stmt, "match requires an enum value");
                const bool payload_enum = type_form(module, type) == TypeForm::Variant;
                const auto members = module.types[type.value].members;
                std::vector<bool> covered(members.size(), false);
                std::vector<std::uint16_t> ordinals;
                std::vector<const Expr *> bindings;
                bool wildcard = false;
                for (const auto &arm : stmt.body)
                {
                    const Expr &pattern = *arm->expr;
                    if (wildcard)
                    {
                        error_expr(pattern, "case after wildcard cannot match");
                        diag.code = "duplicate-pattern";
                        return false;
                    }
                    if (pattern.kind == ExprKind::Name && pattern.text == "_")
                    {
                        if (std::all_of(covered.begin(), covered.end(), [](bool seen) { return seen; }))
                        {
                            error_expr(pattern, "wildcard cannot match an uncovered variant");
                            diag.code = "duplicate-pattern";
                            return false;
                        }
                        wildcard = true;
                        ordinals.push_back(0);
                        bindings.push_back(nullptr);
                        continue;
                    }
                    const bool with_binding = pattern.kind == ExprKind::Call && pattern.text.empty() &&
                                              pattern.children.size() == 2 &&
                                              pattern.children[1]->kind == ExprKind::Name;
                    TypeId pattern_type = TypeKind::None;
                    std::uint16_t ordinal = 0;
                    const bool member = enum_pattern(with_binding ? *pattern.children[0] : pattern,
                                                     pattern_type, ordinal);
                    if (failed) return false;
                    if (!member || pattern_type != type)
                        return error_expr(pattern, "expected a member of " + format_type(type) + " or '_'");
                    const TypeId payload = enum_payload(type, ordinal);
                    if (with_binding != (payload != kTypeNone))
                        return error_expr(pattern, with_binding ? "case member does not carry a payload" :
                                                                  "case requires a payload binding or '_'");
                    if (covered[ordinal])
                    {
                        error_expr(pattern, "duplicate case for '" + members[ordinal] + "'");
                        diag.code = "duplicate-pattern";
                        return false;
                    }
                    covered[ordinal] = true;
                    ordinals.push_back(ordinal);
                    bindings.push_back(with_binding ? pattern.children[1].get() : nullptr);
                }
                if (!wildcard)
                {
                    std::string missing;
                    for (std::size_t i = 0; i < members.size(); ++i)
                        if (!covered[i]) missing += (missing.empty() ? "" : ", ") + members[i];
                    if (!missing.empty())
                    {
                        error_stmt(stmt, "non-exhaustive match; missing " + missing);
                        diag.code = "non-exhaustive-match";
                        return false;
                    }
                }
                if (current->locals.size() >= 0xFFFF)
                    return error_stmt(stmt, "too many locals in function");
                const auto slot = static_cast<std::uint16_t>(current->locals.size());
                current->locals.push_back(type);
                compile_expr(*stmt.expr, true, type);
                if (failed) return false;
                emit(Op::StoreLocal, 0, slot, 0, stmt.line, stmt.column);
                const auto saved_locals = locals;
                const auto saved_narrowed = narrowed;
                const bool saved_self = self_ready;
                bool initialized_self = true;
                std::vector<std::uint32_t> exits;
                for (std::size_t i = 0; i < stmt.body.size(); ++i)
                {
                    auto &arm = *stmt.body[i];
                    const bool last = i + 1 == stmt.body.size();
                    std::uint32_t next = 0;
                    if (!last)
                    {
                        emit(Op::LoadLocal, 0, slot, 0, arm.line, arm.column);
                        if (payload_enum)
                            emit(Op::TestVariant, 0, ordinals[i], type.value, arm.line, arm.column);
                        else
                        {
                            emit(Op::MakeEnum, 0, ordinals[i], type.value, arm.line, arm.column);
                            emit(Op::EqValue, 0, 0, 0, arm.line, arm.column);
                        }
                        next = emit(Op::JumpIfFalse, 0, 0, 0, arm.line, arm.column);
                    }
                    locals = saved_locals;
                    narrowed = saved_narrowed;
                    self_ready = saved_self;
                    if (const auto *binding = bindings[i]; binding && binding->text != "_")
                    {
                        if (current->locals.size() >= 0xFFFF)
                            return error_stmt(arm, "too many locals in function");
                        const auto bind_slot = static_cast<std::uint16_t>(current->locals.size());
                        const TypeId payload = enum_payload(type, ordinals[i]);
                        const auto &name = binding->text;
                        if (expression_types) expression_types->insert_or_assign(binding, payload);
                        current->locals.push_back(payload);
                        lint_local(name, bind_slot, binding->line, binding->column, binding->start);
                        locals[name] = LocalSlot{bind_slot, payload};
                        narrowed.erase(name);
                        remember_local(name, payload, bind_slot);
                        emit(Op::LoadLocal, 0, slot, 0, arm.line, arm.column);
                        emit(Op::UnpackVariant, 0, ordinals[i], type.value, arm.line, arm.column);
                        emit(Op::StoreLocal, 0, bind_slot, 0, arm.line, arm.column);
                    }
                    if (compile_block(arm.body))
                    {
                        exits.push_back(emit(Op::Jump, 0, 0, 0, arm.line, arm.column));
                    }
                    if (failed) return false;
                    initialized_self = initialized_self && self_ready;
                    if (!last) patch(next, static_cast<std::uint32_t>(module.code.size()));
                }
                for (const auto exit : exits)
                    patch(exit, static_cast<std::uint32_t>(module.code.size()));
                locals = saved_locals;
                narrowed.clear(); // an arm may have assigned to a narrowed local
                self_ready = initialized_self;
                return !exits.empty();
            }

            bool compile_stmt(Stmt &stmt)
            {
                if (failed)
                {
                    return false;
                }
                switch (stmt.kind)
                {
                case StmtKind::Match:
                    return compile_match(stmt);
                case StmtKind::Pass:
                    return true;
                case StmtKind::Wait:
                    emit(Op::Wait, 0, 0, 0, stmt.line, stmt.column);
                    return true;
                case StmtKind::Assert:
                {
                    if (!stmt.expr)
                    {
                        return error_stmt(stmt, "assert requires a condition");
                    }
                    TypeId condition = infer_expr(*stmt.expr, true, TypeKind::Bool);
                    if (failed)
                    {
                        return false;
                    }
                    if (condition != TypeKind::Bool)
                    {
                        return error_stmt(stmt, "assert condition must be Bool");
                    }
                    compile_expr(*stmt.expr, true, TypeKind::Bool);
                    std::uint32_t message = 0;
                    if (!stmt.name.empty())
                    {
                        message = add_constant(ConstantValue::string_value(stmt.name));
                    }
                    emit(Op::Assert, 0, 0, message, stmt.line, stmt.column);
                    return true;
                }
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
                    std::uint32_t at = emit(Op::Jump, 0, 0, 0, stmt.line, stmt.column);
                    loops.back().continue_patches.push_back(at);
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
                    TypeId actual = infer_expr(*stmt.expr, true, current_return);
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
                    if (stmt.target && stmt.target->kind == ExprKind::Member)
                    {
                        StateInfo state_info;
                        const int state_path = resolve_state_member(*stmt.target, state_info);
                        if (state_path < 0)
                        {
                            return false;
                        }
                        if (state_path > 0)
                        {
                            if (state_info.is_const)
                            {
                                return error_stmt(stmt, "cannot assign to constant '" +
                                                           stmt.target->text + "'");
                            }
                            compile_expr(*stmt.expr, true, state_info.type);
                            emit(Op::StoreState, 0, static_cast<std::uint16_t>(state_info.index), 0,
                                 stmt.line, stmt.column);
                            return true;
                        }
                        TypeId base = infer_expr(*stmt.target->children[0]);
                        if (failed || !is_class_type(module, base))
                        {
                            return error_stmt(stmt, "field assignment requires a class instance");
                        }
                        std::uint16_t slot = 0;
                        TypeId field_type = TypeKind::None;
                        TypeId declaring = TypeKind::None;
                        if (!class_field(base, stmt.target->text, slot, field_type, declaring))
                        {
                            return error_stmt(stmt, "class has no field '" + stmt.target->text + "'");
                        }
                        if (!can_access_field(declaring))
                        {
                            return error_stmt(stmt, "field '" + stmt.target->text + "' is private");
                        }
                        compile_expr(*stmt.target->children[0], true, base);
                        compile_expr(*stmt.expr, true, field_type);
                        emit(Op::SetObjectField, 0, slot, base.value, stmt.line, stmt.column);
                        return true;
                    }
                    if (stmt.target && stmt.target->kind == ExprKind::Index)
                    {
                        TypeId base = infer_expr(*stmt.target->children[0]);
                        if (failed)
                        {
                            return false;
                        }
                        compile_expr(*stmt.target->children[0], true, base);
                        if (is_array_type(base))
                        {
                            compile_expr(*stmt.target->children[1], true, TypeKind::Int);
                            compile_expr(*stmt.expr, true, array_element(base));
                            emit(Op::ArraySet, 0, 0, base.value, stmt.line, stmt.column);
                            return true;
                        }
                        if (is_map_type(base))
                        {
                            compile_expr(*stmt.target->children[1], true, map_key(base));
                            compile_expr(*stmt.expr, true, map_value(base));
                            emit(Op::MapSet, 0, 0, base.value, stmt.line, stmt.column);
                            return true;
                        }
                        return error_stmt(stmt, "index assignment requires an array or map");
                    }
                    if (stmt.names.size() > 1)
                    {
                        if (!stmt.expr)
                        {
                            return error_stmt(stmt, "tuple destructuring requires a value");
                        }
                        TypeId tuple_type = infer_expr(*stmt.expr);
                        if (failed)
                        {
                            return false;
                        }
                        if (!type_index_valid(module, tuple_type) ||
                            type_form(module, tuple_type) != TypeForm::Tuple)
                        {
                            return error_stmt(stmt, "destructuring requires a tuple");
                        }
                        const ModuleType &desc = module.types[tuple_type.value];
                        if (desc.children.size() != stmt.names.size())
                        {
                            return error_stmt(stmt, "tuple destructure length mismatch");
                        }
                        std::vector<std::uint32_t> slots;
                        slots.reserve(stmt.names.size());
                        for (std::size_t i = 0; i < stmt.names.size(); ++i)
                        {
                            auto lit = locals.find(stmt.names[i]);
                            if (lit == locals.end())
                            {
                                return error_stmt(stmt, "destructuring target '" + stmt.names[i] +
                                                            "' is not a local");
                            }
                            if (lit->second.type != desc.children[i])
                            {
                                return error_stmt(stmt, "destructuring target '" + stmt.names[i] +
                                                            "' has type " +
                                                            format_type(lit->second.type) +
                                                            " but the tuple element is " +
                                                            format_type(desc.children[i]));
                            }
                            slots.push_back(lit->second.slot);
                        }
                        compile_expr(*stmt.expr, true, tuple_type);
                        if (failed)
                        {
                            return false;
                        }
                        for (std::size_t i = 0; i < slots.size(); ++i)
                        {
                            if (i + 1 != slots.size())
                            {
                                emit(Op::Dup, 0, 0, 0, stmt.line, stmt.column);
                            }
                            emit(Op::GetTuple, 0, static_cast<std::uint16_t>(i), tuple_type.value,
                                 stmt.line, stmt.column);
                            if (slots[i] > 0xFFFF)
                            {
                                return error_stmt(stmt, "too many locals in function");
                            }
                            emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(slots[i]), 0,
                                 stmt.line, stmt.column);
                        }
                        return true;
                    }
                    bool target_local = false;
                    std::uint32_t slot = 0;
                    TypeId target_type = TypeKind::None;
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
                            lint_local(stmt.name, slot, stmt.line, stmt.column, stmt.name_start);
                            locals[stmt.name] = LocalSlot{slot, target_type};
                            remember_local(stmt.name, target_type, slot);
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
                            lint_local(stmt.name, slot, stmt.line, stmt.column, stmt.name_start);
                            locals[stmt.name] = LocalSlot{slot, target_type};
                            remember_local(stmt.name, target_type, slot);
                        }
                    }
                    if (!target_local)
                    {
                        note_import(stmt.name);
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
                        narrowed.erase(stmt.name);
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
                    std::string narrow_name;
                    bool when_none = false;
                    NarrowInfo narrow_info;
                    bool can_narrow =
                        stmt.expr && match_optional_narrow(*stmt.expr, narrow_name, when_none,
                                                           narrow_info);
                    compile_expr(*stmt.expr, true, TypeKind::Bool);
                    std::uint32_t jump_false =
                        emit(Op::JumpIfFalse, 0, 0, 0, stmt.line, stmt.column);
                    auto saved_narrow = narrowed;
                    bool saved_self = self_ready;
                    if (can_narrow && !when_none)
                    {
                        narrowed[narrow_name] = narrow_info;
                    }
                    bool then_flow = compile_block(stmt.body);
                    bool then_self = self_ready;
                    auto after_then = narrowed;
                    narrowed = saved_narrow;
                    self_ready = saved_self;
                    std::uint32_t jump_end = 0;
                    bool has_end_jump = false;
                    if (then_flow)
                    {
                        jump_end = emit(Op::Jump, 0, 0, 0, stmt.line, stmt.column);
                        has_end_jump = true;
                    }
                    patch(jump_false, static_cast<std::uint32_t>(module.code.size()));
                    bool else_flow = true;
                    if (can_narrow && when_none)
                    {
                        narrowed[narrow_name] = narrow_info;
                    }
                    if (!stmt.else_body.empty())
                    {
                        else_flow = compile_block(stmt.else_body);
                    }
                    bool else_self = self_ready;
                    bool else_cleared = can_narrow && narrowed.find(narrow_name) == narrowed.end();
                    narrowed = saved_narrow;
                    self_ready = !stmt.else_body.empty() ? (then_self && else_self) : saved_self;
                    bool then_cleared =
                        can_narrow && after_then.find(narrow_name) == after_then.end();
                    if ((can_narrow && !when_none && then_cleared) ||
                        (can_narrow && when_none && else_cleared))
                    {
                        narrowed.erase(narrow_name);
                    }
                    if (has_end_jump)
                    {
                        patch(jump_end, static_cast<std::uint32_t>(module.code.size()));
                    }
                    return then_flow || else_flow;
                }
                case StmtKind::While:
                {
                    std::string narrow_name;
                    bool when_none = false;
                    NarrowInfo narrow_info;
                    bool can_narrow =
                        stmt.expr && match_optional_narrow(*stmt.expr, narrow_name, when_none,
                                                           narrow_info);
                    std::uint32_t loop_start = static_cast<std::uint32_t>(module.code.size());
                    compile_expr(*stmt.expr, true, TypeKind::Bool);
                    std::uint32_t jump_false =
                        emit(Op::JumpIfFalse, 0, 0, 0, stmt.line, stmt.column);
                    LoopContext ctx;
                    ctx.continue_target = loop_start;
                    loops.push_back(std::move(ctx));
                    auto saved_narrow = narrowed;
                    bool saved_self = self_ready;
                    if (can_narrow && !when_none)
                    {
                        narrowed[narrow_name] = narrow_info;
                    }
                    compile_block(stmt.body);
                    narrowed = saved_narrow;
                    self_ready = saved_self;
                    for (std::uint32_t patch_at : loops.back().continue_patches)
                    {
                        patch(patch_at, loop_start);
                    }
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
                {
                    if (!stmt.expr || stmt.names.empty() || stmt.names.size() > 2)
                    {
                        return error_stmt(stmt, "for loop requires one or two names");
                    }
                    Expr *iterated = stmt.expr.get();
                    if (iterated->kind == ExprKind::Call && iterated->text == "enumerate")
                    {
                        if (stmt.names.size() != 2 || iterated->children.size() != 1)
                        {
                            return error_stmt(stmt, "enumerate requires an array and two loop names");
                        }
                        iterated = iterated->children[0].get();
                    }
                    if (iterated->kind == ExprKind::Call && iterated->text == "range")
                    {
                        if (stmt.names.size() != 1 || iterated->children.empty() ||
                            iterated->children.size() > 2)
                        {
                            return error_stmt(stmt, "range expects 1 or 2 Int arguments and one loop name");
                        }
                        for (const ExprPtr &arg : iterated->children)
                        {
                            TypeId arg_type = infer_expr(*arg, true, TypeKind::Int);
                            if (failed || arg_type != TypeKind::Int)
                            {
                                return error_stmt(stmt, "range arguments must be Int");
                            }
                        }
                        if (current->locals.size() + 4 > 0xFFFF)
                        {
                            return error_stmt(stmt, "too many locals in function");
                        }
                        std::uint32_t start_slot = static_cast<std::uint32_t>(current->locals.size());
                        current->locals.push_back(TypeKind::Int);
                        std::uint32_t end_slot = static_cast<std::uint32_t>(current->locals.size());
                        current->locals.push_back(TypeKind::Int);
                        std::uint32_t index_slot = static_cast<std::uint32_t>(current->locals.size());
                        current->locals.push_back(TypeKind::Int);
                        std::uint32_t name_slot = static_cast<std::uint32_t>(current->locals.size());
                        current->locals.push_back(TypeKind::Int);
                        std::uint32_t zero = add_constant(ConstantValue::int_value(0));
                        std::uint32_t one = add_constant(ConstantValue::int_value(1));
                        if (iterated->children.size() == 1)
                        {
                            emit(Op::PushConst, 0, 0, zero, stmt.line, stmt.column);
                            emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(start_slot), 0,
                                 stmt.line, stmt.column);
                            compile_expr(*iterated->children[0], true, TypeKind::Int);
                            emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(end_slot), 0, stmt.line,
                                 stmt.column);
                        }
                        else
                        {
                            compile_expr(*iterated->children[0], true, TypeKind::Int);
                            emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(start_slot), 0,
                                 stmt.line, stmt.column);
                            compile_expr(*iterated->children[1], true, TypeKind::Int);
                            emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(end_slot), 0, stmt.line,
                                 stmt.column);
                        }
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(start_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        std::uint32_t loop_start = static_cast<std::uint32_t>(module.code.size());
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(end_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::LtInt, 0, 0, 0, stmt.line, stmt.column);
                        std::uint32_t jump_end = emit(Op::JumpIfFalse, 0, 0, 0, stmt.line, stmt.column);
                        auto saved_locals = locals;
                        lint_loop_local(stmt, 0, name_slot);
                        locals[stmt.names[0]] = LocalSlot{name_slot, TypeKind::Int};
                        remember_local(stmt.names[0], TypeKind::Int, name_slot);
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        emit_loop_store(name_slot, stmt.names[0], stmt.body, stmt.line, stmt.column);
                        LoopContext ctx;
                        loops.push_back(std::move(ctx));
                        bool saved_self = self_ready;
                        compile_block(stmt.body);
                        self_ready = saved_self;
                        locals = saved_locals;
                        std::uint32_t step = static_cast<std::uint32_t>(module.code.size());
                        for (std::uint32_t patch_at : loops.back().continue_patches)
                        {
                            patch(patch_at, step);
                        }
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::PushConst, 0, 0, one, stmt.line, stmt.column);
                        emit(Op::AddInt, 0, 0, 0, stmt.line, stmt.column);
                        emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::Jump, 0, 0, loop_start, stmt.line, stmt.column);
                        std::uint32_t loop_end = static_cast<std::uint32_t>(module.code.size());
                        patch(jump_end, loop_end);
                        for (std::uint32_t patch_at : loops.back().break_patches)
                        {
                            patch(patch_at, loop_end);
                        }
                        loops.pop_back();
                        return true;
                    }
                    TypeId collection = infer_expr(*iterated);
                    if (failed)
                    {
                        return false;
                    }
                    if (collection == TypeKind::String)
                    {
                        if (current->locals.size() + 3 > 0xFFFF)
                        {
                            return error_stmt(stmt, "too many locals in function");
                        }
                        std::uint32_t collection_slot =
                            static_cast<std::uint32_t>(current->locals.size());
                        current->locals.push_back(TypeKind::String);
                        std::uint32_t index_slot = static_cast<std::uint32_t>(current->locals.size());
                        current->locals.push_back(TypeKind::Int);
                        compile_expr(*iterated, true, TypeKind::String);
                        emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(collection_slot), 0,
                             stmt.line, stmt.column);
                        std::uint32_t zero = add_constant(ConstantValue::int_value(0));
                        std::uint32_t one = add_constant(ConstantValue::int_value(1));
                        emit(Op::PushConst, 0, 0, zero, stmt.line, stmt.column);
                        emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        std::uint32_t loop_start = static_cast<std::uint32_t>(module.code.size());
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(collection_slot), 0,
                             stmt.line, stmt.column);
                        emit(Op::StringLen, 0, 0, 0, stmt.line, stmt.column);
                        emit(Op::LtInt, 0, 0, 0, stmt.line, stmt.column);
                        std::uint32_t jump_end =
                            emit(Op::JumpIfFalse, 0, 0, 0, stmt.line, stmt.column);
                        auto saved_locals = locals;
                        std::uint32_t name_slot = static_cast<std::uint32_t>(current->locals.size());
                        current->locals.push_back(TypeKind::String);
                        if (stmt.names.size() == 2)
                        {
                            std::uint32_t index_name =
                                static_cast<std::uint32_t>(current->locals.size());
                            current->locals.push_back(TypeKind::Int);
                            lint_loop_local(stmt, 0, index_name);
                            lint_loop_local(stmt, 1, name_slot);
                            locals[stmt.names[0]] = LocalSlot{index_name, TypeKind::Int};
                            locals[stmt.names[1]] = LocalSlot{name_slot, TypeKind::String};
                            remember_local(stmt.names[0], TypeKind::Int, index_name);
                            remember_local(stmt.names[1], TypeKind::String, name_slot);
                            emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0,
                                 stmt.line, stmt.column);
                            emit_loop_store(index_name, stmt.names[0], stmt.body, stmt.line,
                                            stmt.column);
                        }
                        else
                        {
                            lint_loop_local(stmt, 0, name_slot);
                            locals[stmt.names[0]] = LocalSlot{name_slot, TypeKind::String};
                            remember_local(stmt.names[0], TypeKind::String, name_slot);
                        }
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(collection_slot), 0,
                             stmt.line, stmt.column);
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::StringGet, 0, 0, 0, stmt.line, stmt.column);
                        emit_loop_store(name_slot,
                                        stmt.names.size() == 2 ? stmt.names[1] : stmt.names[0],
                                        stmt.body, stmt.line, stmt.column);
                        LoopContext ctx;
                        loops.push_back(std::move(ctx));
                        bool saved_self = self_ready;
                        compile_block(stmt.body);
                        self_ready = saved_self;
                        locals = saved_locals;
                        std::uint32_t step = static_cast<std::uint32_t>(module.code.size());
                        for (std::uint32_t patch_at : loops.back().continue_patches)
                        {
                            patch(patch_at, step);
                        }
                        emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::PushConst, 0, 0, one, stmt.line, stmt.column);
                        emit(Op::AddInt, 0, 0, 0, stmt.line, stmt.column);
                        emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                             stmt.column);
                        emit(Op::Jump, 0, 0, loop_start, stmt.line, stmt.column);
                        std::uint32_t loop_end = static_cast<std::uint32_t>(module.code.size());
                        patch(jump_end, loop_end);
                        for (std::uint32_t patch_at : loops.back().break_patches)
                        {
                            patch(patch_at, loop_end);
                        }
                        loops.pop_back();
                        return true;
                    }
                    if (!is_array_type(collection) && !is_map_type(collection))
                    {
                        return error_stmt(stmt, "for loops iterate arrays, maps, strings, and ranges");
                    }
                    if (current->locals.size() + 2 > 0xFFFF)
                    {
                        return error_stmt(stmt, "too many locals in function");
                    }
                    std::uint32_t collection_slot =
                        static_cast<std::uint32_t>(current->locals.size());
                    current->locals.push_back(collection);
                    std::uint32_t index_slot = static_cast<std::uint32_t>(current->locals.size());
                    current->locals.push_back(TypeKind::Int);
                    compile_expr(*iterated, true, collection);
                    emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(collection_slot), 0, stmt.line,
                         stmt.column);
                    std::uint32_t zero = add_constant(ConstantValue::int_value(0));
                    std::uint32_t one = add_constant(ConstantValue::int_value(1));
                    emit(Op::PushConst, 0, 0, zero, stmt.line, stmt.column);
                    emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                         stmt.column);
                    std::uint32_t loop_start = static_cast<std::uint32_t>(module.code.size());
                    emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                         stmt.column);
                    emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(collection_slot), 0, stmt.line,
                         stmt.column);
                    emit(is_array_type(collection) ? Op::ArrayLen : Op::MapLen, 0, 0,
                         collection.value, stmt.line, stmt.column);
                    emit(Op::LtInt, 0, 0, 0, stmt.line, stmt.column);
                    std::uint32_t jump_end = emit(Op::JumpIfFalse, 0, 0, 0, stmt.line, stmt.column);
                    auto saved_locals = locals;
                    TypeId element = is_array_type(collection) ? array_element(collection)
                                                               : map_key(collection);
                    TypeId second = is_map_type(collection) ? map_value(collection) : TypeKind::Int;
                    auto bind = [&](const std::string &name, TypeId type, std::uint32_t slot) {
                        const auto it = std::find(stmt.names.begin(), stmt.names.end(), name);
                        lint_loop_local(stmt, static_cast<std::size_t>(it - stmt.names.begin()), slot);
                        locals[name] = LocalSlot{slot, type};
                        remember_local(name, type, slot);
                    };
                    if (current->locals.size() + stmt.names.size() > 0xFFFF)
                    {
                        return error_stmt(stmt, "too many locals in function");
                    }
                    std::vector<std::uint32_t> name_slots;
                    for (std::size_t i = 0; i < stmt.names.size(); ++i)
                    {
                        std::uint32_t slot = static_cast<std::uint32_t>(current->locals.size());
                        TypeId bound = TypeKind::None;
                        if (stmt.names.size() == 1)
                        {
                            bound = element;
                        }
                        else if (is_array_type(collection))
                        {
                            bound = i == 0 ? TypeKind::Int : element;
                        }
                        else
                        {
                            bound = i == 0 ? element : second;
                        }
                        current->locals.push_back(bound);
                        name_slots.push_back(slot);
                        bind(stmt.names[i], bound, slot);
                    }
                    emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(collection_slot), 0, stmt.line,
                         stmt.column);
                    emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                         stmt.column);
                    if (is_array_type(collection))
                    {
                        if (stmt.names.size() == 2)
                        {
                            emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0,
                                 stmt.line, stmt.column);
                            emit_loop_store(name_slots[0], stmt.names[0], stmt.body, stmt.line,
                                            stmt.column);
                        }
                        emit(Op::ArrayGet, 0, 0, collection.value, stmt.line, stmt.column);
                        std::uint32_t element_slot =
                            stmt.names.size() == 2 ? name_slots[1] : name_slots[0];
                        emit_loop_store(element_slot,
                                        stmt.names.size() == 2 ? stmt.names[1] : stmt.names[0],
                                        stmt.body, stmt.line, stmt.column);
                    }
                    else
                    {
                        emit(Op::MapKeyAt, 0, 0, collection.value, stmt.line, stmt.column);
                        emit_loop_store(name_slots[0], stmt.names[0], stmt.body, stmt.line,
                                        stmt.column);
                        if (stmt.names.size() == 2)
                        {
                            emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(collection_slot), 0,
                                 stmt.line, stmt.column);
                            emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0,
                                 stmt.line, stmt.column);
                            emit(Op::MapValueAt, 0, 0, collection.value, stmt.line, stmt.column);
                            emit_loop_store(name_slots[1], stmt.names[1], stmt.body, stmt.line,
                                            stmt.column);
                        }
                    }
                    LoopContext ctx;
                    loops.push_back(std::move(ctx));
                    bool saved_self = self_ready;
                    compile_block(stmt.body);
                    self_ready = saved_self;
                    locals = saved_locals;
                    std::uint32_t step = static_cast<std::uint32_t>(module.code.size());
                    for (std::uint32_t patch_at : loops.back().continue_patches)
                    {
                        patch(patch_at, step);
                    }
                    emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                         stmt.column);
                    emit(Op::PushConst, 0, 0, one, stmt.line, stmt.column);
                    emit(Op::AddInt, 0, 0, 0, stmt.line, stmt.column);
                    emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(index_slot), 0, stmt.line,
                         stmt.column);
                    emit(Op::Jump, 0, 0, loop_start, stmt.line, stmt.column);
                    std::uint32_t loop_end = static_cast<std::uint32_t>(module.code.size());
                    patch(jump_end, loop_end);
                    for (std::uint32_t patch_at : loops.back().break_patches)
                    {
                        patch(patch_at, loop_end);
                    }
                    loops.pop_back();
                    return true;
                }
                case StmtKind::StructDef:
                case StmtKind::EnumDef:
                case StmtKind::AttributeDef:
                    return error_stmt(stmt, "declaration is not allowed inside a function");
                default:
                    return error_stmt(stmt, "declaration is not allowed inside a function");
                }
            }

            bool compile_block(std::vector<StmtPtr> &body)
            {
                bool flow = true;
                const bool was_reachable = lint_reachable;
                bool warned = false;
                for (StmtPtr &stmt : body)
                {
                    if (!flow && was_reachable && !warned)
                    {
                        warn(stmt->line, stmt->column, "statement is unreachable", stmt->start,
                             stmt->start + 1, "unreachable-code");
                        warned = true;
                    }
                    lint_reachable = was_reachable && flow;
                    bool stmt_flow = compile_stmt(*stmt);
                    if (failed)
                    {
                        lint_reachable = was_reachable;
                        return false;
                    }
                    if (flow)
                    {
                        flow = stmt_flow;
                    }
                }
                lint_reachable = was_reachable;
                return flow;
            }

            struct CompiledFn
            {
                std::uint32_t index = 0;
                Stmt *stmt = nullptr;
                TypeBindings bindings;
            };
            std::vector<CompiledFn> function_ast;

            bool append_constant_words(const ConstantValue &value, std::vector<std::uint64_t> &words)
            {
                if (value.type == TypeKind::Bool)
                {
                    words.push_back(value.boolean ? 1u : 0u);
                    return true;
                }
                if (value.type == TypeKind::Int)
                {
                    std::uint64_t bits = 0;
                    std::memcpy(&bits, &value.integer, 8);
                    words.push_back(bits);
                    return true;
                }
                if (value.type == TypeKind::Float)
                {
                    std::uint64_t bits = 0;
                    std::memcpy(&bits, &value.floating, 8);
                    words.push_back(bits);
                    return true;
                }
                if (!type_index_valid(module, value.type))
                {
                    return false;
                }
                TypeForm form = type_form(module, value.type);
                if (form == TypeForm::Enum)
                {
                    words.push_back(value.tag);
                    return true;
                }
                if (form == TypeForm::Struct)
                {
                    words.insert(words.end(), value.words.begin(), value.words.end());
                    return true;
                }
                return false;
            }

            bool bind_attribute(const AttrUse &use, AttributeValue &out)
            {
                std::uint32_t index = 0;
                if (use.name == "formerly")
                {
                    auto existing = unit_attributes.find("formerly");
                    if (existing == unit_attributes.end())
                    {
                        AttributeTypeDecl decl;
                        decl.name = qualify("formerly");
                        decl.param_names.push_back("old_name");
                        decl.param_types.push_back(TypeKind::String);
                        index = static_cast<std::uint32_t>(module.attribute_types.size());
                        const std::string stored = decl.name;
                        module.attribute_types.push_back(std::move(decl));
                        unit_attributes.emplace("formerly", index);
                        unit_attributes.emplace(stored, index);
                    }
                    else
                    {
                        index = existing->second;
                    }
                }
                else
                {
                    auto found = unit_attributes.find(use.name);
                    if (found == unit_attributes.end())
                    {
                        return error(use.line, use.column, "unknown attribute '" + use.name + "'");
                    }
                    index = found->second;
                }
                note_import(use.name);
                const std::vector<std::string> param_names = module.attribute_types[index].param_names;
                const std::vector<TypeId> param_types = module.attribute_types[index].param_types;
                std::vector<char> filled(param_names.size(), 0);
                std::vector<ConstantValue> values(param_names.size());
                bool named = false;
                std::size_t positional = 0;
                for (const AttrArg &arg : use.args)
                {
                    std::size_t slot = 0;
                    if (arg.name.empty())
                    {
                        if (named)
                        {
                            return error(use.line, use.column,
                                         "positional argument follows a named argument");
                        }
                        if (positional >= param_names.size())
                        {
                            return error(use.line, use.column, "too many attribute arguments");
                        }
                        slot = positional++;
                    }
                    else
                    {
                        named = true;
                        bool matched = false;
                        for (std::size_t i = 0; i < param_names.size(); ++i)
                        {
                            if (param_names[i] == arg.name)
                            {
                                slot = i;
                                matched = true;
                                break;
                            }
                        }
                        if (!matched)
                        {
                            return error(use.line, use.column,
                                         "unknown attribute parameter '" + arg.name + "'");
                        }
                    }
                    if (filled[slot])
                    {
                        return error(use.line, use.column,
                                     "duplicate attribute argument '" + param_names[slot] + "'");
                    }
                    if (!arg.expr || !eval_constant(*arg.expr, param_types[slot], values[slot]))
                    {
                        return false;
                    }
                    filled[slot] = 1;
                }
                for (std::size_t i = 0; i < filled.size(); ++i)
                {
                    if (!filled[i])
                    {
                        return error(use.line, use.column,
                                     "missing attribute argument '" + param_names[i] + "'");
                    }
                }
                out.type_index = index;
                out.args.clear();
                for (std::size_t i = 0; i < param_names.size(); ++i)
                {
                    AttributeArgValue stored;
                    stored.name = param_names[i];
                    stored.value = std::move(values[i]);
                    out.args.push_back(std::move(stored));
                }
                return true;
            }

            bool is_formerly(std::uint32_t index) const
            {
                const std::string &name = module.attribute_types[index].name;
                return name == "formerly" ||
                       (name.size() >= 9 && name.compare(name.size() - 9, 9, ".formerly") == 0);
            }

            bool attach_attributes(const std::vector<AttrUse> &uses, bool allow_formerly,
                                   const std::string &simple_name, std::vector<AttributeValue> &out,
                                   std::vector<std::string> *formerly)
            {
                for (const AttrUse &use : uses)
                {
                    AttributeValue value;
                    if (!bind_attribute(use, value))
                    {
                        return false;
                    }
                    if (is_formerly(value.type_index))
                    {
                        if (!allow_formerly)
                        {
                            return error(use.line, use.column, "@formerly is not allowed here");
                        }
                        const std::string &old_name = value.args.empty() ? std::string()
                                                                         : value.args[0].value.string;
                        const std::string qualified = simple_name.find('.') == std::string::npos
                                                          ? module.name + "." + simple_name
                                                          : simple_name;
                        if (old_name.empty())
                        {
                            return error(use.line, use.column, "@formerly name must not be empty");
                        }
                        if (old_name == simple_name || old_name == qualified ||
                            old_name == qualify(simple_name))
                        {
                            return error(use.line, use.column,
                                         "@formerly name must differ from the current name");
                        }
                        if (formerly)
                        {
                            formerly->push_back(old_name);
                        }
                    }
                    out.push_back(std::move(value));
                }
                return true;
            }

            bool record_parameters(std::uint32_t index, const std::vector<Param> &params,
                                   bool has_self = false)
            {
                Function &fn = module.functions[index];
                const FunctionInfo &info = function_info[index];
                const std::size_t offset = has_self ? 1 : 0;
                fn.parameters.resize(params.size() + offset);
                if (has_self)
                {
                    fn.parameters[0].name = "self";
                }
                for (std::size_t p = 0; p < params.size(); ++p)
                {
                    const std::size_t slot = p + offset;
                    fn.parameters[slot].name = params[p].name;
                    if (slot < info.has_default.size() && info.has_default[slot] &&
                        info.default_const[slot] < module.constants.size())
                    {
                        fn.parameters[slot].has_default = true;
                        fn.parameters[slot].default_value = module.constants[info.default_const[slot]];
                    }
                    if (!attach_attributes(params[p].attributes, false, params[p].name,
                                           fn.parameters[slot].attributes, nullptr))
                    {
                        return false;
                    }
                }
                return true;
            }

            bool register_attribute_types(AstModule &ast)
            {
                for (StmtPtr &item_ptr : ast.items)
                {
                    Stmt &item = *item_ptr;
                    if (item.kind != StmtKind::AttributeDef)
                    {
                        continue;
                    }
                    if (item.name == "formerly")
                    {
                        return error_stmt(item, "'formerly' is a built-in attribute");
                    }
                    if (unit_attributes.find(item.name) != unit_attributes.end() ||
                        named_types.find(item.name) != named_types.end() ||
                        functions.find(item.name) != functions.end())
                    {
                        return error_stmt(item, "duplicate attribute '" + item.name + "'");
                    }
                    if (!is_camel_case(item.name))
                    {
                        warn_identifier(item, item.name, "camelCase");
                    }
                    AttributeTypeDecl decl;
                    decl.name = qualify(item.name);
                    for (const Param &param : item.params)
                    {
                        TypeId type = TypeKind::None;
                        if (!parse_type_name(param.type_name, type, param.line, param.column))
                        {
                            return false;
                        }
                        decl.param_names.push_back(param.name);
                        decl.param_types.push_back(type);
                    }
                    const std::uint32_t index =
                        static_cast<std::uint32_t>(module.attribute_types.size());
                    const std::string stored = decl.name;
                    module.attribute_types.push_back(std::move(decl));
                    unit_attributes.emplace(item.name, index);
                    unit_attributes.emplace(stored, index);
                    if (item.exported)
                    {
                        exported_attributes.insert(item.name);
                    }
                }
                return true;
            }

            bool apply_type_attributes(AstModule &ast)
            {
                for (StmtPtr &item_ptr : ast.items)
                {
                    Stmt &item = *item_ptr;
                    if (!item.type_parameters.empty()) continue;
                    if (item.kind != StmtKind::StructDef && item.kind != StmtKind::EnumDef &&
                        item.kind != StmtKind::ClassDef)
                    {
                        continue;
                    }
                    auto named = named_types.find(item.name);
                    if (named == named_types.end())
                    {
                        return error_stmt(item, "unknown type '" + item.name + "'");
                    }
                    ModuleType &desc = module.types[named->second.value];
                    if (!attach_attributes(item.attributes, true, item.name, desc.attributes,
                                           &desc.formerly))
                    {
                        return false;
                    }
                    desc.exported = item.exported;
                    if (item.kind == StmtKind::EnumDef)
                    {
                        desc.member_attributes.resize(desc.members.size());
                        desc.member_formerly.resize(desc.members.size());
                        for (std::size_t i = 0; i < desc.members.size() &&
                                                 i < item.member_attributes.size();
                             ++i)
                        {
                            if (!attach_attributes(item.member_attributes[i], true, desc.members[i],
                                                   desc.member_attributes[i],
                                                   &desc.member_formerly[i]))
                            {
                                return false;
                            }
                        }
                    }
                    if (item.kind == StmtKind::StructDef)
                    {
                        if (desc.fields.size() != item.params.size())
                        {
                            return error_stmt(item, "struct field count mismatch");
                        }
                        for (std::size_t i = 0; i < desc.fields.size(); ++i)
                        {
                            if (!attach_attributes(item.params[i].attributes, true,
                                                   desc.fields[i].name, desc.fields[i].attributes,
                                                   &desc.fields[i].formerly))
                            {
                                return false;
                            }
                        }
                    }
                }
                return true;
            }

            bool validate_template(const Stmt &item)
            {
                if (item.exported || item.is_extern)
                    return error_stmt(item, "generic declarations are private and cannot cross the host boundary");
                if (!item.attributes.empty())
                    return error_stmt(item, "generic declarations do not support attributes");
                std::unordered_set<std::string> seen;
                for (const auto &name : item.type_parameters)
                {
                    TypeKind ignored = TypeKind::None;
                    if (lucid::parse_type_name(name, ignored) || name == "Array" || name == "Map" ||
                        name == "Result" || name == "Handle" || !seen.insert(name).second)
                        return error_stmt(item, "invalid or duplicate type parameter '" + name + "'");
                }
                for (const auto &param : item.params)
                    if (param.default_value || !param.attributes.empty())
                        return error_stmt(item, "generic parameters and fields do not support defaults or attributes");
                return true;
            }

            bool layout_struct(TypeId id, const Stmt &stmt, const TypeBindings &bindings)
            {
                if (completed_struct_layouts.count(id.value)) return true;
                if (!active_struct_layouts.insert(id.value).second)
                    return error_stmt(stmt, "struct '" + stmt.name + "' contains a cycle");
                BindTypes scope(type_bindings, bindings);
                std::unordered_set<std::string> names;
                std::vector<StructFieldDesc> fields;
                std::uint16_t cursor = 0;
                for (const auto &param : stmt.params)
                {
                    if (param.name.empty() || !names.insert(param.name).second)
                        return error(param.line, param.column, "duplicate struct field '" + param.name + "'");
                    TypeId field_type = kTypeNone;
                    if (!parse_type_name(param.type_name, field_type, param.line, param.column)) return false;
                    if (!struct_field_allowed(field_type))
                        return error(param.line, param.column, "struct '" + stmt.name + "' field '" +
                                     param.name + "' cannot have type " + format_type(field_type));
                    std::uint16_t words = 1;
                    if (type_form(module, field_type) == TypeForm::Struct)
                    {
                        auto pending = pending_struct_layouts.find(field_type.value);
                        if (pending != pending_struct_layouts.end() &&
                            !layout_struct(field_type, *pending->second, {})) return false;
                        words = module.types[field_type.value].word_count;
                    }
                    if (static_cast<std::uint32_t>(cursor) + words > kStructMaxWords)
                        return error_stmt(stmt, "struct '" + stmt.name + "' exceeds 8 words");
                    StructFieldDesc field;
                    field.name = param.name;
                    field.type = field_type;
                    field.word_offset = cursor;
                    field.word_count = words;
                    fields.push_back(std::move(field));
                    cursor = static_cast<std::uint16_t>(cursor + words);
                }
                module.types[id.value].fields = std::move(fields);
                module.types[id.value].word_count = cursor;
                active_struct_layouts.erase(id.value);
                completed_struct_layouts.insert(id.value);
                return true;
            }

            std::string specialized_name(const Stmt &stmt, const TypeBindings &bindings) const
            {
                std::string name = qualify(stmt.name) + "<";
                for (const auto &param : stmt.type_parameters)
                {
                    if (name.back() != '<') name += ", ";
                    name += format_type(bindings.at(param));
                }
                return name + ">";
            }

            bool specialize_struct(const Stmt &stmt, const std::vector<std::string> &arguments,
                                   TypeId &out, std::uint32_t line, std::uint32_t column)
            {
                if (arguments.size() != stmt.type_parameters.size())
                    return error(line, column, "wrong number of type arguments for '" + stmt.name + "'");
                TypeBindings bindings;
                for (std::size_t i = 0; i < arguments.size(); ++i)
                {
                    TypeId arg = kTypeNone;
                    if (!parse_type_name(arguments[i], arg, line, column)) return false;
                    bindings.emplace(stmt.type_parameters[i], arg);
                }
                const auto name = specialized_name(stmt, bindings);
                if (auto existing = struct_specializations.find(name); existing != struct_specializations.end())
                {
                    out = existing->second;
                    if (active_struct_layouts.count(out.value))
                        return error_stmt(stmt, "struct '" + stmt.name + "' contains a cycle");
                    return true;
                }
                if (module.types.size() >= kMaxModuleTypes)
                    return error(line, column, "module exceeds 256 types");
                out = TypeId{static_cast<std::uint16_t>(module.types.size())};
                ModuleType desc;
                desc.form = TypeForm::Struct;
                desc.name = name;
                module.types.push_back(std::move(desc));
                struct_specializations.emplace(name, out);
                return layout_struct(out, stmt, bindings);
            }

            bool define_types(AstModule &ast)
            {
                std::vector<TypeId> structs;
                std::vector<std::pair<TypeId, const Stmt *>> payload_enums;
                for (const auto &item : ast.items)
                {
                    if (item->kind != StmtKind::StructDef || item->type_parameters.empty()) continue;
                    TypeKind ignored = TypeKind::None;
                    if (!validate_template(*item)) return false;
                    if (lucid::parse_type_name(item->name, ignored) || item->name == "Array" ||
                        item->name == "Map" || item->name == "Handle" || item->name == "Result" ||
                        !generic_structs.emplace(item->name, item.get()).second)
                        return error_stmt(*item, "duplicate or reserved type name '" + item->name + "'");
                }
                for (StmtPtr &item_ptr : ast.items)
                {
                    Stmt &item = *item_ptr;
                    if (item.kind == StmtKind::StructDef && !item.type_parameters.empty()) continue;
                    if (generic_structs.count(item.name))
                        return error_stmt(item, "name '" + item.name + "' is already used by a generic struct");
                    if (item.kind == StmtKind::HandleDef)
                    {
                        if (!is_pascal_case(item.name))
                        {
                            warn_identifier(item, item.name, "PascalCase");
                        }
                        TypeKind ignored = TypeKind::None;
                        if (lucid::parse_type_name(item.name, ignored) ||
                            named_types.find(item.name) != named_types.end())
                        {
                            return error_stmt(item, "duplicate type name '" + item.name + "'");
                        }
                        if (module.types.size() >= kMaxModuleTypes)
                        {
                            return error_stmt(item, "module exceeds 256 types");
                        }
                        ModuleType desc;
                        desc.form = TypeForm::Handle;
                        desc.name = qualify(item.name);
                        TypeId id{static_cast<std::uint16_t>(module.types.size())};
                        module.types.push_back(std::move(desc));
                        named_types.emplace(item.name, id);
                        if (item.exported)
                        {
                            exported_types.insert(item.name);
                        }
                        continue;
                    }
                    if (item.kind != StmtKind::StructDef && item.kind != StmtKind::EnumDef &&
                        item.kind != StmtKind::ClassDef)
                    {
                        continue;
                    }
                    if (item.kind == StmtKind::ClassDef)
                    {
                        if (!is_pascal_case(item.name))
                        {
                            warn_identifier(item, item.name, "PascalCase");
                        }
                        if (item.name == "Some" || item.name == "Ok" || item.name == "Err")
                        {
                            return error_stmt(item, "name '" + item.name + "' is reserved");
                        }
                        TypeKind ignored = TypeKind::None;
                        if (lucid::parse_type_name(item.name, ignored) ||
                            named_types.find(item.name) != named_types.end())
                        {
                            return error_stmt(item, "duplicate type name '" + item.name + "'");
                        }
                        if (module.types.size() >= kMaxModuleTypes)
                        {
                            return error_stmt(item, "module exceeds 256 types");
                        }
                        ModuleType desc;
                        desc.form = TypeForm::Class;
                        desc.name = qualify(item.name);
                        desc.base = 0xFFFF;
                        if (!item.type_name.empty())
                        {
                            auto base = named_types.find(item.type_name);
                            if (base == named_types.end() || !is_class_type(module, base->second))
                            {
                                return error_stmt(item, "unknown base class '" + item.type_name + "'");
                            }
                            note_import(item.type_name);
                            desc.base = base->second.value;
                        }
                        TypeId id{static_cast<std::uint16_t>(module.types.size())};
                        module.types.push_back(std::move(desc));
                        named_types.emplace(item.name, id);
                        classes.emplace(item.name, ClassInfo{id, 0xFFFFFFFFu});
                        if (item.exported)
                        {
                            exported_types.insert(item.name);
                        }
                        continue;
                    }
                    if (!is_pascal_case(item.name))
                    {
                        warn_identifier(item, item.name, "PascalCase");
                    }
                    if (item.name == "Some" || item.name == "Ok" || item.name == "Err")
                    {
                        return error_stmt(item, "name '" + item.name + "' is reserved");
                    }
                    TypeKind ignored = TypeKind::None;
                    if (lucid::parse_type_name(item.name, ignored) ||
                        named_types.find(item.name) != named_types.end())
                    {
                        return error_stmt(item, "duplicate type name '" + item.name + "'");
                    }
                    if (module.types.size() >= kMaxModuleTypes)
                    {
                        return error_stmt(item, "module exceeds 256 types");
                    }
                    ModuleType desc;
                    desc.name = qualify(item.name);
                    if (item.kind == StmtKind::EnumDef)
                    {
                        const bool has_payload = std::any_of(item.enum_payloads.begin(), item.enum_payloads.end(),
                            [](const Param &payload) { return !payload.type_name.empty(); });
                        desc.form = has_payload ? TypeForm::Variant : TypeForm::Enum;
                        desc.word_count = has_payload ? 0 : 1;
                        if (item.names.empty())
                        {
                            return error_stmt(item, "enum '" + item.name +
                                                         "' requires at least one member");
                        }
                        if (has_payload && item.names.size() > kMaxModuleTypes)
                            return error_stmt(item, "payload enum exceeds 256 members");
                        if (item.names.size() > 4096)
                            return error_stmt(item, "enum exceeds 4096 members");
                        std::unordered_set<std::string> members;
                        for (const std::string &member : item.names)
                        {
                            if (!is_pascal_case(member))
                            {
                                warn_identifier(item, member, "PascalCase");
                            }
                            if (member.empty() || !members.insert(member).second)
                            {
                                return error_stmt(item, "duplicate enum member '" + member + "'");
                            }
                            desc.members.push_back(member);
                        }
                        if (has_payload)
                            desc.children.resize(item.names.size(), kTypeNone);
                    }
                    else
                    {
                        desc.form = TypeForm::Struct;
                    }
                    TypeId id{static_cast<std::uint16_t>(module.types.size())};
                    if (item.kind == StmtKind::StructDef)
                    {
                        pending_struct_layouts.emplace(id.value, &item);
                        structs.push_back(id);
                    }
                    if (desc.form == TypeForm::Variant) payload_enums.emplace_back(id, &item);
                    module.types.push_back(std::move(desc));
                    named_types.emplace(item.name, id);
                    if (item.exported)
                    {
                        exported_types.insert(item.name);
                    }
                }

                for (const auto id : structs)
                    if (!layout_struct(id, *pending_struct_layouts.at(id.value), {})) return false;
                for (const auto &[id, stmt] : payload_enums)
                {
                    for (std::size_t i = 0; i < stmt->enum_payloads.size(); ++i)
                    {
                        const auto &param = stmt->enum_payloads[i];
                        if (param.type_name.empty()) continue;
                        TypeId type = kTypeNone;
                        if (!parse_type_name(param.type_name, type, param.line, param.column)) return false;
                        if (type == kTypeNone || (!is_primitive(type) && !struct_field_allowed(type)))
                            return error(param.line, param.column,
                                         "enum payload must be a scalar, a tag-only enum, or a fixed-layout struct",
                                         param.type_span.start, param.type_span.end);
                        module.types[id.value].children[i] = type;
                    }
                }
                if (!register_attribute_types(ast))
                {
                    return false;
                }
                return apply_type_attributes(ast);
            }

            bool declare_class(Stmt &item)
            {
                auto class_it = classes.find(item.name);
                if (class_it == classes.end())
                {
                    return error_stmt(item, "unknown class '" + item.name + "'");
                }
                TypeId id = class_it->second.type;
                ModuleType &desc = module.types[id.value];
                if (desc.base != 0xFFFF)
                {
                    const ModuleType &base = module.types[desc.base];
                    desc.fields = base.fields;
                    desc.members = base.members;
                    desc.methods = base.methods;
                    for (const auto &entry : classes)
                    {
                        if (entry.second.type.value == desc.base)
                        {
                            class_it->second.init_function = entry.second.init_function;
                            break;
                        }
                    }
                }
                std::size_t inherited_methods = desc.members.size();
                std::unordered_set<std::string> field_names;
                for (const StructFieldDesc &field : desc.fields)
                {
                    field_names.insert(field.name);
                }
                std::unordered_set<std::string> declared_methods;
                for (StmtPtr &member_ptr : item.body)
                {
                    Stmt &member = *member_ptr;
                    if (member.kind != StmtKind::State)
                    {
                        continue;
                    }
                    if (!field_names.insert(member.name).second)
                    {
                        return error_stmt(member, "duplicate field '" + member.name + "'");
                    }
                    TypeId field_type = TypeKind::None;
                    if (!parse_type_name(member.type_name, field_type, member.line, member.column))
                    {
                        return false;
                    }
                    if (!member.expr)
                    {
                        return error_stmt(member, "class field '" + member.name +
                                                      "' requires a constant default");
                    }
                    ConstantValue value;
                    if (!eval_constant(*member.expr, field_type, value))
                    {
                        return false;
                    }
                    std::uint32_t constant = add_constant(std::move(value));
                    if (constant > 0xFFFF)
                    {
                        return error_stmt(member, "too many constants");
                    }
                    StructFieldDesc field;
                    field.name = member.name;
                    field.type = field_type;
                    field.word_offset = static_cast<std::uint16_t>(constant);
                    field.word_count = 0;
                    if (!attach_attributes(member.attributes, true, member.name, field.attributes,
                                           &field.formerly))
                    {
                        return false;
                    }
                    module.types[id.value].fields.push_back(std::move(field));
                }
                for (StmtPtr &member_ptr : item.body)
                {
                    Stmt &member = *member_ptr;
                    if (member.kind != StmtKind::FunctionDef)
                    {
                        if (member.kind != StmtKind::State)
                        {
                            return error_stmt(member, "class body only allows fields and methods");
                        }
                        continue;
                    }
                    if (!declared_methods.insert(member.name).second)
                    {
                        return error_stmt(member, "duplicate method '" + member.name + "'");
                    }
                    if (!is_camel_case(member.name))
                    {
                        warn_identifier(member, member.name, "camelCase");
                    }
                    bool is_init = member.name == "init";
                    TypeId ret = TypeKind::None;
                    if (!parse_type_name(member.type_name, ret, member.line, member.column))
                    {
                        return false;
                    }
                    if (is_init && ret != TypeKind::None)
                    {
                        return error_stmt(member, "init must return Void");
                    }
                    FunctionSig sig;
                    sig.ret = ret;
                    sig.params.push_back(id);
                    for (const Param &param : member.params)
                    {
                        TypeId param_type = TypeKind::None;
                        if (!parse_type_name(param.type_name, param_type, param.line, param.column))
                        {
                            return false;
                        }
                        sig.params.push_back(param_type);
                    }
                    int slot = method_slot(id, member.name);
                    if (slot >= 0 && static_cast<std::size_t>(slot) < inherited_methods && !is_init)
                    {
                        const FunctionSig &previous =
                            module.functions[module.types[id.value].methods[static_cast<std::size_t>(slot)]]
                                .signature;
                        if (previous.ret != sig.ret || previous.params.size() != sig.params.size())
                        {
                            return error_stmt(member, "override of '" + member.name +
                                                          "' changes the signature");
                        }
                        for (std::size_t p = 1; p < sig.params.size(); ++p)
                        {
                            if (previous.params[p] != sig.params[p])
                            {
                                return error_stmt(member, "override of '" + member.name +
                                                              "' changes the signature");
                            }
                        }
                    }
                    std::string qualified = item.name + "." + member.name;
                    Function fn;
                    fn.name = qualify(item.name) + "." + member.name;
                    fn.signature = sig;
                    std::uint32_t index = static_cast<std::uint32_t>(module.functions.size());
                    module.functions.push_back(std::move(fn));
                    FunctionInfo info;
                    info.index = index;
                    info.sig = sig;
                    info.has_default.assign(sig.params.size(), 0);
                    info.default_const.assign(sig.params.size(), 0);
                    for (std::size_t p = 0; p < member.params.size(); ++p)
                    {
                        if (!member.params[p].default_value)
                        {
                            continue;
                        }
                        ConstantValue value;
                        if (!eval_constant(*member.params[p].default_value, sig.params[p + 1], value))
                        {
                            return false;
                        }
                        info.has_default[p + 1] = 1;
                        info.default_const[p + 1] = add_constant(value);
                    }
                    for (std::size_t p = 1; p < info.has_default.size(); ++p)
                    {
                        if (info.has_default[p])
                        {
                            continue;
                        }
                        for (std::size_t earlier = 1; earlier < p; ++earlier)
                        {
                            if (info.has_default[earlier])
                            {
                                return error_stmt(member, "default arguments must be trailing");
                            }
                        }
                    }
                    functions[qualified] = info;
                    function_info[index] = info;
                    const std::string stored_name = qualify(item.name) + "." + member.name;
                    if (stored_name != qualified)
                    {
                        functions[stored_name] = info;
                    }
                    if (slot >= 0)
                    {
                        module.types[id.value].methods[static_cast<std::size_t>(slot)] =
                            static_cast<std::uint16_t>(index);
                    }
                    else
                    {
                        module.types[id.value].members.push_back(member.name);
                        module.types[id.value].methods.push_back(static_cast<std::uint16_t>(index));
                    }
                    MethodMeta meta;
                    meta.class_type = id;
                    meta.is_init = is_init;
                    meta.needs_super = is_init && module.types[id.value].base != 0xFFFF &&
                                       class_it->second.init_function != 0xFFFFFFFFu;
                    method_meta[index] = meta;
                    if (is_init)
                    {
                        class_it->second.init_function = index;
                    }
                    function_ast.push_back(CompiledFn{index, &member});
                    if (!attach_attributes(member.attributes, true, member.name,
                                           module.functions[index].attributes,
                                           &module.functions[index].formerly) ||
                        !record_parameters(index, member.params, true))
                    {
                        return false;
                    }
                }
                return true;
            }

            void begin_unit(const std::string &name, bool is_root)
            {
                unit_name = name;
                unit_is_root = is_root;
                functions.clear();
                imports.clear();
                states.clear();
                named_types.clear();
                classes.clear();
                exported_types.clear();
                exported_attributes.clear();
                unit_attributes.clear();
                visible_modules.clear();
                imported_bindings.clear();
                locals.clear();
                narrowed.clear();
                type_bindings.clear();
                generic_structs.clear();
                generic_functions.clear();
                struct_specializations.clear();
                function_specializations.clear();
                pending_struct_layouts.clear();
                active_struct_layouts.clear();
                completed_struct_layouts.clear();
            }

            void publish_unit()
            {
                UnitExports exp;
                for (const auto &entry : functions)
                {
                    if (entry.second.exported && entry.first.find('.') == std::string::npos &&
                        std::none_of(imported_bindings.begin(), imported_bindings.end(),
                                     [&](const BindingUse &b) { return b.name == entry.first; }))
                    {
                        exp.functions.emplace(entry.first, entry.second);
                    }
                }
                for (const std::string &name : exported_types)
                {
                    auto named = named_types.find(name);
                    if (named != named_types.end())
                    {
                        exp.types.emplace(name, named->second);
                    }
                    auto klass = classes.find(name);
                    if (klass != classes.end())
                    {
                        exp.classes.emplace(name, klass->second);
                    }
                }
                for (const auto &entry : states)
                    if (std::none_of(imported_bindings.begin(), imported_bindings.end(),
                                     [&](const BindingUse &b) { return b.name == entry.first; }))
                        exp.states.insert(entry);
                for (const std::string &name : exported_attributes)
                {
                    auto found = unit_attributes.find(name);
                    if (found != unit_attributes.end())
                    {
                        exp.attributes.emplace(name, found->second);
                    }
                }
                unit_exports[unit_name] = std::move(exp);
            }

            bool bind_imports(AstModule &ast)
            {
                std::unordered_set<std::string> declarations;
                std::unordered_set<std::string> bindings;
                for (const auto &item : ast.items)
                    if (item->kind != StmtKind::Import)
                        declarations.insert(item->name);
                auto bind = [&](const Stmt &item, const std::string &name, const ImportAlias &alias,
                                std::uint32_t original_start) {
                    const auto start = alias.name.empty() ? original_start : alias.start;
                    const auto column = item.column + start - item.start;
                    const auto end = start + static_cast<std::uint32_t>(name.size());
                    TypeKind ignored = TypeKind::None;
                    if (!alias.name.empty() &&
                        (lucid::parse_type_name(name, ignored) || name == "state" ||
                         name == "Some" || name == "Ok" || name == "Err" || name == "self"))
                        return error(item.line, column, "import alias '" + name + "' is reserved", start, end);
                    if (declarations.count(name) || !bindings.insert(name).second)
                        return error(item.line, column, "name '" + name + "' is already used", start, end);
                    imported_bindings.push_back({name, item.line, column, start});
                    return true;
                };
                for (StmtPtr &item_ptr : ast.items)
                {
                    Stmt &item = *item_ptr;
                    if (item.kind != StmtKind::Import)
                    {
                        continue;
                    }
                    auto found = unit_exports.find(item.name);
                    if (found == unit_exports.end())
                    {
                        return error_stmt(item, "unknown module '" + item.name + "'");
                    }
                    if (item.names.empty())
                    {
                        const std::string &name = item.module_alias.name.empty()
                                                      ? item.name : item.module_alias.name;
                        if (item.module_alias.name.empty())
                        {
                            auto existing = visible_modules.find(name);
                            if (existing != visible_modules.end() && existing->second == item.name)
                                continue; // a repeated ordinary module import is idempotent
                        }
                        if (!bind(item, name, item.module_alias, item.name_start))
                            return false;
                        visible_modules.emplace(name, item.name);
                        for (const auto &type : found->second.types)
                        {
                            named_types[name + "." + type.first] = type.second;
                        }
                        for (const auto &klass : found->second.classes)
                        {
                            classes[name + "." + klass.first] = klass.second;
                            const std::string &stored = module.types[klass.second.type.value].name;
                            classes[stored] = klass.second;
                        }
                        for (const auto &attribute : found->second.attributes)
                        {
                            unit_attributes[name + "." + attribute.first] = attribute.second;
                        }
                        continue;
                    }
                    for (std::size_t i = 0; i < item.names.size(); ++i)
                    {
                        const auto &symbol = item.names[i];
                        const auto &alias = item.import_aliases[i];
                        const auto &name = alias.name.empty() ? symbol : alias.name;
                        if (!bind(item, name, alias, item.name_starts[i]))
                            return false;
                        auto fn = found->second.functions.find(symbol);
                        if (fn != found->second.functions.end())
                        {
                            functions.emplace(name, fn->second);
                            continue;
                        }
                        auto type = found->second.types.find(symbol);
                        if (type != found->second.types.end())
                        {
                            named_types.emplace(name, type->second);
                            auto klass = found->second.classes.find(symbol);
                            if (klass != found->second.classes.end())
                            {
                                classes.emplace(name, klass->second);
                                classes[module.types[klass->second.type.value].name] = klass->second;
                            }
                            continue;
                        }
                        auto state = found->second.states.find(symbol);
                        if (state != found->second.states.end() && state->second.exported)
                        {
                            states.emplace(name, state->second);
                            continue;
                        }
                        auto attribute = found->second.attributes.find(symbol);
                        if (attribute != found->second.attributes.end())
                        {
                            unit_attributes.emplace(name, attribute->second);
                            continue;
                        }
                        return error_stmt(item, "'" + symbol + "' is not exported by '" + item.name +
                                                    "'");
                    }
                }
                return true;
            }

            bool build_declarations(AstModule &ast)
            {
                if (!bind_imports(ast))
                {
                    return false;
                }
                if (!define_types(ast))
                {
                    return false;
                }
                for (const auto &item : ast.items)
                {
                    if (item->type_parameters.empty() || item->kind == StmtKind::StructDef) continue;
                    if (!validate_template(*item)) return false;
                    if (named_types.count(item->name) || !generic_functions.emplace(item->name, item.get()).second)
                        return error_stmt(*item, "name '" + item->name + "' is already used");
                }
                auto conflicts_with_type = [&](const Stmt &item) {
                    if (item.name == "Some" || item.name == "Ok" || item.name == "Err")
                    {
                        error_stmt(item, "name '" + item.name + "' is reserved");
                        return true;
                    }
                    if (named_types.find(item.name) == named_types.end())
                    {
                        return false;
                    }
                    error_stmt(item, "name '" + item.name + "' is already used by a type");
                    return true;
                };
                auto boundary_signature = [&](const Stmt &item, const FunctionSig &sig,
                                              const char *what) {
                    for (TypeId type : sig.params)
                    {
                        if (!is_abi_type(module, type))
                        {
                            return error_stmt(item, std::string(what) +
                                                        " parameter type is not boundary-compatible");
                        }
                    }
                    if (!is_abi_type(module, sig.ret))
                    {
                        return error_stmt(item, std::string(what) +
                                                    " return type is not boundary-compatible");
                    }
                    return true;
                };
                for (StmtPtr &item_ptr : ast.items)
                {
                    Stmt &item = *item_ptr;
                    if (!item.type_parameters.empty()) continue;
                    if (generic_functions.count(item.name))
                        return error_stmt(item, "name '" + item.name + "' is already used by a generic function");
                    if (item.kind == StmtKind::Import || item.kind == StmtKind::HandleDef)
                    {
                        continue;
                    }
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
                        if (conflicts_with_type(item))
                        {
                            return false;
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
                        TypeId type = TypeKind::None;
                        if (!parse_type_name(item.type_name, type, item.line, item.column))
                        {
                            return false;
                        }
                        StateField field;
                        field.name = qualify(item.name);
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
                        if (type_contains_runtime_only_value(type))
                        {
                            return error_stmt(item, "class values and payload enums cannot be module state");
                        }
                        field.serializable = is_serializable_type(module, type);
                        field.abi_compatible = is_abi_type(module, type);
                        if (!attach_attributes(item.attributes, true, item.name, field.attributes,
                                               &field.formerly))
                        {
                            return false;
                        }
                        StateSpan span;
                        span.name = item.name;
                        span.start = item.start;
                        span.line = item.line;
                        span.column = item.column;
                        span.formerly = field.formerly;
                        span.type = type;
                        state_spans.push_back(std::move(span));
                        std::uint32_t index = static_cast<std::uint32_t>(module.states.size());
                        module.states.push_back(std::move(field));
                        states[item.name] = StateInfo{index, type, item.is_const, item.exported};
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
                        if (conflicts_with_type(item))
                        {
                            return false;
                        }
                        FunctionSig sig;
                        if (!parse_signature(item, sig))
                        {
                            return false;
                        }
                        if (!boundary_signature(item, sig, "extern"))
                        {
                            return false;
                        }
                        HostImport imp;
                        imp.name = qualify(item.name);
                        imp.signature = sig;
                        if (!attach_attributes(item.attributes, false, item.name, imp.attributes,
                                               nullptr))
                        {
                            return false;
                        }
                        imp.parameters.resize(item.params.size());
                        for (std::size_t p = 0; p < item.params.size(); ++p)
                        {
                            imp.parameters[p].name = item.params[p].name;
                            if (item.params[p].default_value)
                            {
                                if (!eval_constant(*item.params[p].default_value, sig.params[p],
                                                   imp.parameters[p].default_value))
                                {
                                    return false;
                                }
                                imp.parameters[p].has_default = true;
                            }
                            if (!attach_attributes(item.params[p].attributes, false,
                                                   item.params[p].name, imp.parameters[p].attributes,
                                                   nullptr))
                            {
                                return false;
                            }
                        }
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
                        if (conflicts_with_type(item))
                        {
                            return false;
                        }
                        FunctionSig sig;
                        if (!parse_signature(item, sig))
                        {
                            return false;
                        }
                        if (unit_is_root && item.exported && !boundary_signature(item, sig, "export"))
                        {
                            return false;
                        }
                        Function fn;
                        fn.name = qualify(item.name);
                        fn.signature = sig;
                        std::uint32_t index = static_cast<std::uint32_t>(module.functions.size());
                        module.functions.push_back(std::move(fn));
                        FunctionInfo info;
                        info.index = index;
                        info.sig = sig;
                        info.has_default.assign(sig.params.size(), 0);
                        info.default_const.assign(sig.params.size(), 0);
                        for (std::size_t p = 0; p < item.params.size() && p < sig.params.size(); ++p)
                        {
                            if (!item.params[p].default_value)
                            {
                                continue;
                            }
                            ConstantValue value;
                            if (!eval_constant(*item.params[p].default_value, sig.params[p], value))
                            {
                                return false;
                            }
                            info.has_default[p] = 1;
                            info.default_const[p] = add_constant(value);
                        }
                        info.exported = item.exported;
                        function_info[index] = info;
                        functions[item.name] = std::move(info);
                        if (!attach_attributes(item.attributes, false, item.name,
                                               module.functions[index].attributes,
                                               &module.functions[index].formerly) ||
                            !record_parameters(index, item.params))
                        {
                            return false;
                        }
                        if (unit_is_root && item.exported)
                        {
                            Export ex;
                            ex.name = item.name;
                            ex.function = index;
                            module.exports.push_back(std::move(ex));
                        }
                        function_ast.push_back(CompiledFn{index, &item});
                        continue;
                    }
                    if (item.kind == StmtKind::StructDef || item.kind == StmtKind::EnumDef ||
                        item.kind == StmtKind::AttributeDef)
                    {
                        continue;
                    }
                    if (item.kind == StmtKind::ClassDef)
                    {
                        if (!declare_class(item))
                        {
                            return false;
                        }
                        continue;
                    }
                    error_stmt(item, "declaration is not allowed at top level");
                    return false;
                }
                return true;
            }

            ConstantValue zero_value(TypeId type)
            {
                if (type == TypeKind::Bool)
                {
                    return ConstantValue::bool_value(false);
                }
                if (type == TypeKind::Int)
                {
                    return ConstantValue::int_value(0);
                }
                if (type == TypeKind::Float)
                {
                    return ConstantValue::float_value(0.0);
                }
                if (type == TypeKind::String)
                {
                    return ConstantValue::string_value("");
                }
                    if (type_index_valid(module, type) &&
                        (module.types[type.value].form == TypeForm::Function ||
                         module.types[type.value].form == TypeForm::Handle))
                    {
                        ConstantValue value;
                        value.type = type;
                        return value;
                    }
                    if (type_index_valid(module, type))
                    {
                        const ModuleType &desc = module.types[type.value];
                        if (desc.form == TypeForm::Enum)
                    {
                        ConstantValue value;
                        value.type = type;
                        value.tag = 0;
                        return value;
                    }
                    if (desc.form == TypeForm::Struct)
                    {
                        ConstantValue value;
                        value.type = type;
                        value.words.assign(desc.word_count, 0);
                        return value;
                    }
                    if (desc.form == TypeForm::Array || desc.form == TypeForm::Map)
                    {
                        ConstantValue value;
                        value.type = type;
                        return value;
                    }
                    if (desc.form == TypeForm::Optional)
                    {
                        ConstantValue value;
                        value.type = type;
                        value.tag = 0;
                        return value;
                    }
                    if (desc.form == TypeForm::Result)
                    {
                        ConstantValue value;
                        value.type = type;
                        value.tag = 0;
                        value.items.push_back(zero_value(desc.children[1]));
                        return value;
                    }
                }
                return ConstantValue::none_value();
            }

            bool eval_constant(Expr &expr, TypeId expected, ConstantValue &out)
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
                    if (expected == TypeKind::None)
                    {
                        out = ConstantValue::none_value();
                        return true;
                    }
                    if (is_optional_type(expected))
                    {
                        out.type = expected;
                        out.tag = 0;
                        return true;
                    }
                    return error_expr(expr, std::string("expected ") + type_name(expected) +
                                                 " constant but found None");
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
                if (expr.kind == ExprKind::Call &&
                    (expr.text == "Ok" || expr.text == "Err") && is_result_type(expected))
                {
                    if (expr.children.size() != 1)
                    {
                        return error_expr(expr, expr.text + " expects 1 argument");
                    }
                    TypeId payload = expr.text == "Ok" ? result_ok(expected) : result_err(expected);
                    ConstantValue inner;
                    if (!eval_constant(*expr.children[0], payload, inner))
                    {
                        return false;
                    }
                    out.type = expected;
                    out.tag = expr.text == "Ok" ? 1 : 0;
                    out.items.push_back(std::move(inner));
                    return true;
                }
                if (expr.kind == ExprKind::Call && expr.text == "Some" && is_optional_type(expected))
                {
                    if (expr.children.size() != 1)
                    {
                        return error_expr(expr, "Some expects 1 argument");
                    }
                    ConstantValue inner;
                    if (!eval_constant(*expr.children[0], optional_inner(expected), inner))
                    {
                        return false;
                    }
                    out.type = expected;
                    out.tag = 1;
                    out.items.push_back(std::move(inner));
                    return true;
                }
                if (expr.kind == ExprKind::TupleLiteral && type_index_valid(module, expected) &&
                    type_form(module, expected) == TypeForm::Tuple)
                {
                    const ModuleType &desc = module.types[expected.value];
                    if (expr.children.size() != desc.children.size())
                    {
                        return error_expr(expr, "tuple constant length mismatch");
                    }
                    ConstantValue value;
                    value.type = expected;
                    for (std::size_t i = 0; i < expr.children.size(); ++i)
                    {
                        ConstantValue part;
                        if (!eval_constant(*expr.children[i], desc.children[i], part))
                        {
                            return false;
                        }
                        value.items.push_back(std::move(part));
                    }
                    out = std::move(value);
                    return true;
                }
                if (expr.kind == ExprKind::ArrayLiteral && is_array_type(expected))
                {
                    ConstantValue value;
                    value.type = expected;
                    TypeId element = array_element(expected);
                    for (const ExprPtr &child : expr.children)
                    {
                        ConstantValue part;
                        if (!eval_constant(*child, element, part))
                        {
                            return false;
                        }
                        value.items.push_back(std::move(part));
                    }
                    out = std::move(value);
                    return true;
                }
                if (expr.kind == ExprKind::Call && expr.children.empty() &&
                    ((expr.text == "Array" && is_array_type(expected)) ||
                     (expr.text == "Map" && is_map_type(expected))))
                {
                    out.type = expected;
                    return true;
                }
                if (expr.kind == ExprKind::Call && type_index_valid(module, expected) &&
                    type_form(module, expected) == TypeForm::Struct &&
                    names_type(expected, expr.text))
                {
                    const ModuleType &desc = module.types[expected.value];
                    if (expr.children.size() != desc.fields.size())
                    {
                        return error_expr(expr, "struct '" + desc.name + "' expects " +
                                                     std::to_string(desc.fields.size()) +
                                                     " arguments");
                    }
                    ConstantValue value;
                    value.type = expected;
                    for (std::size_t i = 0; i < expr.children.size(); ++i)
                    {
                        ConstantValue part;
                        if (!eval_constant(*expr.children[i], desc.fields[i].type, part))
                        {
                            return false;
                        }
                        if (!append_constant_words(part, value.words))
                        {
                            return error_expr(*expr.children[i],
                                              "struct field default is not a constant word");
                        }
                    }
                    out = std::move(value);
                    return true;
                }
                if (expr.kind == ExprKind::Member && type_index_valid(module, expected) &&
                    type_form(module, expected) == TypeForm::Enum && expr.children.size() == 1 &&
                    expr.children[0]->kind == ExprKind::Name &&
                    names_type(expected, expr.children[0]->text))
                {
                    const ModuleType &desc = module.types[expected.value];
                    for (std::size_t i = 0; i < desc.members.size(); ++i)
                    {
                        if (desc.members[i] == expr.text)
                        {
                            out.type = expected;
                            out.tag = static_cast<std::uint16_t>(i);
                            return true;
                        }
                    }
                    return error_expr(expr, "enum '" + desc.name + "' has no member '" + expr.text +
                                                 "'");
                }
                return error_expr(expr, "state default must be a constant literal");
            }

            bool split_function_syntax(const std::string &name, std::string &params,
                                       std::string &ret) const
            {
                int depth = 0;
                for (std::size_t i = 0; i + 4 <= name.size(); ++i)
                {
                    char c = name[i];
                    if (c == '(' || c == '<')
                    {
                        ++depth;
                        continue;
                    }
                    if ((c == ')' || c == '>') && depth > 0)
                    {
                        --depth;
                        continue;
                    }
                    if (depth == 0 && name.compare(i, 4, " -> ") == 0)
                    {
                        params = trim_copy(name.substr(0, i));
                        ret = trim_copy(name.substr(i + 4));
                        return !params.empty() && !ret.empty();
                    }
                }
                return false;
            }

            std::vector<std::string> split_type_list(std::string text) const
            {
                text = trim_copy(text);
                if (text == "()")
                {
                    return {};
                }
                if (text.size() >= 2 && text.front() == '(' && text.back() == ')')
                {
                    int depth = 0;
                    bool wraps = true;
                    for (std::size_t i = 0; i < text.size(); ++i)
                    {
                        char c = text[i];
                        if (c == '(' || c == '<')
                        {
                            ++depth;
                        }
                        else if ((c == ')' || c == '>') && depth > 0)
                        {
                            --depth;
                            if (depth == 0 && i + 1 != text.size())
                            {
                                wraps = false;
                            }
                        }
                    }
                    if (wraps && depth == 0)
                    {
                        text = trim_copy(text.substr(1, text.size() - 2));
                    }
                }
                std::vector<std::string> parts;
                if (text.empty())
                {
                    return parts;
                }
                std::string piece;
                int depth = 0;
                for (char c : text)
                {
                    if (c == '(' || c == '<')
                    {
                        ++depth;
                    }
                    else if ((c == ')' || c == '>') && depth > 0)
                    {
                        --depth;
                    }
                    if (c == ',' && depth == 0)
                    {
                        std::string item = trim_copy(piece);
                        if (!item.empty())
                        {
                            parts.push_back(item);
                        }
                        piece.clear();
                        continue;
                    }
                    piece.push_back(c);
                }
                std::string item = trim_copy(piece);
                if (!item.empty())
                {
                    parts.push_back(item);
                }
                return parts;
            }

            bool intern_function(const FunctionSig &sig, TypeId &out, std::uint32_t line,
                                 std::uint32_t column)
            {
                for (std::size_t i = 0; i < module.types.size(); ++i)
                {
                    const ModuleType &desc = module.types[i];
                    if (desc.form != TypeForm::Function ||
                        desc.children.size() != sig.params.size() + 1 ||
                        desc.children.back() != sig.ret)
                    {
                        continue;
                    }
                    bool match = true;
                    for (std::size_t p = 0; match && p < sig.params.size(); ++p)
                    {
                        match = desc.children[p] == sig.params[p];
                    }
                    if (match)
                    {
                        out = TypeId{static_cast<std::uint16_t>(i)};
                        return true;
                    }
                }
                if (module.types.size() >= 256)
                {
                    return error(line, column, "module type table exceeds 256 types");
                }
                ModuleType desc;
                desc.form = TypeForm::Function;
                desc.children = sig.params;
                desc.children.push_back(sig.ret);
                out = TypeId{static_cast<std::uint16_t>(module.types.size())};
                module.types.push_back(std::move(desc));
                return true;
            }

            bool parse_function_type(const std::string &params_text, const std::string &return_text,
                                     TypeId &out, std::uint32_t line, std::uint32_t column)
            {
                FunctionSig sig;
                for (const std::string &param : split_type_list(params_text))
                {
                    TypeId type = TypeKind::None;
                    if (!parse_type_name(param, type, line, column))
                    {
                        return false;
                    }
                    sig.params.push_back(type);
                }
                if (!parse_type_name(return_text, sig.ret, line, column))
                {
                    return false;
                }
                return intern_function(sig, out, line, column);
            }

            void note_cell(std::uint16_t slot)
            {
                Function &fn = module.functions[current_index];
                current = &fn;
                for (std::uint16_t existing : fn.cell_slots)
                {
                    if (existing == slot)
                    {
                        return;
                    }
                }
                fn.cell_slots.push_back(slot);
            }

            bool expr_captures(const Expr &expr, const std::string &name,
                               const std::unordered_set<std::string> &shadow)
            {
                if (expr.kind == ExprKind::Lambda)
                {
                    std::unordered_set<std::string> inner = shadow;
                    for (const std::string &param : expr.names)
                    {
                        inner.insert(param);
                    }
                    for (const ExprPtr &child : expr.children)
                    {
                        if (child && expr_captures(*child, name, inner))
                        {
                            return true;
                        }
                    }
                    return false;
                }
                if ((expr.kind == ExprKind::Name || expr.kind == ExprKind::Call) &&
                    expr.text == name && shadow.find(name) == shadow.end())
                {
                    return true;
                }
                for (const ExprPtr &child : expr.children)
                {
                    if (child && expr_captures(*child, name, shadow))
                    {
                        return true;
                    }
                }
                return false;
            }

            bool stmt_captures(const Stmt &stmt, const std::string &name,
                               const std::unordered_set<std::string> &shadow)
            {
                if (stmt.kind == StmtKind::For)
                {
                    if (stmt.expr && expr_captures(*stmt.expr, name, shadow))
                    {
                        return true;
                    }
                    std::unordered_set<std::string> inner = shadow;
                    for (const std::string &loop_name : stmt.names)
                    {
                        inner.insert(loop_name);
                    }
                    return block_captures(stmt.body, name, inner);
                }
                if (stmt.expr && expr_captures(*stmt.expr, name, shadow))
                {
                    return true;
                }
                if (stmt.target && expr_captures(*stmt.target, name, shadow))
                {
                    return true;
                }
                if (block_captures(stmt.body, name, shadow) ||
                    block_captures(stmt.else_body, name, shadow))
                {
                    return true;
                }
                return false;
            }

            bool block_captures(const std::vector<StmtPtr> &body, const std::string &name,
                                std::unordered_set<std::string> shadow)
            {
                for (const StmtPtr &stmt : body)
                {
                    if (!stmt)
                    {
                        continue;
                    }
                    if (stmt_captures(*stmt, name, shadow))
                    {
                        return true;
                    }
                    if (stmt->kind == StmtKind::Assign && stmt->has_type && !stmt->name.empty())
                    {
                        shadow.insert(stmt->name);
                    }
                }
                return false;
            }

            void emit_loop_store(std::uint32_t slot, const std::string &name,
                                 const std::vector<StmtPtr> &body, std::uint32_t line,
                                 std::uint32_t column)
            {
                if (block_captures(body, name, {}))
                {
                    note_cell(static_cast<std::uint16_t>(slot));
                    emit(Op::RenewCell, 0, static_cast<std::uint16_t>(slot), 0, line, column);
                }
                emit(Op::StoreLocal, 0, static_cast<std::uint16_t>(slot), 0, line, column);
            }

            void collect_free(const Expr &expr, const std::unordered_set<std::string> &shadow,
                              std::vector<std::string> &out, std::unordered_set<std::string> &seen)
            {
                if (expr.kind == ExprKind::Lambda)
                {
                    std::unordered_set<std::string> inner = shadow;
                    for (const std::string &param : expr.names)
                    {
                        inner.insert(param);
                    }
                    for (const ExprPtr &child : expr.children)
                    {
                        if (child)
                        {
                            collect_free(*child, inner, out, seen);
                        }
                    }
                    return;
                }
                auto consider = [&](const std::string &text) {
                    if (text.empty() || shadow.find(text) != shadow.end() ||
                        !seen.insert(text).second || locals.find(text) == locals.end())
                    {
                        return;
                    }
                    out.push_back(text);
                };
                if (expr.kind == ExprKind::Name)
                {
                    consider(expr.text);
                }
                else if (expr.kind == ExprKind::Call)
                {
                    consider(expr.text);
                }
                for (const ExprPtr &child : expr.children)
                {
                    if (child)
                    {
                        collect_free(*child, shadow, out, seen);
                    }
                }
            }

            void collect_captures(const Expr &lambda, std::vector<std::string> &out)
            {
                std::unordered_set<std::string> shadow(lambda.names.begin(), lambda.names.end());
                std::unordered_set<std::string> seen;
                for (const ExprPtr &child : lambda.children)
                {
                    if (child)
                    {
                        collect_free(*child, shadow, out, seen);
                    }
                }
            }

            TypeId infer_typed_call(const Expr &expr, TypeId fn_type, std::size_t first_arg)
            {
                if (!is_function_type(module, fn_type))
                {
                    error_expr(expr, "call target is not a function");
                    return TypeKind::None;
                }
                std::vector<TypeId> params(module.types[fn_type.value].children.begin(),
                                           module.types[fn_type.value].children.end() - 1);
                TypeId ret = module.types[fn_type.value].children.back();
                if (expr.children.size() - first_arg != params.size())
                {
                    error_expr(expr, "function expects " + std::to_string(params.size()) +
                                         " arguments");
                    return TypeKind::None;
                }
                for (std::size_t i = 0; i < params.size(); ++i)
                {
                    TypeId actual = infer_expr(*expr.children[first_arg + i], true, params[i]);
                    if (failed || !check_assignable(actual, params[i], *expr.children[first_arg + i]))
                    {
                        return TypeKind::None;
                    }
                }
                return ret;
            }

            TypeId infer_value_call(const Expr &expr)
            {
                if (expr.children.empty())
                {
                    error_expr(expr, "call target is not a function");
                    return TypeKind::None;
                }
                TypeId callee = infer_expr(*expr.children[0]);
                if (failed)
                {
                    return TypeKind::None;
                }
                return infer_typed_call(expr, callee, 1);
            }

            void emit_call_args(const Expr &expr, TypeId fn_type, std::size_t first_arg)
            {
                std::vector<TypeId> params(module.types[fn_type.value].children.begin(),
                                           module.types[fn_type.value].children.end() - 1);
                for (std::size_t i = 0; i < params.size(); ++i)
                {
                    compile_expr(*expr.children[first_arg + i], true, params[i]);
                }
                emit(Op::CallValue, 0, 0, fn_type.value, expr.line, expr.column);
            }

            void compile_value_call(const Expr &expr)
            {
                if (expr.children.empty())
                {
                    error_expr(expr, "call target is not a function");
                    return;
                }
                TypeId callee = infer_expr(*expr.children[0]);
                if (failed)
                {
                    return;
                }
                compile_expr(*expr.children[0], true, callee);
                emit_call_args(expr, callee, 1);
            }

            void compile_loaded_call(const Expr &expr, TypeId fn_type, bool is_local,
                                     std::uint32_t slot)
            {
                if (is_local)
                {
                    emit(Op::LoadLocal, 0, static_cast<std::uint16_t>(slot), 0, expr.line,
                         expr.column);
                }
                else
                {
                    emit(Op::LoadState, 0, static_cast<std::uint16_t>(slot), 0, expr.line,
                         expr.column);
                }
                emit_call_args(expr, fn_type, 0);
            }

            TypeId infer_lambda(const Expr &expr, bool has_expected, TypeId expected)
            {
                if (expr.children.size() != 1)
                {
                    error_expr(expr, "lambda requires an expression");
                    return TypeKind::None;
                }
                if (!has_expected || !is_function_type(module, expected))
                {
                    error_expr(expr, "lambda requires an expected function type");
                    return TypeKind::None;
                }
                std::vector<TypeId> params(module.types[expected.value].children.begin(),
                                           module.types[expected.value].children.end() - 1);
                TypeId ret = module.types[expected.value].children.back();
                if (params.size() != expr.names.size())
                {
                    error_expr(expr, "lambda has " + std::to_string(expr.names.size()) +
                                         " parameters but the function type expects " +
                                         std::to_string(params.size()));
                    return TypeKind::None;
                }
                std::unordered_set<std::string> seen;
                for (const std::string &name : expr.names)
                {
                    if (!seen.insert(name).second)
                    {
                        error_expr(expr, "duplicate parameter '" + name + "'");
                        return TypeKind::None;
                    }
                }
                std::vector<std::string> captures;
                collect_captures(expr, captures);
                auto saved_locals = locals;
                TypeId saved_ret = current_return;
                bool saved_method = in_method;
                locals.clear();
                for (std::size_t i = 0; i < expr.names.size(); ++i)
                {
                    locals[expr.names[i]] = LocalSlot{static_cast<std::uint32_t>(i), params[i]};
                }
                for (std::size_t i = 0; i < captures.size(); ++i)
                {
                    auto lit = saved_locals.find(captures[i]);
                    locals[captures[i]] = LocalSlot{
                        static_cast<std::uint32_t>(params.size() + i), lit->second.type};
                }
                current_return = ret;
                in_method = false;
                TypeId body = infer_expr(*expr.children[0], true, ret);
                locals = std::move(saved_locals);
                current_return = saved_ret;
                in_method = saved_method;
                if (failed || !check_assignable(body, ret, *expr.children[0]))
                {
                    return TypeKind::None;
                }
                return expected;
            }

            std::uint32_t register_lambda(const Expr &expr, TypeId type,
                                          const std::vector<std::string> &captures)
            {
                std::vector<TypeId> params(module.types[type.value].children.begin(),
                                           module.types[type.value].children.end() - 1);
                TypeId ret = module.types[type.value].children.back();
                Function fn;
                fn.name = "lambda@" + std::to_string(module.functions.size());
                fn.signature.params = params;
                fn.signature.ret = ret;
                fn.locals = params;
                for (const std::string &name : captures)
                {
                    auto lit = locals.find(name);
                    fn.locals.push_back(lit->second.type);
                    fn.capture_slots.push_back(
                        static_cast<std::uint16_t>(fn.locals.size() - 1));
                    fn.capture_from.push_back(static_cast<std::uint16_t>(lit->second.slot));
                    fn.cell_slots.push_back(fn.capture_slots.back());
                }
                std::uint32_t parent = current_index;
                std::uint32_t index = static_cast<std::uint32_t>(module.functions.size());
                module.functions.push_back(std::move(fn));
                current_index = parent;
                current = &module.functions[current_index];
                for (const std::string &name : captures)
                {
                    note_cell(static_cast<std::uint16_t>(locals[name].slot));
                    if (lint_reachable) read_slots.insert(locals[name].slot);
                }
                PendingLambda pending;
                pending.index = index;
                pending.expr = &expr;
                pending.captures = captures;
                pending.bindings = type_bindings;
                pending_lambdas.push_back(std::move(pending));
                return index;
            }

            void compile_lambda_value(const Expr &expr, TypeId type)
            {
                if (!is_function_type(module, type))
                {
                    error_expr(expr, "lambda requires an expected function type");
                    return;
                }
                std::vector<std::string> captures;
                collect_captures(expr, captures);
                if (in_method && !self_ready)
                {
                    for (const std::string &name : captures)
                    {
                        if (name == "self")
                        {
                            error_expr(expr, "init must call super().init before using self");
                            return;
                        }
                    }
                }
                std::uint32_t index = register_lambda(expr, type, captures);
                emit(Op::NewClosure, 0, static_cast<std::uint16_t>(type.value), index, expr.line,
                     expr.column);
            }

            void compile_pending_lambda(PendingLambda pending)
            {
                BindTypes scope(type_bindings, pending.bindings);
                current_index = pending.index;
                current = &module.functions[current_index];
                current_offset = static_cast<std::uint32_t>(module.code.size());
                current->code_offset = current_offset;
                current->lines.clear();
                TypeId ret = current->signature.ret;
                locals.clear();
                narrowed.clear();
                loops.clear();
                in_method = false;
                self_ready = true;
                current_return = ret;
                const Expr &expr = *pending.expr;
                for (std::size_t i = 0; i < expr.names.size(); ++i)
                {
                    locals[expr.names[i]] =
                        LocalSlot{static_cast<std::uint32_t>(i), current->locals[i]};
                    remember_local(expr.names[i], current->locals[i], static_cast<std::uint32_t>(i));
                }
                for (std::size_t i = 0; i < pending.captures.size(); ++i)
                {
                    std::uint32_t slot =
                        static_cast<std::uint32_t>(current->signature.params.size() + i);
                    locals[pending.captures[i]] = LocalSlot{slot, current->locals[slot]};
                    remember_local(pending.captures[i], current->locals[slot], slot);
                }
                if (!expr.children.empty())
                {
                    compile_expr(*expr.children[0], true, ret);
                }
                if (failed)
                {
                    return;
                }
                emit(Op::Return, 0, 0, 0, expr.line, expr.column);
                Function &done = module.functions[current_index];
                done.code_count = static_cast<std::uint32_t>(module.code.size() - current_offset);
                seal_locals(done);
                std::uint32_t max_stack = done.code_count + 16;
                if (max_stack > 65535)
                {
                    max_stack = 65535;
                }
                if (max_stack < 8)
                {
                    max_stack = 8;
                }
                done.max_stack = max_stack;
                if (!done.cell_slots.empty() || !done.capture_slots.empty())
                {
                    done.flags |= kFunctionFlagCells;
                }
                current = nullptr;
            }

            void remember_local(const std::string &name, TypeId type, std::uint32_t slot)
            {
                if (!keep_locals || !current || name.empty())
                {
                    return;
                }
                for (const LocalDebug &local : current->local_debug)
                {
                    if (local.slot == slot)
                    {
                        return;
                    }
                }
                LocalDebug info;
                info.name = name;
                info.type = type;
                info.slot = slot;
                info.start = module.code.size() >= current->code_offset
                                 ? static_cast<std::uint32_t>(module.code.size() - current->code_offset)
                                 : 0;
                current->local_debug.push_back(std::move(info));
            }

            void seal_locals(Function &fn)
            {
                for (LocalDebug &local : fn.local_debug)
                {
                    local.end = fn.code_count;
                }
            }

            void compile_function(std::uint32_t index, Stmt &stmt)
            {
                current_index = index;
                Function &fn = module.functions[index];
                current = &fn;
                current_return = fn.signature.ret;
                current_offset = static_cast<std::uint32_t>(module.code.size());
                fn.code_offset = current_offset;
                fn.lines.clear();
                locals.clear();
                local_bindings.clear();
                read_slots.clear();
                narrowed.clear();
                loops.clear();
                auto meta = method_meta.find(index);
                in_method = meta != method_meta.end();
                method_class = in_method ? meta->second.class_type : TypeId{TypeKind::None};
                self_ready = !(in_method && meta->second.needs_super);

                const std::uint32_t param_offset = in_method ? 1 : 0;
                if (in_method)
                {
                    fn.locals.push_back(method_class);
                    locals["self"] = LocalSlot{0, method_class};
                    remember_local("self", method_class, 0);
                }
                for (std::size_t i = 0; i < stmt.params.size(); ++i)
                {
                    const Param &param = stmt.params[i];
                    const auto slot = static_cast<std::uint32_t>(i) + param_offset;
                    TypeId type = fn.signature.params[slot];
                    fn.locals.push_back(type);
                    lint_local(param.name, slot, param.line, param.column, param.name_start, false);
                    locals[param.name] = LocalSlot{slot, type};
                    remember_local(param.name, type, slot);
                }

                bool flow = compile_block(stmt.body);
                if (failed)
                {
                    return;
                }
                for (const auto &[slot, binding] : local_bindings)
                    if (!read_slots.count(slot))
                        lint_binding("unused-local", binding, "local '" + binding.name + "' is never read");
                if (in_method && meta != method_meta.end() && meta->second.needs_super &&
                    !self_ready)
                {
                    error_stmt(stmt, "subclass init must call super().init");
                    in_method = false;
                    return;
                }
                in_method = false;
                if (flow)
                {
                    TypeId ret = module.functions[current_index].signature.ret;
                    std::string fn_name = module.functions[current_index].name;
                    if (ret == TypeKind::None)
                    {
                        std::uint32_t line = stmt.end ? stmt.line : stmt.line;
                        emit(Op::ReturnNone, 0, 0, 0, line, stmt.column);
                    }
                    else
                    {
                        error_stmt(stmt, "function '" + fn_name +
                                             "' may finish without returning a value");
                        if (fresh_error)
                        {
                            std::string value = "None";
                            if (ret == TypeKind::Int)
                            {
                                value = "0";
                            }
                            else if (ret == TypeKind::Float)
                            {
                                value = "0.0";
                            }
                            else if (ret == TypeKind::Bool)
                            {
                                value = "False";
                            }
                            else if (ret == TypeKind::String)
                            {
                                value = "\"\"";
                            }
                            const std::uint32_t at = stmt.end >= 3 ? stmt.end - 3 : stmt.end;
                            suggest(at, stmt.end, "return " + value + "\nend",
                                    "Every path must return a value of the declared type.");
                        }
                        return;
                    }
                }
                Function &done = module.functions[current_index];
                done.code_count = static_cast<std::uint32_t>(module.code.size() - current_offset);
                seal_locals(done);
                std::uint32_t max_stack = done.code_count + 16;
                if (max_stack > 65535)
                {
                    max_stack = 65535;
                }
                if (max_stack < 8)
                {
                    max_stack = 8;
                }
                done.max_stack = max_stack;
                if (!done.cell_slots.empty() || !done.capture_slots.empty())
                {
                    done.flags |= kFunctionFlagCells;
                }
                current = nullptr;
            }

            bool run_units(const std::vector<std::pair<std::string, AstModule *>> &units,
                           std::size_t next_unit = 0,
                           const std::function<void(std::size_t)> &on_unit = {})
            {
                module.types.reserve(kMaxModuleTypes);
                if (module.name.empty())
                {
                    return error(1, 1, "module name must not be empty");
                }
                if (!is_valid_utf8(module.name))
                {
                    return error(1, 1, "module name must be valid UTF-8");
                }
                for (std::size_t unit_index = next_unit; unit_index < units.size(); ++unit_index)
                {
                    auto &unit = units[unit_index];
                    source_name = module.sources[unit_index];
                    begin_unit(unit.first, unit.first == module.name);
                    const std::size_t ast_begin = function_ast.size();
                    const std::size_t fn_begin = module.functions.size();
                    const std::size_t lambda_begin = pending_lambdas.size();
                    if (!build_declarations(*unit.second))
                    {
                        return false;
                    }
                    if (function_ast.size() - ast_begin != module.functions.size() - fn_begin)
                    {
                        return error(1, 1, "internal error: function table mismatch");
                    }
                    std::size_t next_function = ast_begin;
                    std::size_t next_lambda = lambda_begin;
                    while (next_function < function_ast.size() || next_lambda < pending_lambdas.size())
                    {
                        const std::size_t prior_lambdas = pending_lambdas.size();
                        // Function definitions and deferred lambdas allocate from
                        // the same index space; emit code in that same order.
                        if (next_function < function_ast.size() &&
                            (next_lambda == pending_lambdas.size() ||
                             function_ast[next_function].index < pending_lambdas[next_lambda].index))
                        {
                            const auto i = next_function++;
                            BindTypes scope(type_bindings, function_ast[i].bindings);
                            compile_function(function_ast[i].index, *function_ast[i].stmt);
                        }
                        else
                        {
                            compile_pending_lambda(pending_lambdas[next_lambda++]);
                        }
                        if (failed)
                        {
                            if (!analysis_errors)
                            {
                                return false;
                            }
                            analysis_errors->push_back(std::move(diag));
                            diag = {};
                            failed = fresh_error = false;
                            current = nullptr;
                            pending_lambdas.resize(prior_lambdas);
                        }
                    }
                    for (std::size_t function = fn_begin; function < module.functions.size(); ++function)
                    {
                        module.functions[function].source_index =
                            static_cast<std::uint16_t>(unit_index);
                    }
                    for (const auto &binding : imported_bindings)
                        if (!binding.used && binding.name.front() != '_')
                            lint_binding("unused-import", binding, "import '" + binding.name + "' is never used");
                    publish_unit();
                    function_ast.clear();
                    pending_lambdas.clear();
                    if (on_unit) on_unit(unit_index + 1);
                }
                return check_renames();
            }

            bool check_renames()
            {
                if (previous_state_names.empty())
                {
                    return true;
                }
                std::unordered_set<std::string> present;
                for (const StateSpan &span : state_spans)
                {
                    present.insert(span.name);
                }
                std::vector<std::string> removed;
                for (const std::string &old_name : previous_state_names)
                {
                    if (present.find(old_name) == present.end())
                    {
                        removed.push_back(old_name);
                    }
                }
                if (removed.empty())
                {
                    return true;
                }
                std::vector<const StateSpan *> added;
                for (const StateSpan &span : state_spans)
                {
                    if (std::find(previous_state_names.begin(), previous_state_names.end(),
                                  span.name) != previous_state_names.end())
                    {
                        continue;
                    }
                    bool covered = false;
                    for (const std::string &old_name : span.formerly)
                    {
                        if (std::find(removed.begin(), removed.end(), old_name) != removed.end())
                        {
                            covered = true;
                        }
                    }
                    if (!covered)
                    {
                        added.push_back(&span);
                    }
                }
                if (added.empty())
                {
                    return true;
                }
                const StateSpan &span = *added.front();
                error(span.line, span.column,
                      "state field '" + span.name + "' was renamed from '" + removed.front() +
                          "' without @formerly",
                      span.start, span.start);
                diag.code = "missing-formerly";
                if (removed.size() == 1 && added.size() == 1)
                {
                    suggest(span.start, span.start, "@formerly(\"" + removed.front() + "\")\n",
                            "Add @formerly so snapshots of the previous field still restore.");
                }
                return false;
            }
        };

        struct SourceUnit
        {
            std::string name;
            std::string source_name;
            std::string source;
            std::shared_ptr<AstModule> ast;
        };

        struct ImportUse
        {
            std::string name;
            std::uint32_t line = 1;
            std::uint32_t column = 1;
        };

        void collect_imports(const AstModule &ast, std::vector<ImportUse> &out)
        {
            for (const StmtPtr &item : ast.items)
            {
                if (item && item->kind == StmtKind::Import)
                {
                    out.push_back(ImportUse{item->name, item->line, item->column});
                }
            }
        }

        bool parse_diagnostics(const ParseResult &parsed, Diagnostic &diag,
                               std::vector<Diagnostic> &more)
        {
            if (parsed.ok)
            {
                return true;
            }
            if (!parsed.diagnostics.empty())
            {
                diag = parsed.diagnostics.front();
                more.insert(more.end(), parsed.diagnostics.begin(), parsed.diagnostics.end());
                return false;
            }
            diag.valid = true;
            diag.message = parsed.message;
            diag.code = parsed.code.empty() ? "error" : parsed.code;
            diag.explanation = parsed.explanation;
            diag.line = parsed.line;
            diag.column = parsed.column;
            diag.start = parsed.start;
            diag.end = parsed.end;
            if (!parsed.suggestion.empty() || parsed.suggestion_start != parsed.suggestion_end)
            {
                diag.suggestions.push_back(
                    {parsed.suggestion_start, parsed.suggestion_end, parsed.suggestion});
            }
            more.push_back(diag);
            return false;
        }

        bool parse_unit_source(const std::string &source, AstModule &ast, Diagnostic &diag,
                               std::vector<Diagnostic> &more)
        {
            if (!is_valid_utf8(source))
            {
                diag.valid = true;
                diag.message = "source is not valid UTF-8";
                diag.line = 1;
                diag.column = 1;
                return false;
            }
            LexResult lexed = lex(source);
            if (!lexed.ok)
            {
                diag.valid = true;
                diag.message = lexed.message;
                diag.line = lexed.line;
                diag.column = lexed.column;
                diag.start = static_cast<std::uint32_t>(lexed.start);
                diag.end = static_cast<std::uint32_t>(lexed.end);
                return false;
            }
            ParseResult parsed = parse(lexed.tokens);
            if (!parse_diagnostics(parsed, diag, more))
            {
                return false;
            }
            ast = std::move(parsed.module);
            return true;
        }

        bool read_source_file(const std::filesystem::path &path, std::string &out)
        {
            std::ifstream stream(path, std::ios::binary);
            if (!stream)
            {
                return false;
            }
            std::ostringstream buffer;
            buffer << stream.rdbuf();
            out = buffer.str();
            return true;
        }

    } // namespace

    namespace
    {
        std::string json_string(const std::string &text)
        {
            std::string out = "\"";
            for (unsigned char c : text)
            {
                if (c == '"' || c == '\\')
                {
                    out.push_back('\\');
                    out.push_back(static_cast<char>(c));
                }
                else if (c < 0x20)
                {
                    out.push_back(' ');
                }
                else
                {
                    out.push_back(static_cast<char>(c));
                }
            }
            out.push_back('"');
            return out;
        }

        void append_keyed(std::string &out, const std::string &text)
        {
            out += std::to_string(text.size());
            out.push_back(':');
            out += text;
            out.push_back('\n');
        }

        std::string analysis_key(const CompileOptions &options, const std::string &module_name)
        {
            std::string payload = "lucid-cache-2\n";
            append_keyed(payload, module_name);
            append_keyed(payload, options.naming_warnings ? "warnings" : "quiet");
            append_keyed(payload, options.strip_locals ? "strip" : "locals");
            append_keyed(payload, options.include_debug_lines ? "lines" : "no-lines");
            append_keyed(payload, options.previous_manifest);
            return payload;
        }

        std::filesystem::path cache_file(const CompileOptions &options, std::string payload,
                                         const std::vector<SourceUnit> &units)
        {
            for (const auto &unit : units)
            {
                append_keyed(payload, unit.name);
                append_keyed(payload, unit.source_name);
                append_keyed(payload, unit.source);
            }
            std::string hash = sha256_source_hash(payload);
            const std::size_t colon = hash.find(':');
            if (colon != std::string::npos)
            {
                hash = hash.substr(colon + 1);
            }
            return std::filesystem::path(options.cache_directory) / (hash + ".lux");
        }

        void store_cache(const std::filesystem::path &path, const Module &module)
        {
            std::error_code error;
            std::filesystem::create_directories(path.parent_path(), error);
            if (error)
            {
                return;
            }
            const std::filesystem::path temporary = path.string() + ".tmp";
            std::vector<std::uint8_t> bytes = write_module(module);
            {
                std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
                if (!output)
                {
                    return;
                }
                output.write(reinterpret_cast<const char *>(bytes.data()),
                             static_cast<std::streamsize>(bytes.size()));
                if (!output)
                {
                    return;
                }
            }
            std::filesystem::remove(path, error);
            std::filesystem::rename(temporary, path, error);
        }
    } // namespace

    std::vector<std::string> state_names_from_manifest(const std::string &manifest,
                                                       const std::string &module_name)
    {
        std::vector<std::string> names;
        const std::string key = "\"states\":[";
        std::size_t pos = manifest.find(key);
        if (pos == std::string::npos)
        {
            return names;
        }
        pos += key.size();
        int depth = 1;
        while (pos < manifest.size() && depth > 0)
        {
            char c = manifest[pos];
            if (c == '{' || c == '[')
            {
                ++depth;
            }
            else if (c == '}' || c == ']')
            {
                --depth;
            }
            else if (depth == 2 && manifest.compare(pos, 7, "\"name\":") == 0)
            {
                pos += 7;
                if (pos < manifest.size() && manifest[pos] == '"')
                {
                    ++pos;
                    std::string value;
                    while (pos < manifest.size() && manifest[pos] != '"')
                    {
                        if (manifest[pos] == '\\' && pos + 1 < manifest.size())
                        {
                            value.push_back(manifest[pos + 1]);
                            pos += 2;
                            continue;
                        }
                        value.push_back(manifest[pos++]);
                    }
                    const std::string prefix = module_name + ".";
                    if (value.compare(0, prefix.size(), prefix) == 0)
                    {
                        value = value.substr(prefix.size());
                    }
                    names.push_back(std::move(value));
                }
            }
            ++pos;
        }
        return names;
    }

    std::string diagnostic_json(const Diagnostic &diagnostic)
    {
        std::string out = std::string("{\"code\":") + json_string(diagnostic.code) +
                          ",\"severity\":" + json_string(diagnostic.severity) +
                          ",\"message\":" + json_string(diagnostic.message) +
                          ",\"explanation\":" + json_string(diagnostic.explanation) +
                          ",\"line\":" + std::to_string(diagnostic.line) +
                          ",\"column\":" + std::to_string(diagnostic.column) +
                          ",\"start\":" + std::to_string(diagnostic.start) +
                          ",\"end\":" + std::to_string(diagnostic.end) + ",\"notes\":[";
        for (std::size_t i = 0; i < diagnostic.notes.size(); ++i)
        {
            if (i > 0)
            {
                out.push_back(',');
            }
            const DiagnosticNote &note = diagnostic.notes[i];
            out += "{\"label\":" + json_string(note.label) +
                   ",\"line\":" + std::to_string(note.line) +
                   ",\"column\":" + std::to_string(note.column) + "}";
        }
        out += "],\"suggestions\":[";
        for (std::size_t i = 0; i < diagnostic.suggestions.size(); ++i)
        {
            if (i > 0)
            {
                out.push_back(',');
            }
            const DiagnosticEdit &edit = diagnostic.suggestions[i];
            out += "{\"start\":" + std::to_string(edit.start) +
                   ",\"end\":" + std::to_string(edit.end) +
                   ",\"replacement\":" + json_string(edit.replacement) + "}";
        }
        out += "]}";
        return out;
    }

    std::string diagnostic_text(const std::string &source_name, const std::string &source,
                                const Diagnostic &diagnostic)
    {
        std::uint32_t line_no = diagnostic.line == 0 ? 1 : diagnostic.line;
        std::size_t line_start = 0;
        std::uint32_t current = 1;
        while (current < line_no && line_start < source.size())
        {
            if (source[line_start++] == '\n')
            {
                ++current;
            }
        }
        std::size_t line_end = source.find('\n', line_start);
        if (line_end == std::string::npos)
        {
            line_end = source.size();
        }
        std::string line = source.substr(line_start, line_end - line_start);
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        std::string out = source_name + ":" + std::to_string(diagnostic.line) + ":" +
                          std::to_string(diagnostic.column) + ": " + diagnostic.severity + "[" +
                          diagnostic.code + "]: " + diagnostic.message + "\n  " + line + "\n  ";
        std::uint32_t column = diagnostic.column == 0 ? 1 : diagnostic.column;
        std::uint32_t width = 1;
        if (diagnostic.end > diagnostic.start)
        {
            width = diagnostic.end - diagnostic.start;
        }
        for (std::uint32_t i = 1; i < column; ++i)
        {
            out.push_back(' ');
        }
        for (std::uint32_t i = 0; i < width && i < 80; ++i)
        {
            out.push_back('^');
        }
        out.push_back('\n');
        if (!diagnostic.explanation.empty())
        {
            out += diagnostic.explanation;
            out.push_back('\n');
        }
        for (const DiagnosticNote &note : diagnostic.notes)
        {
            out += "note: " + note.label + "\n";
        }
        for (const DiagnosticEdit &edit : diagnostic.suggestions)
        {
            out += "suggestion: " + edit.replacement + "\n";
        }
        return out;
    }

    struct IncrementalCompiler::Impl
    {
        struct Saved
        {
            std::size_t count;
            Module module;
            Compiler::Checkpoint analysis;
            std::vector<Diagnostic> warnings;
        };
        std::string key;
        std::vector<SourceUnit> units;
        std::vector<Saved> checkpoints;
        bool retain_checkpoints = true;
    };

    IncrementalCompiler::IncrementalCompiler() : IncrementalCompiler(true) {}
    IncrementalCompiler::IncrementalCompiler(bool retain_checkpoints) : impl_(std::make_unique<Impl>())
    {
        impl_->retain_checkpoints = retain_checkpoints;
    }
    IncrementalCompiler::~IncrementalCompiler() = default;

    CompileResult compile_source(const std::string &source, const std::string &module_name,
                                 const std::string &source_name, const CompileOptions &options)
    {
        return IncrementalCompiler(false).compile(source, module_name, source_name, options);
    }

    CompileResult IncrementalCompiler::compile(const std::string &source, const std::string &module_name,
                                               const std::string &source_name, const CompileOptions &options)
    {
        CompileResult result;
        std::filesystem::path cached;
        const auto key = analysis_key(options, module_name);
        std::unordered_map<std::string, const SourceUnit *> previous;
        for (const auto &unit : impl_->units) previous.emplace(unit.name, &unit);
        auto same_source = [](const SourceUnit &a, const SourceUnit &b) {
            return a.name == b.name && a.source_name == b.source_name && a.source == b.source;
        };
        std::vector<SourceUnit> units;
        std::unordered_set<std::string> loading;
        std::unordered_set<std::string> done;
        const std::string root_file = source_name.empty() ? module_name + ".luc" : source_name;

        std::function<bool(const std::string &, const std::string &, const std::string &)> load_one;
        load_one = [&](const std::string &name, const std::string &file_name,
                       const std::string &text) -> bool {
            if (done.find(name) != done.end())
            {
                return true;
            }
            if (!loading.insert(name).second)
            {
                result.diagnostic.valid = true;
                result.diagnostic.message = "import cycle involving '" + name + "'";
                result.diagnostic.line = 1;
                result.diagnostic.column = 1;
                return false;
            }
            SourceUnit unit;
            unit.name = name;
            unit.source_name = file_name;
            unit.source = text;
            const auto prior = previous.find(name);
            if (prior != previous.end() && same_source(unit, *prior->second))
                unit.ast = prior->second->ast;
            else
            {
                unit.ast = std::make_shared<AstModule>();
                if (!parse_unit_source(text, *unit.ast, result.diagnostic, result.diagnostics))
                {
                    result.diagnostic.source_name = file_name;
                    for (auto &diag : result.diagnostics) diag.source_name = file_name;
                    return false;
                }
            }
            std::vector<ImportUse> imports;
            collect_imports(*unit.ast, imports);
            for (const ImportUse &use : imports)
            {
                if (loading.find(use.name) != loading.end())
                {
                    result.diagnostic.valid = true;
                    result.diagnostic.message = "import cycle involving '" + use.name + "'";
                    result.diagnostic.line = use.line;
                    result.diagnostic.column = use.column;
                    return false;
                }
                std::string child;
                std::string child_file = use.name + ".luc";
                auto bundled = options.bundled_sources.find(use.name);
                if (bundled != options.bundled_sources.end())
                {
                    child = bundled->second;
                }
                else if (!options.base_directory.empty())
                {
                    const std::filesystem::path path =
                        std::filesystem::path(options.base_directory) / child_file;
                    if (!read_source_file(path, child))
                    {
                        result.diagnostic.valid = true;
                        result.diagnostic.message = "cannot find module '" + use.name + "'";
                        result.diagnostic.line = use.line;
                        result.diagnostic.column = use.column;
                        return false;
                    }
                    child_file = path.string();
                }
                else
                {
                    result.diagnostic.valid = true;
                    result.diagnostic.message = "cannot find module '" + use.name + "'";
                    result.diagnostic.line = use.line;
                    result.diagnostic.column = use.column;
                    return false;
                }
                if (!load_one(use.name, child_file, child))
                {
                    return false;
                }
            }
            loading.erase(name);
            done.insert(name);
            units.push_back(std::move(unit));
            return true;
        };

        if (!load_one(module_name, root_file, source))
        {
            result.ok = false;
            if (!result.diagnostic.valid)
            {
                result.diagnostic.valid = true;
                result.diagnostic.message = "compilation failed";
            }
            return result;
        }

        if (options.cache_enabled && !options.cache_directory.empty())
        {
            cached = cache_file(options, key, units);
            std::ifstream input(cached, std::ios::binary);
            if (input)
            {
                std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)),
                                                std::istreambuf_iterator<char>());
                auto loaded = load_module(bytes.data(), bytes.size());
                if (loaded.status == LoadStatus::Ok)
                {
                    result.ok = result.cache_hit = true;
                    result.module = std::move(loaded.module);
                    return result;
                }
                input.close();
                std::error_code error;
                std::filesystem::remove(cached, error);
            }
        }

        Module module;
        init_primitive_types(module);
        module.name = module_name;
        Diagnostic diag;
        std::vector<Diagnostic> warnings;
        Compiler compiler(module, diag, warnings);
        compiler.naming_warnings = options.naming_warnings;
        compiler.keep_locals = !options.strip_locals;
        compiler.previous_state_names = state_names_from_manifest(options.previous_manifest, module_name);

        std::size_t common = 0;
        if (key == impl_->key)
            while (common < units.size() && common < impl_->units.size() &&
                   same_source(units[common], impl_->units[common]))
                ++common;
        auto &checkpoints = impl_->checkpoints;
        while (!checkpoints.empty() && checkpoints.back().count > common)
            checkpoints.pop_back();
        if (!checkpoints.empty())
        {
            const auto &saved = checkpoints.back();
            module = saved.module;
            warnings = saved.warnings;
            compiler.restore(saved.analysis);
            result.reused_modules = saved.count;
        }
        impl_->units = std::move(units);
        impl_->key = key;
        module.sources.clear();
        std::string hashed;
        for (const SourceUnit &unit : impl_->units)
        {
            if (!hashed.empty())
            {
                hashed.push_back('\n');
            }
            hashed += unit.source;
            module.sources.push_back(unit.source_name);
        }
        module.source_hash = sha256_source_hash(impl_->units.size() == 1 ? impl_->units[0].source : hashed);
        module.flags = 0;

        std::vector<std::pair<std::string, AstModule *>> compiled;
        compiled.reserve(impl_->units.size());
        for (const SourceUnit &unit : impl_->units)
            compiled.emplace_back(unit.name, unit.ast.get());
        // A changed unit invalidates its dependents and any later linked units
        // that would otherwise retain indices into the old prefix.
        auto save = [&](std::size_t count) {
            if (!impl_->retain_checkpoints) return;
            if (checkpoints.size() == 8) checkpoints.erase(checkpoints.begin());
            checkpoints.push_back({count, module, compiler.checkpoint(), warnings});
        };
        if (!compiler.run_units(compiled, result.reused_modules, save))
        {
            result.ok = false;
            result.diagnostic = diag;
            if (!result.diagnostic.valid)
            {
                result.diagnostic.valid = true;
                result.diagnostic.message = "compilation failed";
            }
            result.warnings = std::move(warnings);
            if (result.diagnostics.empty() && result.diagnostic.valid)
            {
                result.diagnostics.push_back(result.diagnostic);
            }
            return result;
        }

        if (!options.strip_locals)
        {
            for (const Function &fn : module.functions)
            {
                if (!fn.local_debug.empty())
                {
                    module.flags |= 1u;
                    break;
                }
            }
        }
        if (!options.include_debug_lines)
            for (auto &fn : module.functions) fn.lines.clear();
        result.ok = true;
        result.module = std::move(module);
        result.warnings = std::move(warnings);
        // The on-disk artifact format has no diagnostics section.
        if (!cached.empty() && result.warnings.empty()) store_cache(cached, result.module);
        return result;
    }

    SourceAnalysis analyze_source(
        const std::string &name,
        const std::function<ParsedSource(const std::string &)> &lookup)
    {
        SourceAnalysis analysis;
        auto &result = analysis.compilation;
        Module &module = result.module;
        init_primitive_types(module);
        module.name = name;
        std::vector<std::pair<std::string, AstModule *>> units;
        std::unordered_set<std::string> active, complete;
        std::unordered_set<std::string> syntax_errors;
        std::function<bool(const std::string &, ParsedSource)> visit;
        visit = [&](const std::string &unit, ParsedSource source) {
            if (complete.count(unit))
            {
                return true;
            }
            if (!source.parsed)
            {
                return false;
            }
            if (source.lex_error)
            {
                result.diagnostic = *source.lex_error;
                result.diagnostic.source_name = source.file_name;
                result.diagnostics.push_back(result.diagnostic);
                syntax_errors.insert(source.file_name);
            }
            else if (!source.parsed->ok)
            {
                Diagnostic primary;
                std::vector<Diagnostic> diagnostics;
                parse_diagnostics(*source.parsed, primary, diagnostics);
                for (auto &diag : diagnostics)
                {
                    diag.source_name = source.file_name;
                    result.diagnostics.push_back(std::move(diag));
                }
                syntax_errors.insert(source.file_name);
            }
            active.insert(unit);
            for (const auto &item : source.parsed->module.items)
            {
                if (item->kind != StmtKind::Import)
                {
                    continue;
                }
                ParsedSource child = lookup(item->name);
                const bool cycle = active.count(item->name) != 0;
                if (cycle || !child.parsed)
                {
                    auto &diag = result.diagnostic;
                    diag.valid = true;
                    diag.source_name = source.file_name;
                    diag.code = cycle ? "import-cycle" : "missing-module";
                    diag.message = cycle ? "import cycle involving '" + item->name + "'"
                                         : "cannot find module '" + item->name + "'";
                    diag.line = item->line;
                    diag.column = item->column;
                    diag.start = item->start;
                    diag.end = item->end;
                    result.diagnostics.push_back(diag);
                    return false;
                }
                if (!visit(item->name, child))
                {
                    return false;
                }
            }
            active.erase(unit);
            complete.insert(unit);
            units.emplace_back(unit, &source.parsed->module);
            module.sources.push_back(source.file_name);
            return true;
        };
        if (visit(name, lookup(name)))
        {
            Diagnostic terminal;
            std::vector<Diagnostic> semantic_errors;
            Compiler compiler(module, terminal, result.warnings);
            compiler.keep_locals = false;
            compiler.expression_types = &analysis.expression_types;
            compiler.analysis_errors = &semantic_errors;
            const bool checked = compiler.run_units(units);
            if (terminal.valid)
            {
                semantic_errors.push_back(std::move(terminal));
            }
            for (auto &diag : semantic_errors)
            {
                if (!syntax_errors.count(diag.source_name))
                {
                    result.diagnostics.push_back(std::move(diag));
                }
            }
            result.ok = checked && result.diagnostics.empty();
        }
        if (!result.diagnostics.empty()) result.diagnostic = result.diagnostics.front();
        // The editor needs type metadata, not executable output.
        Module types;
        types.types = std::move(module.types);
        module = std::move(types);
        return analysis;
    }

} // namespace lucid
