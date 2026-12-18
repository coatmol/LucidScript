#include "host_support.hpp"

#include <lucid/lucid.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    bool read_file(const std::string &path, std::string &out)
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

    bool write_file(const std::string &path, const void *data, std::size_t length)
    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        if (!stream)
        {
            return false;
        }
        if (length > 0)
        {
            stream.write(static_cast<const char *>(data), static_cast<std::streamsize>(length));
        }
        return static_cast<bool>(stream);
    }

    void print_error(const lucid_error &error)
    {
        std::fprintf(stderr, "error[%d]: %s\n", static_cast<int>(error.status),
                     error.message[0] ? error.message : "operation failed");
        if (error.source[0] != '\0')
        {
            std::fprintf(stderr, "  at %s:%u:%u\n", error.source, error.line, error.column);
        }
        for (uint32_t i = 0; i < error.frame_count; ++i)
        {
            std::fprintf(stderr, "  #%u %s (%s:%u:%u)\n", i, error.frames[i].function,
                         error.frames[i].source, error.frames[i].line,
                         error.frames[i].column);
        }
    }

    const char *kind_name(lucid_type_kind kind)
    {
        switch (kind)
        {
        case LUCID_TYPE_NONE:
            return "None";
        case LUCID_TYPE_BOOL:
            return "Bool";
        case LUCID_TYPE_INT:
            return "Int";
        case LUCID_TYPE_FLOAT:
            return "Float";
        case LUCID_TYPE_STRING:
            return "String";
        case LUCID_TYPE_OPTIONAL:
            return "Optional";
        case LUCID_TYPE_ARRAY:
            return "Array";
        case LUCID_TYPE_MAP:
            return "Map";
        case LUCID_TYPE_TUPLE:
            return "Tuple";
        case LUCID_TYPE_RESULT:
            return "Result";
        case LUCID_TYPE_FUNCTION:
            return "Function";
        case LUCID_TYPE_CLASS:
            return "Class";
        case LUCID_TYPE_STRUCT:
            return "Struct";
        case LUCID_TYPE_ENUM:
            return "Enum";
        case LUCID_TYPE_HANDLE:
            return "Handle";
        default:
            return "Unknown";
        }
    }

    std::string signature_text(lucid_runtime *runtime, lucid_type function_type)
    {
        lucid_type_info info;
        if (lucid_type_get_info(runtime, function_type, &info, nullptr) != LUCID_OK)
        {
            return "?";
        }
        std::string out = "(";
        for (uint32_t i = 0; i < info.param_count; ++i)
        {
            if (i > 0)
            {
                out += ", ";
            }
            lucid_type child{0};
            lucid_type_info child_info;
            if (lucid_type_get_child(runtime, function_type, i, &child, nullptr) == LUCID_OK &&
                lucid_type_get_info(runtime, child, &child_info, nullptr) == LUCID_OK)
            {
                out += kind_name(child_info.kind);
            }
            else
            {
                out += "?";
            }
        }
        out += ") -> ";
        lucid_type ret{0};
        lucid_type_info ret_info;
        if (lucid_type_get_child(runtime, function_type, info.param_count, &ret, nullptr) ==
                LUCID_OK &&
            lucid_type_get_info(runtime, ret, &ret_info, nullptr) == LUCID_OK)
        {
            out += kind_name(ret_info.kind);
        }
        else
        {
            out += "?";
        }
        return out;
    }

    std::string str_std(lucid_str text)
    {
        if (!text.data)
        {
            return std::string();
        }
        return std::string(text.data, text.length);
    }

    const char *outcome_name(lucid_restore_outcome outcome)
    {
        switch (outcome)
        {
        case LUCID_RESTORE_RESTORED:
            return "restored";
        case LUCID_RESTORE_MISSING_IN_SNAPSHOT:
            return "missing-in-snapshot";
        case LUCID_RESTORE_MISSING_IN_MODULE:
            return "missing-in-module";
        case LUCID_RESTORE_TYPE_INCOMPATIBLE:
            return "type-incompatible";
        case LUCID_RESTORE_AMBIGUOUS:
            return "ambiguous";
        case LUCID_RESTORE_NOT_SERIALIZABLE:
            return "not-serializable";
        default:
            return "unknown";
        }
    }

    struct Session
    {
        lucid_runtime *runtime = nullptr;
        lucid_module module{0};
        lucid_instance instance{0};
        lucid_host::GenericHost host;
        lucid_error error{};

        Session()
        {
            std::memset(&error, 0, sizeof(error));
        }

        ~Session()
        {
            if (runtime)
            {
                if (instance.token != 0)
                {
                    lucid_instance_destroy(runtime, instance, nullptr);
                }
                if (module.token != 0)
                {
                    lucid_module_release(runtime, module, nullptr);
                }
                lucid_runtime_destroy(runtime);
            }
        }

        bool open(const std::string &path, bool allow_inconsistent_snapshot = false,
                  const lucid_limits *limits = nullptr)
        {
            (void)allow_inconsistent_snapshot;
            std::string bytes;
            if (!read_file(path, bytes))
            {
                std::fprintf(stderr, "lucid_refhost: cannot read '%s'\n", path.c_str());
                return false;
            }
            if (lucid_runtime_create(&runtime, &error) != LUCID_OK)
            {
                print_error(error);
                return false;
            }
            if (lucid_module_load(runtime, bytes.data(), bytes.size(), &module, &error) !=
                LUCID_OK)
            {
                print_error(error);
                return false;
            }
            if (lucid_host::setup_generic_host(runtime, module, stdout, host) != LUCID_OK)
            {
                std::fprintf(stderr, "lucid_refhost: failed to inspect module imports\n");
                return false;
            }
            if (lucid_instance_create(runtime, module, limits,
                                      host.imports.empty() ? nullptr : host.imports.data(),
                                      static_cast<uint32_t>(host.imports.size()), &instance,
                                      &error) != LUCID_OK)
            {
                print_error(error);
                return false;
            }
            return true;
        }
    };

    int command_inspect(const std::string &path)
    {
        Session session;
        if (!session.open(path))
        {
            return 1;
        }
        lucid_module_details details;
        if (lucid_module_get_info(session.runtime, session.module, &details, &session.error) !=
            LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        std::printf("module: %s\n", str_std(details.name).c_str());
        std::printf("format: %u.%u\n", details.format_major, details.format_minor);
        std::printf("flags: %u\n", details.flags);
        std::printf("source_hash: %s\n", str_std(details.source_hash).c_str());
        std::printf("sources: %u\n", details.source_count);
        for (uint32_t i = 0; i < details.source_count; ++i)
        {
            lucid_str name;
            if (lucid_module_source_name(session.runtime, session.module, i, &name,
                                         nullptr) == LUCID_OK)
            {
                std::printf("  %s\n", str_std(name).c_str());
            }
        }
        std::printf("states: %u\n", details.state_count);
        for (uint32_t i = 0; i < details.state_count; ++i)
        {
            lucid_state_info info;
            if (lucid_module_get_state_info(session.runtime, session.module, i, &info,
                                            nullptr) == LUCID_OK)
            {
                lucid_type_info type_info;
                lucid_type_get_info(session.runtime, info.type, &type_info, nullptr);
                std::printf("  %s: %s flags=%u\n", str_std(info.name).c_str(),
                            kind_name(type_info.kind), info.flags);
            }
        }
        std::printf("exports: %u\n", details.export_count);
        for (uint32_t i = 0; i < details.export_count; ++i)
        {
            lucid_export_info info;
            if (lucid_module_get_export_info(session.runtime, session.module, i, &info,
                                             nullptr) == LUCID_OK)
            {
                std::printf("  %s: %s\n", str_std(info.name).c_str(),
                            signature_text(session.runtime, info.type).c_str());
            }
        }
        std::printf("imports: %u\n", details.import_count);
        for (uint32_t i = 0; i < details.import_count; ++i)
        {
            lucid_import_info info;
            if (lucid_module_get_import_info(session.runtime, session.module, i, &info,
                                             nullptr) == LUCID_OK)
            {
                std::printf("  %s: %s\n", str_std(info.name).c_str(),
                            signature_text(session.runtime, info.type).c_str());
            }
        }
        return 0;
    }

    int command_manifest(const std::string &path)
    {
        Session session;
        if (!session.open(path))
        {
            return 1;
        }
        lucid_bytes json{nullptr, 0};
        if (lucid_module_manifest_json(session.runtime, session.module, 0, &json,
                                       &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        if (json.data && json.length > 0)
        {
            std::fwrite(json.data, 1, json.length, stdout);
        }
        std::fputc('\n', stdout);
        lucid_bytes_release(session.runtime, &json);
        return 0;
    }

    bool find_export(lucid_runtime *runtime, lucid_module module, const std::string &name,
                     lucid_export_info &out)
    {
        uint32_t count = 0;
        if (lucid_module_export_count(runtime, module, &count, nullptr) != LUCID_OK)
        {
            return false;
        }
        lucid_module_details details;
        std::string prefix;
        if (lucid_module_get_info(runtime, module, &details, nullptr) == LUCID_OK)
        {
            prefix = str_std(details.name);
            prefix.push_back('.');
        }
        for (uint32_t i = 0; i < count; ++i)
        {
            lucid_export_info info;
            if (lucid_module_get_export_info(runtime, module, i, &info, nullptr) != LUCID_OK)
            {
                continue;
            }
            std::string candidate = str_std(info.name);
            if (candidate == name || candidate == prefix + name)
            {
                out = info;
                return true;
            }
        }
        return false;
    }

    int command_call(const std::string &path, int argc, char **argv)
    {
        lucid_limits limits = lucid_limits_default();
        uint64_t fuel = LUCID_DEFAULT_FUEL;
        int index = 0;
        while (index < argc)
        {
            std::string arg = argv[index];
            if (arg == "--fuel" && index + 1 < argc)
            {
                fuel = std::strtoull(argv[index + 1], nullptr, 10);
                index += 2;
            }
            else if (arg == "--memory" && index + 1 < argc)
            {
                limits.memory_bytes = std::strtoull(argv[index + 1], nullptr, 10);
                index += 2;
            }
            else if (arg == "--stack" && index + 1 < argc)
            {
                limits.max_stack_depth =
                    static_cast<uint32_t>(std::strtoul(argv[index + 1], nullptr, 10));
                index += 2;
            }
            else
            {
                break;
            }
        }
        if (index >= argc)
        {
            std::fprintf(stderr,
                         "usage: lucid_refhost <module.lux> call [--fuel N] [--memory N] "
                         "[--stack N] <export> [args...]\n");
            return 2;
        }
        std::string export_name = argv[index++];
        int arg_start = index;

        Session session;
        if (!session.open(path, false, &limits))
        {
            return 1;
        }
        lucid_export_info export_info;
        if (!find_export(session.runtime, session.module, export_name, export_info))
        {
            std::fprintf(stderr, "lucid_refhost: unknown export '%s'\n", export_name.c_str());
            return 1;
        }
        lucid_type_info function_info;
        if (lucid_type_get_info(session.runtime, export_info.type, &function_info,
                                &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        uint32_t provided = static_cast<uint32_t>(argc - arg_start);
        if (provided != function_info.param_count)
        {
            std::fprintf(stderr,
                         "lucid_refhost: export expects %u argument(s), got %u\n",
                         function_info.param_count, provided);
            return 1;
        }
        std::vector<lucid_value> args(provided);
        for (uint32_t i = 0; i < provided; ++i)
        {
            lucid_type child{0};
            if (lucid_type_get_child(session.runtime, export_info.type, i, &child,
                                     &session.error) != LUCID_OK)
            {
                print_error(session.error);
                return 1;
            }
            lucid_type_info child_info;
            if (lucid_type_get_info(session.runtime, child, &child_info, &session.error) !=
                LUCID_OK)
            {
                print_error(session.error);
                return 1;
            }
            std::string parse_error;
            if (!lucid_host::parse_typed_value(child_info.kind, argv[arg_start + i], args[i],
                                               parse_error))
            {
                std::fprintf(stderr, "lucid_refhost: argument %u: %s\n", i,
                             parse_error.c_str());
                return 1;
            }
        }
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        std::string qualified = str_std(export_info.name);
        if (lucid_call(session.runtime, session.instance,
                       lucid_str{qualified.data(), qualified.size()},
                       args.empty() ? nullptr : args.data(), provided, fuel, &outcome, &task,
                       &result, &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        if (outcome == LUCID_RUN_DONE)
        {
            lucid_host::print_value(stdout, result);
            std::fputc('\n', stdout);
        }
        else
        {
            std::printf("suspended task\n");
        }
        if (task.token != 0)
        {
            lucid_task_release(session.runtime, task, nullptr);
        }
        return 0;
    }

    int command_get_state(const std::string &path, const std::string &name)
    {
        Session session;
        if (!session.open(path))
        {
            return 1;
        }
        lucid_value value = lucid_value_none();
        if (lucid_instance_get_state(session.runtime, session.instance,
                                     lucid_str{name.data(), name.size()}, &value,
                                     &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        lucid_host::print_value(stdout, value);
        std::fputc('\n', stdout);
        return 0;
    }

    int command_set_state(const std::string &path, const std::string &name,
                          const std::string &text)
    {
        Session session;
        if (!session.open(path))
        {
            return 1;
        }
        // Find the field metadata to choose the value kind.
        lucid_type_kind kind = LUCID_TYPE_NONE;
        bool found = false;
        uint32_t count = 0;
        lucid_module_state_count(session.runtime, session.module, &count, nullptr);
        for (uint32_t i = 0; i < count; ++i)
        {
            lucid_state_info info;
            if (lucid_module_get_state_info(session.runtime, session.module, i, &info,
                                            nullptr) != LUCID_OK)
            {
                continue;
            }
            std::string candidate = str_std(info.name);
            std::string module_prefix;
            lucid_module_details details;
            if (lucid_module_get_info(session.runtime, session.module, &details, nullptr) ==
                LUCID_OK)
            {
                module_prefix = str_std(details.name) + ".";
            }
            if (candidate == name || candidate == module_prefix + name)
            {
                lucid_type_info type_info;
                if (lucid_type_get_info(session.runtime, info.type, &type_info, nullptr) ==
                    LUCID_OK)
                {
                    kind = type_info.kind;
                    found = true;
                }
                break;
            }
        }
        if (!found)
        {
            std::fprintf(stderr, "lucid_refhost: unknown state '%s'\n", name.c_str());
            return 1;
        }
        lucid_value value = lucid_value_none();
        std::string parse_error;
        if (!lucid_host::parse_typed_value(kind, text.c_str(), value, parse_error))
        {
            std::fprintf(stderr, "lucid_refhost: %s\n", parse_error.c_str());
            return 1;
        }
        if (lucid_instance_set_state(session.runtime, session.instance,
                                     lucid_str{name.data(), name.size()}, &value,
                                     &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        return 0;
    }

    int command_snapshot(const std::string &path, const std::string &out_path)
    {
        Session session;
        if (!session.open(path))
        {
            return 1;
        }
        lucid_snapshot snapshot{0};
        lucid_snapshot_info info;
        if (lucid_snapshot_take(session.runtime, session.instance, &snapshot, &info,
                                &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        lucid_bytes encoded{nullptr, 0};
        if (lucid_snapshot_encode(session.runtime, snapshot, &encoded, &session.error) !=
            LUCID_OK)
        {
            print_error(session.error);
            lucid_snapshot_release(session.runtime, snapshot, nullptr);
            return 1;
        }
        bool written = write_file(out_path, encoded.data, encoded.length);
        lucid_bytes_release(session.runtime, &encoded);
        lucid_snapshot_release(session.runtime, snapshot, nullptr);
        if (!written)
        {
            std::fprintf(stderr, "lucid_refhost: cannot write '%s'\n", out_path.c_str());
            return 1;
        }
        std::printf("snapshot: %u field(s), %u serialized, %u skipped\n", info.field_count,
                    info.serialized_count, info.skipped_count);
        return 0;
    }

    int command_restore(const std::string &path, const std::string &in_path)
    {
        Session session;
        if (!session.open(path))
        {
            return 1;
        }
        std::string data;
        if (!read_file(in_path, data))
        {
            std::fprintf(stderr, "lucid_refhost: cannot read '%s'\n", in_path.c_str());
            return 1;
        }
        lucid_snapshot snapshot{0};
        if (lucid_snapshot_decode(session.runtime, data.data(), data.size(), &snapshot,
                                  &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        lucid_restore_report report{0};
        if (lucid_instance_restore(session.runtime, session.instance, snapshot, 0, &report,
                                   &session.error) != LUCID_OK)
        {
            print_error(session.error);
            lucid_snapshot_release(session.runtime, snapshot, nullptr);
            return 1;
        }
        uint32_t count = 0;
        lucid_restore_report_count(session.runtime, report, &count, nullptr);
        std::printf("restored fields: %u\n", count);
        for (uint32_t i = 0; i < count; ++i)
        {
            lucid_restore_entry entry;
            if (lucid_restore_report_info(session.runtime, report, i, &entry, nullptr) !=
                LUCID_OK)
            {
                continue;
            }
            std::printf("  %s: %s", str_std(entry.field_name).c_str(),
                        outcome_name(entry.outcome));
            if (entry.reason.length > 0)
            {
                std::printf(" (%s)", str_std(entry.reason).c_str());
            }
            std::fputc('\n', stdout);
        }
        lucid_restore_report_release(session.runtime, report, nullptr);
        lucid_snapshot_release(session.runtime, snapshot, nullptr);
        return 0;
    }

    int command_reload(const std::string &from_path, const std::string &to_path)
    {
        Session session;
        if (!session.open(from_path))
        {
            return 1;
        }
        lucid_snapshot snapshot{0};
        if (lucid_snapshot_take(session.runtime, session.instance, &snapshot, nullptr,
                                &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        std::string bytes;
        if (!read_file(to_path, bytes))
        {
            std::fprintf(stderr, "lucid_refhost: cannot read '%s'\n", to_path.c_str());
            lucid_snapshot_release(session.runtime, snapshot, nullptr);
            return 1;
        }
        lucid_module next{0};
        if (lucid_module_load(session.runtime, bytes.data(), bytes.size(), &next,
                              &session.error) != LUCID_OK)
        {
            print_error(session.error);
            lucid_snapshot_release(session.runtime, snapshot, nullptr);
            return 1;
        }
        lucid_host::GenericHost host;
        if (lucid_host::setup_generic_host(session.runtime, next, stdout, host) != LUCID_OK)
        {
            std::fprintf(stderr, "lucid_refhost: failed to inspect module imports\n");
            lucid_module_release(session.runtime, next, nullptr);
            lucid_snapshot_release(session.runtime, snapshot, nullptr);
            return 1;
        }
        lucid_instance destination{0};
        if (lucid_instance_create(session.runtime, next, nullptr,
                                  host.imports.empty() ? nullptr : host.imports.data(),
                                  static_cast<uint32_t>(host.imports.size()), &destination,
                                  &session.error) != LUCID_OK)
        {
            print_error(session.error);
            lucid_module_release(session.runtime, next, nullptr);
            lucid_snapshot_release(session.runtime, snapshot, nullptr);
            return 1;
        }
        lucid_restore_report report{0};
        if (lucid_instance_restore(session.runtime, destination, snapshot, 0, &report,
                                   &session.error) != LUCID_OK)
        {
            print_error(session.error);
            lucid_instance_destroy(session.runtime, destination, nullptr);
            lucid_module_release(session.runtime, next, nullptr);
            lucid_snapshot_release(session.runtime, snapshot, nullptr);
            return 1;
        }
        uint32_t count = 0;
        lucid_restore_report_count(session.runtime, report, &count, nullptr);
        std::printf("reloaded fields: %u\n", count);
        for (uint32_t i = 0; i < count; ++i)
        {
            lucid_restore_entry entry;
            if (lucid_restore_report_info(session.runtime, report, i, &entry, nullptr) != LUCID_OK)
            {
                continue;
            }
            std::printf("  %s: %s", str_std(entry.field_name).c_str(),
                        outcome_name(entry.outcome));
            if (entry.reason.length > 0)
            {
                std::printf(" (%s)", str_std(entry.reason).c_str());
            }
            std::fputc('\n', stdout);
        }
        lucid_restore_report_release(session.runtime, report, nullptr);
        lucid_instance_destroy(session.runtime, destination, nullptr);
        lucid_module_release(session.runtime, next, nullptr);
        lucid_snapshot_release(session.runtime, snapshot, nullptr);
        return 0;
    }

    const char *run_name(lucid_run_outcome outcome)
    {
        switch (outcome)
        {
        case LUCID_RUN_DONE:
            return "done";
        case LUCID_RUN_SUSPENDED:
            return "suspended";
        case LUCID_RUN_PAUSED:
            return "paused";
        default:
            return "unknown";
        }
    }

    const char *step_name(lucid_step_mode step)
    {
        switch (step)
        {
        case LUCID_STEP_CONTINUE:
            return "continue";
        case LUCID_STEP_INTO:
            return "into";
        case LUCID_STEP_OVER:
            return "over";
        case LUCID_STEP_OUT:
            return "out";
        default:
            return "unknown";
        }
    }

    bool parse_step(const char *text, lucid_step_mode &step)
    {
        if (std::strcmp(text, "continue") == 0)
        {
            step = LUCID_STEP_CONTINUE;
            return true;
        }
        if (std::strcmp(text, "into") == 0)
        {
            step = LUCID_STEP_INTO;
            return true;
        }
        if (std::strcmp(text, "over") == 0)
        {
            step = LUCID_STEP_OVER;
            return true;
        }
        if (std::strcmp(text, "out") == 0)
        {
            step = LUCID_STEP_OUT;
            return true;
        }
        return false;
    }

    void print_indent(int depth)
    {
        for (int i = 0; i < depth; ++i)
        {
            std::fputs("  ", stdout);
        }
    }

    void print_data_value(lucid_runtime *runtime, const lucid_data_value &value, int depth);

    void print_struct_fields(lucid_runtime *runtime, const lucid_data_value &value, int depth)
    {
        lucid_struct_layout layout;
        if (lucid_type_get_struct_layout(runtime, value.type, &layout, nullptr) != LUCID_OK)
        {
            return;
        }
        for (uint32_t i = 0; i < layout.field_count; ++i)
        {
            lucid_struct_field_info field;
            if (lucid_type_get_struct_field(runtime, value.type, i, &field, nullptr) != LUCID_OK)
            {
                continue;
            }
            print_indent(depth);
            std::printf("%s = ", str_std(field.name).c_str());
            lucid_type_info type_info;
            if (field.word_count == 1 && field.word_offset < value.as.structure.word_count &&
                lucid_type_get_info(runtime, field.type, &type_info, nullptr) == LUCID_OK)
            {
                const uint64_t word = value.as.structure.words[field.word_offset];
                if (type_info.kind == LUCID_TYPE_BOOL)
                {
                    std::fputs(word != 0 ? "true\n" : "false\n", stdout);
                }
                else if (type_info.kind == LUCID_TYPE_INT)
                {
                    int64_t integer = 0;
                    std::memcpy(&integer, &word, sizeof(integer));
                    std::printf("%lld\n", static_cast<long long>(integer));
                }
                else if (type_info.kind == LUCID_TYPE_FLOAT)
                {
                    double floating = 0;
                    std::memcpy(&floating, &word, sizeof(floating));
                    std::printf("%.17g\n", floating);
                }
                else
                {
                    std::printf("%s\n", kind_name(type_info.kind));
                }
            }
            else
            {
                std::fputs("struct\n", stdout);
            }
        }
    }

    void print_data_value(lucid_runtime *runtime, const lucid_data_value &value, int depth)
    {
        switch (value.kind)
        {
        case LUCID_DATA_NONE:
            std::fputs("None\n", stdout);
            break;
        case LUCID_DATA_BOOL:
            std::fputs(value.as.boolean ? "true\n" : "false\n", stdout);
            break;
        case LUCID_DATA_INT:
            std::printf("%lld\n", static_cast<long long>(value.as.integer));
            break;
        case LUCID_DATA_FLOAT:
            std::printf("%.17g\n", value.as.floating);
            break;
        case LUCID_DATA_STRING:
            std::fputc('"', stdout);
            if (value.as.string.data && value.as.string.length > 0)
            {
                std::fwrite(value.as.string.data, 1, value.as.string.length, stdout);
            }
            std::fputs("\"\n", stdout);
            break;
        case LUCID_DATA_ENUM:
            std::printf("%s\n", str_std(value.as.enumeration.member).c_str());
            break;
        case LUCID_DATA_HANDLE:
            std::printf("handle %llu\n", static_cast<unsigned long long>(value.as.handle.bits));
            break;
        case LUCID_DATA_STRUCT:
            std::fputs("struct\n", stdout);
            if (depth < 4)
            {
                print_struct_fields(runtime, value, depth + 1);
            }
            break;
        case LUCID_DATA_OBJECT:
        {
            std::fputs("object\n", stdout);
            if (depth >= 4 || value.as.view.token == 0)
            {
                break;
            }
            uint32_t count = 0;
            if (lucid_view_field_count(runtime, value.as.view, &count, nullptr) != LUCID_OK)
            {
                break;
            }
            for (uint32_t i = 0; i < count; ++i)
            {
                lucid_field_info info;
                lucid_data_value field;
                std::memset(&field, 0, sizeof(field));
                if (lucid_view_field_info(runtime, value.as.view, i, &info, nullptr) != LUCID_OK ||
                    lucid_view_get_field(runtime, value.as.view, i, &field, nullptr) != LUCID_OK)
                {
                    continue;
                }
                print_indent(depth + 1);
                std::printf("%s = ", str_std(info.name).c_str());
                print_data_value(runtime, field, depth + 1);
            }
            break;
        }
        case LUCID_DATA_ARRAY:
        case LUCID_DATA_TUPLE:
        {
            uint32_t count = 0;
            if (value.as.view.token == 0 ||
                lucid_view_sequence_count(runtime, value.as.view, &count, nullptr) != LUCID_OK)
            {
                std::fputs(value.kind == LUCID_DATA_ARRAY ? "array\n" : "tuple\n", stdout);
                break;
            }
            std::printf("%s %u\n", value.kind == LUCID_DATA_ARRAY ? "array" : "tuple", count);
            const uint32_t shown = count < 8 ? count : 8;
            for (uint32_t i = 0; i < shown && depth < 4; ++i)
            {
                lucid_data_value element;
                std::memset(&element, 0, sizeof(element));
                if (lucid_view_get_element(runtime, value.as.view, i, &element, nullptr) != LUCID_OK)
                {
                    continue;
                }
                print_indent(depth + 1);
                std::printf("[%u] = ", i);
                print_data_value(runtime, element, depth + 1);
            }
            break;
        }
        case LUCID_DATA_MAP:
        {
            uint32_t count = 0;
            if (value.as.view.token == 0 ||
                lucid_view_map_count(runtime, value.as.view, &count, nullptr) != LUCID_OK)
            {
                std::fputs("map\n", stdout);
                break;
            }
            std::printf("map %u\n", count);
            const uint32_t shown = count < 8 ? count : 8;
            for (uint32_t i = 0; i < shown && depth < 4; ++i)
            {
                lucid_data_value key;
                lucid_data_value entry;
                std::memset(&key, 0, sizeof(key));
                std::memset(&entry, 0, sizeof(entry));
                if (lucid_view_get_map_entry(runtime, value.as.view, i, &key, &entry, nullptr) !=
                    LUCID_OK)
                {
                    continue;
                }
                print_indent(depth + 1);
                std::fputs("key = ", stdout);
                print_data_value(runtime, key, depth + 1);
                print_indent(depth + 1);
                std::fputs("value = ", stdout);
                print_data_value(runtime, entry, depth + 1);
            }
            break;
        }
        case LUCID_DATA_FUNCTION:
            std::fputs("function\n", stdout);
            break;
        case LUCID_DATA_CLOSURE:
            std::fputs("closure\n", stdout);
            break;
        default:
            std::fputs("unknown\n", stdout);
            break;
        }
    }

    bool print_frames(lucid_runtime *runtime, lucid_task task, lucid_error &error)
    {
        uint32_t frames = 0;
        if (lucid_debug_frame_count(runtime, task, &frames, &error) != LUCID_OK)
        {
            print_error(error);
            return false;
        }
        for (uint32_t frame_index = 0; frame_index < frames; ++frame_index)
        {
            lucid_frame_info frame;
            std::memset(&frame, 0, sizeof(frame));
            if (lucid_debug_frame_info(runtime, task, frame_index, &frame, &error) != LUCID_OK)
            {
                print_error(error);
                return false;
            }
            std::printf("#%u %s (%s:%u:%u)\n", frame_index, str_std(frame.function).c_str(),
                        str_std(frame.source).c_str(), frame.line, frame.column);
            uint32_t locals = 0;
            lucid_status local_status =
                lucid_debug_local_count(runtime, task, frame_index, &locals, &error);
            if (local_status == LUCID_ERR_DEBUG_UNAVAILABLE)
            {
                std::fputs("  locals unavailable\n", stdout);
                continue;
            }
            if (local_status != LUCID_OK)
            {
                print_error(error);
                return false;
            }
            for (uint32_t local_index = 0; local_index < locals; ++local_index)
            {
                lucid_local_info info;
                std::memset(&info, 0, sizeof(info));
                lucid_data_value value;
                std::memset(&value, 0, sizeof(value));
                if (lucid_debug_local_info(runtime, task, frame_index, local_index, &info,
                                           &error) != LUCID_OK ||
                    lucid_debug_local_get(runtime, task, frame_index, local_index, &value,
                                          &error) != LUCID_OK)
                {
                    print_error(error);
                    return false;
                }
                std::printf("  %s = ", str_std(info.name).c_str());
                print_data_value(runtime, value, 1);
            }
        }
        return true;
    }

    void print_stop(lucid_runtime *runtime, lucid_task task, lucid_run_outcome outcome,
                    const lucid_value &result, lucid_error &error, bool &failed)
    {
        std::printf("%s\n", run_name(outcome));
        if (outcome == LUCID_RUN_PAUSED)
        {
            if (!print_frames(runtime, task, error))
            {
                failed = true;
            }
        }
        else if (outcome == LUCID_RUN_DONE)
        {
            lucid_host::print_value(stdout, result);
            std::fputc('\n', stdout);
        }
    }

    int command_debug(const std::string &path, int argc, char **argv)
    {
        lucid_limits limits = lucid_limits_default();
        uint64_t fuel = LUCID_DEFAULT_FUEL;
        std::vector<std::pair<std::string, uint32_t>> breaks;
        std::vector<lucid_step_mode> steps;
        int index = 0;
        while (index < argc)
        {
            std::string arg = argv[index];
            if (arg == "--fuel" && index + 1 < argc)
            {
                fuel = std::strtoull(argv[index + 1], nullptr, 10);
                index += 2;
            }
            else if (arg == "--memory" && index + 1 < argc)
            {
                limits.memory_bytes = std::strtoull(argv[index + 1], nullptr, 10);
                index += 2;
            }
            else if (arg == "--stack" && index + 1 < argc)
            {
                limits.max_stack_depth =
                    static_cast<uint32_t>(std::strtoul(argv[index + 1], nullptr, 10));
                index += 2;
            }
            else if (arg == "--break" && index + 2 < argc)
            {
                const char *line_text = argv[index + 2];
                char *end = nullptr;
                unsigned long line = std::strtoul(line_text, &end, 10);
                if (!end || *end != '\0' || line == 0)
                {
                    std::fprintf(stderr, "lucid_refhost: breakpoint line must be a positive integer\n");
                    return 2;
                }
                breaks.emplace_back(argv[index + 1], static_cast<uint32_t>(line));
                index += 3;
            }
            else if (arg == "--step" && index + 1 < argc)
            {
                lucid_step_mode step = LUCID_STEP_CONTINUE;
                if (!parse_step(argv[index + 1], step))
                {
                    std::fprintf(stderr,
                                 "lucid_refhost: step must be into, over, out, or continue\n");
                    return 2;
                }
                steps.push_back(step);
                index += 2;
            }
            else
            {
                break;
            }
        }
        if (index >= argc)
        {
            std::fprintf(stderr,
                         "usage: lucid_refhost <module.lux> debug [--fuel N] [--memory N] "
                         "[--stack N] [--break <source> <line>]... [--step "
                         "into|over|out|continue]... <export> [args...]\n");
            return 2;
        }
        std::string export_name = argv[index++];
        int arg_start = index;

        Session session;
        if (!session.open(path, false, &limits))
        {
            return 1;
        }
        lucid_export_info export_info;
        if (!find_export(session.runtime, session.module, export_name, export_info))
        {
            std::fprintf(stderr, "lucid_refhost: unknown export '%s'\n", export_name.c_str());
            return 1;
        }
        lucid_type_info function_info;
        if (lucid_type_get_info(session.runtime, export_info.type, &function_info,
                                &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        uint32_t provided = static_cast<uint32_t>(argc - arg_start);
        if (provided != function_info.param_count)
        {
            std::fprintf(stderr,
                         "lucid_refhost: export expects %u argument(s), got %u\n",
                         function_info.param_count, provided);
            return 1;
        }
        std::vector<lucid_value> args(provided);
        for (uint32_t i = 0; i < provided; ++i)
        {
            lucid_type child{0};
            if (lucid_type_get_child(session.runtime, export_info.type, i, &child,
                                     &session.error) != LUCID_OK)
            {
                print_error(session.error);
                return 1;
            }
            lucid_type_info child_info;
            if (lucid_type_get_info(session.runtime, child, &child_info, &session.error) !=
                LUCID_OK)
            {
                print_error(session.error);
                return 1;
            }
            std::string parse_error;
            if (!lucid_host::parse_typed_value(child_info.kind, argv[arg_start + i], args[i],
                                               parse_error))
            {
                std::fprintf(stderr, "lucid_refhost: argument %u: %s\n", i, parse_error.c_str());
                return 1;
            }
        }
        for (const std::pair<std::string, uint32_t> &stop : breaks)
        {
            uint32_t id = 0;
            if (lucid_debug_set_breakpoint(
                    session.runtime, session.instance,
                    lucid_str{stop.first.data(), stop.first.size()}, stop.second, &id,
                    &session.error) != LUCID_OK)
            {
                print_error(session.error);
                return 1;
            }
            std::printf("breakpoint %u %s:%u\n", id, stop.first.c_str(), stop.second);
        }

        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        std::string qualified = str_std(export_info.name);
        if (lucid_call(session.runtime, session.instance,
                       lucid_str{qualified.data(), qualified.size()},
                       args.empty() ? nullptr : args.data(), provided, fuel, &outcome, &task,
                       &result, &session.error) != LUCID_OK)
        {
            print_error(session.error);
            return 1;
        }
        bool failed = false;
        print_stop(session.runtime, task, outcome, result, session.error, failed);
        for (lucid_step_mode step : steps)
        {
            if (failed)
            {
                break;
            }
            if (task.token == 0)
            {
                std::fprintf(stderr, "lucid_refhost: no task to step\n");
                return 1;
            }
            std::printf("step %s\n", step_name(step));
            if (lucid_task_run(session.runtime, task, fuel, step, &outcome, &result,
                               &session.error) != LUCID_OK)
            {
                print_error(session.error);
                failed = true;
                break;
            }
            print_stop(session.runtime, task, outcome, result, session.error, failed);
        }
        if (task.token != 0)
        {
            lucid_task_release(session.runtime, task, nullptr);
        }
        return failed ? 1 : 0;
    }
} // namespace

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr,
                     "usage: lucid_refhost <module.lux> <command> [args]\n"
                     "commands: inspect, manifest, call, get-state, set-state, snapshot, "
                     "restore, reload, debug\n");
        return 2;
    }
    std::string path = argv[1];
    std::string command = argv[2];
    if (command == "inspect")
    {
        return command_inspect(path);
    }
    if (command == "manifest")
    {
        return command_manifest(path);
    }
    if (command == "call")
    {
        return command_call(path, argc - 3, argv + 3);
    }
    if (command == "get-state")
    {
        if (argc != 4)
        {
            std::fprintf(stderr, "usage: lucid_refhost <module.lux> get-state <name>\n");
            return 2;
        }
        return command_get_state(path, argv[3]);
    }
    if (command == "set-state")
    {
        if (argc != 5)
        {
            std::fprintf(stderr,
                         "usage: lucid_refhost <module.lux> set-state <name> <value>\n");
            return 2;
        }
        return command_set_state(path, argv[3], argv[4]);
    }
    if (command == "snapshot")
    {
        if (argc != 4)
        {
            std::fprintf(stderr,
                         "usage: lucid_refhost <module.lux> snapshot <outfile>\n");
            return 2;
        }
        return command_snapshot(path, argv[3]);
    }
    if (command == "restore")
    {
        if (argc != 4)
        {
            std::fprintf(stderr,
                         "usage: lucid_refhost <module.lux> restore <infile>\n");
            return 2;
        }
        return command_restore(path, argv[3]);
    }
    if (command == "reload")
    {
        if (argc != 4)
        {
            std::fprintf(stderr,
                         "usage: lucid_refhost <old.lux> reload <new.lux>\n");
            return 2;
        }
        return command_reload(path, argv[3]);
    }
    if (command == "debug")
    {
        return command_debug(path, argc - 3, argv + 3);
    }
    std::fprintf(stderr, "lucid_refhost: unknown command '%s'\n", command.c_str());
    return 2;
}
