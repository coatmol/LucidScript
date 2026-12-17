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

    std::filesystem::remove_all(temp, ec);
    std::printf("tool_tests passed\n");
    return 0;
}
