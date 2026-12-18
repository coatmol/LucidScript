#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#define CHECK(cond)                                                                      \
    do                                                                                   \
    {                                                                                    \
        if (!(cond))                                                                     \
        {                                                                                \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

namespace
{
    std::string quote(const std::string &text)
    {
        return "\"" + text + "\"";
    }

    struct ProcessResult
    {
        int exit_code = -1;
        std::string output;
    };

    ProcessResult run_process(const std::string &command, const std::filesystem::path &output_path)
    {
        std::error_code ec;
        std::filesystem::remove(output_path, ec);
#ifdef _WIN32
        // cmd.exe /c strips the first and last quote when the command starts
        // with a quoted path, so wrap the whole redirected command once more.
        std::string full = "\"" + command + " > " + quote(output_path.string()) +
                           " 2>&1\"";
#else
        std::string full = command + " > " + quote(output_path.string()) + " 2>&1";
#endif
        int code = std::system(full.c_str());
        ProcessResult result;
#ifdef _WIN32
        result.exit_code = code;
#else
        result.exit_code = WIFEXITED(code) ? WEXITSTATUS(code) : -1;
#endif
        std::ifstream stream(output_path, std::ios::binary);
        std::ostringstream buffer;
        buffer << stream.rdbuf();
        result.output = buffer.str();
        return result;
    }

    bool contains(const std::string &text, const std::string &needle)
    {
        return text.find(needle) != std::string::npos;
    }

    void write_text(const std::filesystem::path &path, const std::string &text)
    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream << text;
        CHECK(static_cast<bool>(stream));
    }

    std::string trim(std::string text)
    {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' ||
                                 text.back() == ' ' || text.back() == '\t'))
        {
            text.pop_back();
        }
        return text;
    }

    std::string last_line(const std::string &text)
    {
        std::string trimmed = trim(text);
        std::size_t pos = trimmed.find_last_of('\n');
        if (pos == std::string::npos)
        {
            return trimmed;
        }
        return trim(trimmed.substr(pos + 1));
    }
} // namespace

int main(int argc, char **argv)
{
    CHECK(argc == 3);
    std::string lucid = argv[1];
    std::string refhost = argv[2];

    std::filesystem::path temp =
        std::filesystem::temp_directory_path() / "lucid_tool_tests";
    std::error_code ec;
    std::filesystem::create_directories(temp, ec);
    CHECK(!ec);

    const std::string source_text = "state counter: Int = 0\n"
                                    "extern def print(text: String) -> None\n"
                                    "extern def echo(value: Int) -> Int\n"
                                    "\n"
                                    "export def add(a: Int, b: Int) -> Int:\n"
                                    "    return a + b\n"
                                    "\n"
                                    "export def greet(name: String) -> String:\n"
                                    "    return \"hello \" + name\n"
                                    "\n"
                                    "export def call_host() -> Int:\n"
                                    "    counter = counter + 1\n"
                                    "    print(\"from host\")\n"
                                    "    return echo(41) + counter\n"
                                    "\n"
                                    "export def floor_mod(a: Int, b: Int) -> Int:\n"
                                    "    return a % b\n";
    std::filesystem::path source = temp / "tool_demo.luc";
    std::filesystem::path compiled = temp / "tool_demo.lux";
    std::filesystem::path snapshot = temp / "tool_demo.luxs";
    std::filesystem::path log = temp / "output.txt";
    write_text(source, source_text);

    {
        ProcessResult r = run_process(quote(lucid) + " --version", log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "lucid 1.0.0"));
    }
    {
        ProcessResult r = run_process(quote(lucid) + " check " + quote(source.string()), log);
        CHECK(r.exit_code == 0);
    }
    {
        ProcessResult r = run_process(quote(lucid) + " build " + quote(source.string()) +
                                          " -o " + quote(compiled.string()),
                                      log);
        CHECK(r.exit_code == 0);
        std::ifstream module(compiled, std::ios::binary);
        char magic[4] = {0, 0, 0, 0};
        module.read(magic, 4);
        CHECK(module.gcount() == 4);
        CHECK(magic[0] == 'L' && magic[1] == 'U' && magic[2] == 'X' && magic[3] == 'M');
    }
    {
        ProcessResult r = run_process(quote(lucid) + " run " + quote(source.string()) +
                                          " add 20 22",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(last_line(r.output) == "42");
    }
    {
        const auto root = temp / "incremental.luc";
        const auto leaf = temp / "dependency.luc";
        const auto artifact = temp / "incremental.lux";
        const auto triggers = temp / "triggers.txt";
        write_text(leaf, "export Int Answer()\n    return 42\nend\n");
        write_text(root, "import dependency as dep\nexport Int Run()\n    return dep.Answer()\nend\n");
        write_text(triggers, "\n");
        auto r = run_process(quote(lucid) + " build " + quote(root.string()) + " --incremental -o " +
                             quote(artifact.string()) + " < " + quote(triggers.string()), log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "reused 0 compiled module(s)"));
        CHECK(contains(r.output, "reused 2 compiled module(s)"));
        r = run_process(quote(lucid) + " run " + quote(artifact.string()) + " Run", log);
        CHECK(r.exit_code == 0);
        CHECK(last_line(r.output) == "42");
    }
    {
        ProcessResult r = run_process(quote(lucid) + " run " + quote(compiled.string()) +
                                          " greet world",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(last_line(r.output) == "hello world");
    }
    {
        ProcessResult r = run_process(quote(lucid) + " run " + quote(compiled.string()) +
                                          " floor_mod -7 3",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(last_line(r.output) == "2");
    }
    {
        ProcessResult r = run_process(quote(lucid) + " run " + quote(compiled.string()) +
                                          " call_host",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "from host"));
        CHECK(contains(r.output, "42"));
    }
    {
        ProcessResult r = run_process(quote(lucid) + " emit-manifest " +
                                          quote(compiled.string()),
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "\"schema\":\"lucid.manifest/1\""));
    }
    {
        ProcessResult r = run_process(quote(refhost) + " " + quote(compiled.string()) +
                                          " inspect",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "module: tool_demo"));
        CHECK(contains(r.output, "exports: 4"));
        CHECK(contains(r.output, "imports: 2"));
    }
    {
        ProcessResult r = run_process(quote(refhost) + " " + quote(compiled.string()) +
                                          " call add 3 4",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(trim(r.output) == "7");
    }
    {
        ProcessResult r = run_process(quote(refhost) + " " + quote(compiled.string()) +
                                          " call greet lucid",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(trim(r.output) == "hello lucid");
    }
    {
        ProcessResult r = run_process(quote(refhost) + " " + quote(compiled.string()) +
                                          " call call_host",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "from host"));
        CHECK(contains(r.output, "42"));
    }
    {
        ProcessResult r = run_process(quote(refhost) + " " + quote(compiled.string()) +
                                          " get-state counter",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(trim(r.output) == "0");
    }
    {
        ProcessResult r = run_process(quote(refhost) + " " + quote(compiled.string()) +
                                          " snapshot " + quote(snapshot.string()),
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "snapshot"));
        CHECK(std::filesystem::exists(snapshot));
        std::ifstream bytes(snapshot, std::ios::binary);
        char magic[4] = {0, 0, 0, 0};
        bytes.read(magic, 4);
        CHECK(bytes.gcount() == 4);
        CHECK(magic[0] == 'L' && magic[1] == 'U' && magic[2] == 'X' && magic[3] == 'S');
    }
    {
        ProcessResult r = run_process(quote(refhost) + " " + quote(compiled.string()) +
                                          " restore " + quote(snapshot.string()),
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "restored"));
    }
    {
        ProcessResult r = run_process(quote(refhost) + " " + quote(compiled.string()) +
                                          " call add 1",
                                      log);
        CHECK(r.exit_code != 0);
        CHECK(contains(r.output, "expects 2"));
    }
    {
        ProcessResult r = run_process(quote(lucid) + " run " + quote(compiled.string()) +
                                          " call_host --fuel 0",
                                      log);
        CHECK(r.exit_code != 0);
    }
    {
        std::filesystem::path bad = temp / "bad.lux";
        write_text(bad, "not a module");
        ProcessResult r = run_process(quote(refhost) + " " + quote(bad.string()) + " inspect",
                                      log);
        CHECK(r.exit_code != 0);
        CHECK(contains(r.output, "error["));
    }
    {
        const std::string debug_text =
            "export Int leaf(Int n)\n"
            "    Int doubled = n + n\n"
            "    return doubled\n"
            "end\n"
            "export Int grow(Int n)\n"
            "    Int v = leaf(n)\n"
            "    return v\n"
            "end\n"
            "export Int add(Int a, Int b)\n"
            "    Int sum = a + b\n"
            "    return sum\n"
            "end\n"
            "class Box\n"
            "    Int value = 0\n"
            "    Void init(Int v)\n"
            "        self.value = v\n"
            "    end\n"
            "end\n"
            "export Int hold()\n"
            "    Box box = Box(7)\n"
            "    return 0\n"
            "end\n";
        std::filesystem::path debug_source = temp / "debug_demo.luc";
        std::filesystem::path debug_module = temp / "debug_demo.lux";
        std::filesystem::path stripped_module = temp / "debug_demo_stripped.lux";
        write_text(debug_source, debug_text);
        ProcessResult built = run_process(quote(lucid) + " build " + quote(debug_source.string()) +
                                              " -o " + quote(debug_module.string()),
                                          log);
        CHECK(built.exit_code == 0);
        const std::string source_arg = quote(debug_source.string());
        {
            ProcessResult r = run_process(quote(refhost) + " " + quote(debug_module.string()) +
                                              " debug --break " + source_arg +
                                              " 11 --step over add 1 2",
                                          log);
            CHECK(r.exit_code == 0);
            CHECK(contains(r.output, "paused"));
            CHECK(contains(r.output, "sum = 3"));
            CHECK(contains(r.output, "step over"));
            CHECK(contains(r.output, "done"));
            CHECK(last_line(r.output) == "3");
        }
        {
            ProcessResult r = run_process(quote(refhost) + " " + quote(debug_module.string()) +
                                              " debug --break " + source_arg + " 21 hold",
                                          log);
            CHECK(r.exit_code == 0);
            CHECK(contains(r.output, "paused"));
            CHECK(contains(r.output, "box = object"));
            CHECK(contains(r.output, "value = 7"));
        }
        {
            ProcessResult r = run_process(quote(refhost) + " " + quote(debug_module.string()) +
                                              " debug --break " + source_arg +
                                              " 6 --step into --step out grow 4",
                                          log);
            CHECK(r.exit_code == 0);
            const std::size_t into = r.output.find("step into");
            CHECK(into != std::string::npos);
            const std::size_t leaf = r.output.find("leaf", into);
            CHECK(leaf != std::string::npos);
            const std::size_t out_step = r.output.find("step out", leaf);
            CHECK(out_step != std::string::npos);
            CHECK(r.output.find("grow", out_step) != std::string::npos);
        }
        ProcessResult stripped =
            run_process(quote(lucid) + " build " + quote(debug_source.string()) + " -o " +
                            quote(stripped_module.string()) + " --strip-locals",
                        log);
        CHECK(stripped.exit_code == 0);
        {
            ProcessResult r = run_process(quote(refhost) + " " + quote(stripped_module.string()) +
                                              " debug --break " + source_arg + " 11 add 1 2",
                                          log);
            CHECK(r.exit_code == 0);
            CHECK(contains(r.output, "paused"));
            CHECK(contains(r.output, "#0"));
            CHECK(contains(r.output, "locals unavailable"));
        }
    }
    {
        std::filesystem::path manifest = temp / "tool_demo.json";
        ProcessResult r = run_process(quote(lucid) + " build " + quote(source.string()) +
                                          " -o " + quote(compiled.string()) + " --manifest " +
                                          quote(manifest.string()),
                                      log);
        CHECK(r.exit_code == 0);
        std::ifstream stream(manifest, std::ios::binary);
        std::ostringstream buffer;
        buffer << stream.rdbuf();
        CHECK(contains(buffer.str(), "\"schema\":\"lucid.manifest/1\""));
        std::filesystem::path emitted = temp / "emitted.json";
        ProcessResult written = run_process(quote(lucid) + " emit-manifest " +
                                                quote(compiled.string()) + " -o " +
                                                quote(emitted.string()),
                                            log);
        CHECK(written.exit_code == 0);
        std::ifstream emitted_stream(emitted, std::ios::binary);
        std::ostringstream emitted_buffer;
        emitted_buffer << emitted_stream.rdbuf();
        CHECK(contains(emitted_buffer.str(), "\"schema\":\"lucid.manifest/1\""));
    }
    {
        std::filesystem::path bad = temp / "missing_colon.luc";
        write_text(bad, "state attempts Int = 0\n");
        ProcessResult r = run_process(quote(lucid) + " check --json " + quote(bad.string()) +
                                          " " + quote(source.string()),
                                      log);
        CHECK(r.exit_code != 0);
        CHECK(contains(r.output, "\"code\":\"missing-colon\""));
        CHECK(contains(r.output, "missing_colon.luc"));
    }
    {
        std::filesystem::path modules = temp / "modules";
        std::filesystem::path app = temp / "app";
        std::filesystem::create_directories(modules, ec);
        std::filesystem::create_directories(app, ec);
        std::filesystem::path util = modules / "util.luc";
        std::filesystem::path main_source = app / "main.luc";
        std::filesystem::path bundled = temp / "bundled.lux";
        write_text(util, "export Int answer()\n    return 7\nend\n");
        write_text(main_source, "import util\nexport Int go()\n    return util.answer()\nend\n");
        ProcessResult built = run_process(quote(lucid) + " build " + quote(main_source.string()) +
                                              " -o " + quote(bundled.string()) +
                                              " --source-root " + quote(modules.string()),
                                          log);
        CHECK(built.exit_code == 0);
        ProcessResult r = run_process(quote(refhost) + " " + quote(bundled.string()) + " call go",
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(trim(r.output) == "7");
    }
    {
        std::filesystem::path old_dir = temp / "reload_old";
        std::filesystem::path new_dir = temp / "reload_new";
        std::filesystem::create_directories(old_dir, ec);
        std::filesystem::create_directories(new_dir, ec);
        std::filesystem::path old_source = old_dir / "state.luc";
        std::filesystem::path new_source = new_dir / "state.luc";
        std::filesystem::path old_module = temp / "reload_old.lux";
        std::filesystem::path new_module = temp / "reload_new.lux";
        write_text(old_source, "state counter: Int = 4\nexport Int read()\n    return counter\nend\n");
        write_text(new_source,
                   "@formerly(\"counter\")\nstate attempts: Int = 0\nexport Int read()\n"
                   "    return attempts\nend\n");
        ProcessResult old_built = run_process(quote(lucid) + " build " + quote(old_source.string()) +
                                                  " -o " + quote(old_module.string()),
                                              log);
        ProcessResult new_built = run_process(quote(lucid) + " build " + quote(new_source.string()) +
                                                  " -o " + quote(new_module.string()),
                                              log);
        CHECK(old_built.exit_code == 0);
        CHECK(new_built.exit_code == 0);
        ProcessResult r = run_process(quote(refhost) + " " + quote(old_module.string()) +
                                          " reload " + quote(new_module.string()),
                                      log);
        CHECK(r.exit_code == 0);
        CHECK(contains(r.output, "reloaded fields:"));
        CHECK(contains(r.output, "restored"));
    }

    std::filesystem::remove_all(temp, ec);
    std::printf("tool_tests passed\n");
    return 0;
}
