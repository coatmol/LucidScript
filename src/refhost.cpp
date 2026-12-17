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
} // namespace

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr,
                     "usage: lucid_refhost <module.lux> <command> [args]\n"
                     "commands: inspect, manifest, call, get-state, set-state, snapshot, "
                     "restore\n");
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
    std::fprintf(stderr, "lucid_refhost: unknown command '%s'\n", command.c_str());
    return 2;
}
