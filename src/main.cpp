#include "compiler.hpp"
#include "module_io.hpp"

#include "host_support.hpp"

#include <lucid/lucid.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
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

    std::string module_name_from_path(const std::string &path)
    {
        std::filesystem::path p(path);
        std::string stem = p.stem().string();
        if (stem.empty())
        {
            stem = "module";
        }
        return stem;
    }

    void report_diagnostic(const std::string &source_name, const std::string &source,
                           const lucid::Diagnostic &diag)
    {
        const auto &file = diag.source_name.empty() ? source_name : diag.source_name;
        std::string dependency;
        if (file != source_name) (void)read_file(file, dependency);
        std::fputs(lucid::diagnostic_text(file, file == source_name ? source : dependency, diag).c_str(), stderr);
    }

    void report_warning(const std::string &source_name, const lucid::Diagnostic &diag)
    {
        const auto &file = diag.source_name.empty() ? source_name : diag.source_name;
        std::fprintf(stderr, "%s:%u:%u: warning[%s]: %s\n", file.c_str(), diag.line,
                     diag.column, diag.code.c_str(), diag.message.c_str());
    }

    bool compile_to_module(const std::string &path, lucid::Module &module,
                           const lucid::CompileOptions &extra = {},
                           lucid::IncrementalCompiler *session = nullptr)
    {
        std::string source;
        if (!read_file(path, source))
        {
            std::fprintf(stderr, "lucid: cannot read '%s'\n", path.c_str());
            return false;
        }
        lucid::CompileOptions options = extra;
        std::filesystem::path file(path);
        if (options.base_directory.empty())
        {
            options.base_directory = file.parent_path().string();
        }
        lucid::CompileResult result = session
            ? session->compile(source, module_name_from_path(path), path, options)
            : lucid::compile_source(source, module_name_from_path(path), path, options);
        if (!result.ok)
        {
            report_diagnostic(path, source, result.diagnostic);
            for (std::size_t i = 1; i < result.diagnostics.size(); ++i)
            {
                report_diagnostic(path, source, result.diagnostics[i]);
            }
            for (const lucid::Diagnostic &warning : result.warnings)
            {
                report_warning(path, warning);
            }
            return false;
        }
        for (const lucid::Diagnostic &warning : result.warnings)
        {
            report_warning(path, warning);
        }
        if (session)
            std::fprintf(stderr, "lucid: reused %zu compiled module(s)%s\n", result.reused_modules,
                         result.cache_hit ? " (artifact cache hit)" : "");
        module = std::move(result.module);
        return true;
    }

    bool has_suffix(const std::string &text, const char *suffix)
    {
        std::size_t length = std::strlen(suffix);
        return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
    }

    bool produce_module_bytes(const std::string &path, std::vector<std::uint8_t> &bytes)
    {
        if (has_suffix(path, ".lux"))
        {
            std::string data;
            if (!read_file(path, data))
            {
                std::fprintf(stderr, "lucid: cannot read '%s'\n", path.c_str());
                return false;
            }
            bytes.assign(data.begin(), data.end());
            return true;
        }
        lucid::Module module;
        if (!compile_to_module(path, module))
        {
            return false;
        }
        try
        {
            bytes = lucid::write_module(module);
        }
        catch (...)
        {
            std::fprintf(stderr, "lucid: failed to serialize module\n");
            return false;
        }
        return true;
    }

    void print_error(const lucid_error &error)
    {
        std::fprintf(stderr, "lucid: error[%d]: %s\n", static_cast<int>(error.status),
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

    std::string json_quote(const std::string &text)
    {
        std::string out = "\"";
        for (unsigned char c : text)
        {
            if (c == '\\' || c == '"')
            {
                out.push_back('\\');
                out.push_back(static_cast<char>(c));
            }
            else if (c == '\n')
            {
                out += "\\n";
            }
            else if (c == '\r')
            {
                out += "\\r";
            }
            else
            {
                out.push_back(static_cast<char>(c));
            }
        }
        out.push_back('"');
        return out;
    }

    bool check_source(const std::string &path, const lucid::CompileOptions &options, bool json,
                      std::string &json_items)
    {
        std::string source;
        if (!read_file(path, source))
        {
            std::fprintf(stderr, "lucid: cannot read '%s'\n", path.c_str());
            return false;
        }
        lucid::CompileOptions local = options;
        if (local.base_directory.empty())
        {
            local.base_directory = std::filesystem::path(path).parent_path().string();
        }
        lucid::CompileResult result =
            lucid::compile_source(source, module_name_from_path(path), path, local);
        std::vector<lucid::Diagnostic> diagnostics = result.diagnostics;
        if (diagnostics.empty() && result.diagnostic.valid)
        {
            diagnostics.push_back(result.diagnostic);
        }
        diagnostics.insert(diagnostics.end(), result.warnings.begin(), result.warnings.end());
        if (json)
        {
            for (const lucid::Diagnostic &diag : diagnostics)
            {
                if (!diag.valid && diag.message.empty())
                {
                    continue;
                }
                if (!json_items.empty())
                {
                    json_items.push_back(',');
                }
                json_items += "{\"file\":" + json_quote(diag.source_name.empty() ? path : diag.source_name) +
                              ",\"diagnostic\":" + lucid::diagnostic_json(diag) + "}";
            }
        }
        else if (!result.ok)
        {
            report_diagnostic(path, source, result.diagnostic);
            for (std::size_t i = 1; i < result.diagnostics.size(); ++i)
            {
                report_diagnostic(path, source, result.diagnostics[i]);
            }
            for (const lucid::Diagnostic &warning : result.warnings)
            {
                report_warning(path, warning);
            }
        }
        else
        {
            for (const lucid::Diagnostic &warning : result.warnings)
            {
                report_warning(path, warning);
            }
        }
        return result.ok;
    }

    int command_check(int argc, char **argv)
    {
        if (argc < 3)
        {
            std::fprintf(stderr,
                         "usage: lucid check <file.luc>... [--json] [--previous-manifest <file.json>]\n");
            return 2;
        }
        lucid::CompileOptions options;
        std::vector<std::string> paths;
        bool json = false;
        for (int i = 2; i < argc; ++i)
        {
            std::string arg = argv[i];
            if (arg == "--previous-manifest" && i + 1 < argc)
            {
                std::string manifest;
                if (!read_file(argv[++i], manifest))
                {
                    std::fprintf(stderr, "lucid: cannot read '%s'\n", argv[i]);
                    return 1;
                }
                options.previous_manifest = std::move(manifest);
            }
            else if (arg == "--json")
            {
                json = true;
            }
            else if (!arg.empty() && arg[0] == '-')
            {
                std::fprintf(stderr, "lucid: unknown or incomplete option '%s'\n", arg.c_str());
                return 2;
            }
            else
            {
                paths.push_back(arg);
            }
        }
        if (paths.empty())
        {
            std::fprintf(stderr,
                         "usage: lucid check <file.luc>... [--json] [--previous-manifest <file.json>]\n");
            return 2;
        }
        std::string json_items;
        int status = 0;
        for (const std::string &path : paths)
        {
            if (!check_source(path, options, json, json_items))
            {
                status = 1;
            }
        }
        if (json)
        {
            std::printf("[%s]\n", json_items.c_str());
        }
        return status;
    }

    bool manifest_text(const std::vector<std::uint8_t> &bytes, std::string &out)
    {
        lucid_runtime *runtime = nullptr;
        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        if (lucid_runtime_create(&runtime, &error) != LUCID_OK)
        {
            print_error(error);
            return false;
        }
        lucid_module module{0};
        if (lucid_module_load(runtime, bytes.data(), bytes.size(), &module, &error) != LUCID_OK)
        {
            print_error(error);
            lucid_runtime_destroy(runtime);
            return false;
        }
        lucid_bytes json{nullptr, 0};
        if (lucid_module_manifest_json(runtime, module, 0, &json, &error) != LUCID_OK)
        {
            print_error(error);
            lucid_module_release(runtime, module, nullptr);
            lucid_runtime_destroy(runtime);
            return false;
        }
        if (json.data != nullptr && json.length > 0)
        {
            out.assign(reinterpret_cast<const char *>(json.data), json.length);
        }
        else
        {
            out.clear();
        }
        if (out.empty() || out.back() != '\n')
        {
            out.push_back('\n');
        }
        lucid_bytes_release(runtime, &json);
        lucid_module_release(runtime, module, nullptr);
        lucid_runtime_destroy(runtime);
        return true;
    }

    int build_once(const std::string &input, const std::string &output,
                   const std::string &manifest_path, const lucid::CompileOptions &options,
                   lucid::IncrementalCompiler *session)
    {
        lucid::Module module;
        if (!compile_to_module(input, module, options, session)) return 1;
        std::vector<std::uint8_t> bytes;
        try
        {
            bytes = lucid::write_module(module);
        }
        catch (...)
        {
            std::fprintf(stderr, "lucid: failed to serialize module\n");
            return 1;
        }
        if (!write_file(output, bytes.data(), bytes.size()))
        {
            std::fprintf(stderr, "lucid: cannot write '%s'\n", output.c_str());
            return 1;
        }
        if (!manifest_path.empty())
        {
            std::string json;
            if (!manifest_text(bytes, json)) return 1;
            if (!write_file(manifest_path, json.data(), json.size()))
            {
                std::fprintf(stderr, "lucid: cannot write '%s'\n", manifest_path.c_str());
                return 1;
            }
        }
        return 0;
    }

    int command_build(int argc, char **argv)
    {
        if (argc < 3)
        {
            std::fprintf(stderr,
                         "usage: lucid build <file.luc> [-o <out.lux>] [--manifest <out.json>] "
                         "[--source-root <dir>] [--cache <dir>] [--strip-locals] [--incremental]\n");
            return 2;
        }
        std::string input = argv[2];
        std::string output;
        std::string manifest_path;
        lucid::CompileOptions options;
        bool incremental = false;
        for (int i = 3; i < argc; ++i)
        {
            std::string arg = argv[i];
            if (arg == "-o" && i + 1 < argc)
            {
                output = argv[++i];
            }
            else if (arg == "--manifest" && i + 1 < argc)
            {
                manifest_path = argv[++i];
            }
            else if (arg == "--source-root" && i + 1 < argc)
            {
                options.base_directory = argv[++i];
            }
            else if (arg == "--cache" && i + 1 < argc)
            {
                options.cache_enabled = true;
                options.cache_directory = argv[++i];
            }
            else if (arg == "--strip-locals")
            {
                options.strip_locals = true;
            }
            else if (arg == "--incremental")
            {
                incremental = true;
            }
            else
            {
                std::fprintf(stderr, "lucid: unknown or incomplete option '%s'\n", arg.c_str());
                return 2;
            }
        }
        if (output.empty())
        {
            std::filesystem::path p(input);
            p.replace_extension(".lux");
            output = p.string();
        }
        if (!incremental) return build_once(input, output, manifest_path, options, nullptr);
        lucid::IncrementalCompiler session;
        int status = build_once(input, output, manifest_path, options, &session);
        std::string trigger;
        while (std::getline(std::cin, trigger))
            status = build_once(input, output, manifest_path, options, &session);
        return status;
    }

    int command_emit_manifest(int argc, char **argv)
    {
        if (argc < 3)
        {
            std::fprintf(stderr, "usage: lucid emit-manifest <file.luc|file.lux> [-o <out.json>]\n");
            return 2;
        }
        std::string input = argv[2];
        std::string output;
        for (int i = 3; i < argc; ++i)
        {
            std::string arg = argv[i];
            if (arg == "-o" && i + 1 < argc)
            {
                output = argv[++i];
            }
            else
            {
                std::fprintf(stderr, "lucid: unknown or incomplete option '%s'\n", arg.c_str());
                return 2;
            }
        }
        std::vector<std::uint8_t> bytes;
        if (!produce_module_bytes(input, bytes))
        {
            return 1;
        }
        std::string json;
        if (!manifest_text(bytes, json))
        {
            return 1;
        }
        if (output.empty())
        {
            std::fwrite(json.data(), 1, json.size(), stdout);
            return 0;
        }
        if (!write_file(output, json.data(), json.size()))
        {
            std::fprintf(stderr, "lucid: cannot write '%s'\n", output.c_str());
            return 1;
        }
        return 0;
    }

    int command_run(int argc, char **argv)
    {
        if (argc < 3)
        {
            std::fprintf(stderr, "usage: lucid run <file.luc|file.lux> [export] [args...]\n");
            return 2;
        }
        std::string input = argv[2];
        std::vector<std::uint8_t> bytes;
        if (!produce_module_bytes(input, bytes))
        {
            return 1;
        }
        lucid_runtime *runtime = nullptr;
        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        if (lucid_runtime_create(&runtime, &error) != LUCID_OK)
        {
            print_error(error);
            return 1;
        }
        lucid_module module{0};
        if (lucid_module_load(runtime, bytes.data(), bytes.size(), &module, &error) != LUCID_OK)
        {
            print_error(error);
            lucid_runtime_destroy(runtime);
            return 1;
        }
        std::string export_name;
        int arg_start = 3;
        if (argc >= 4)
        {
            export_name = argv[3];
            arg_start = 4;
        }
        else
        {
            uint32_t count = 0;
            if (lucid_module_export_count(runtime, module, &count, &error) != LUCID_OK ||
                count == 0)
            {
                std::fprintf(stderr, "lucid: module has no exports\n");
                lucid_module_release(runtime, module, nullptr);
                lucid_runtime_destroy(runtime);
                return 1;
            }
            lucid_export_info info;
            if (lucid_module_get_export_info(runtime, module, 0, &info, &error) != LUCID_OK)
            {
                print_error(error);
                lucid_module_release(runtime, module, nullptr);
                lucid_runtime_destroy(runtime);
                return 1;
            }
            export_name.assign(info.name.data, info.name.length);
        }

        uint32_t export_count = 0;
        lucid_module_export_count(runtime, module, &export_count, nullptr);
        lucid_export_info export_info{};
        bool found_export = false;
        for (uint32_t i = 0; i < export_count; ++i)
        {
            lucid_export_info candidate;
            if (lucid_module_get_export_info(runtime, module, i, &candidate, nullptr) != LUCID_OK)
            {
                continue;
            }
            std::string candidate_name(candidate.name.data, candidate.name.length);
            std::string module_prefix;
            lucid_module_details details;
            if (lucid_module_get_info(runtime, module, &details, nullptr) == LUCID_OK)
            {
                module_prefix.assign(details.name.data, details.name.length);
                module_prefix.push_back('.');
            }
            if (candidate_name == export_name ||
                candidate_name == module_prefix + export_name)
            {
                export_info = candidate;
                found_export = true;
                break;
            }
        }
        if (!found_export)
        {
            std::fprintf(stderr, "lucid: unknown export '%s'\n", export_name.c_str());
            lucid_module_release(runtime, module, nullptr);
            lucid_runtime_destroy(runtime);
            return 1;
        }

        lucid_type_info function_info;
        if (lucid_type_get_info(runtime, export_info.type, &function_info, &error) != LUCID_OK)
        {
            print_error(error);
            lucid_module_release(runtime, module, nullptr);
            lucid_runtime_destroy(runtime);
            return 1;
        }
        uint32_t provided = static_cast<uint32_t>(argc - arg_start);
        if (provided != function_info.param_count)
        {
            std::fprintf(stderr, "lucid: export '%s' expects %u argument(s), got %u\n",
                         export_name.c_str(), function_info.param_count, provided);
            lucid_module_release(runtime, module, nullptr);
            lucid_runtime_destroy(runtime);
            return 1;
        }
        std::vector<lucid_value> args(provided);
        for (uint32_t i = 0; i < provided; ++i)
        {
            lucid_type child{0};
            if (lucid_type_get_child(runtime, export_info.type, i, &child, &error) != LUCID_OK)
            {
                print_error(error);
                lucid_module_release(runtime, module, nullptr);
                lucid_runtime_destroy(runtime);
                return 1;
            }
            lucid_type_info child_info;
            if (lucid_type_get_info(runtime, child, &child_info, &error) != LUCID_OK)
            {
                print_error(error);
                lucid_module_release(runtime, module, nullptr);
                lucid_runtime_destroy(runtime);
                return 1;
            }
            std::string parse_error;
            if (!lucid_host::parse_typed_value(child_info.kind, argv[arg_start + i], args[i],
                                               parse_error))
            {
                std::fprintf(stderr, "lucid: argument %u: %s\n", i, parse_error.c_str());
                lucid_module_release(runtime, module, nullptr);
                lucid_runtime_destroy(runtime);
                return 1;
            }
        }

        lucid_host::GenericHost host;
        if (lucid_host::setup_generic_host(runtime, module, stdout, host) != LUCID_OK)
        {
            std::fprintf(stderr, "lucid: failed to inspect module imports\n");
            lucid_module_release(runtime, module, nullptr);
            lucid_runtime_destroy(runtime);
            return 1;
        }
        lucid_instance instance{0};
        if (lucid_instance_create(runtime, module, nullptr,
                                  host.imports.empty() ? nullptr : host.imports.data(),
                                  static_cast<uint32_t>(host.imports.size()), &instance,
                                  &error) != LUCID_OK)
        {
            print_error(error);
            lucid_module_release(runtime, module, nullptr);
            lucid_runtime_destroy(runtime);
            return 1;
        }
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        lucid_status status =
            lucid_call(runtime, instance, lucid_str{export_name.data(), export_name.size()},
                       args.empty() ? nullptr : args.data(), provided, LUCID_DEFAULT_FUEL,
                       &outcome, &task, &result, &error);
        if (status != LUCID_OK)
        {
            print_error(error);
            lucid_instance_destroy(runtime, instance, nullptr);
            lucid_module_release(runtime, module, nullptr);
            lucid_runtime_destroy(runtime);
            return 1;
        }
        lucid_host::print_value(stdout, result);
        std::fputc('\n', stdout);
        if (task.token != 0)
        {
            lucid_task_release(runtime, task, nullptr);
        }
        lucid_instance_destroy(runtime, instance, nullptr);
        lucid_module_release(runtime, module, nullptr);
        lucid_runtime_destroy(runtime);
        return 0;
    }

    int command_lsp()
    {
        return lucid::run_language_server(std::cin, std::cout);
    }
} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr,
                     "usage: lucid <command> [args]\n"
                     "commands: check, build, run, emit-manifest, lsp, --version\n");
        return 2;
    }
    std::string command = argv[1];
    if (command == "--version" || command == "version")
    {
        std::printf("lucid %s\n", lucid_version_string());
        return 0;
    }
    if (command == "check")
    {
        return command_check(argc, argv);
    }
    if (command == "build")
    {
        return command_build(argc, argv);
    }
    if (command == "run")
    {
        return command_run(argc, argv);
    }
    if (command == "emit-manifest")
    {
        return command_emit_manifest(argc, argv);
    }
    if (command == "lsp")
    {
        return command_lsp();
    }
    std::fprintf(stderr, "lucid: unknown command '%s'\n", command.c_str());
    return 2;
}
