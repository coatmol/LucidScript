#include "test_common.hpp"
#include "vm.hpp"

#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>

namespace
{
    const char *kValidProgram = R"(state counter: Int = 0
state label: String = "ready"
state ratio: Float = 1.5
state flag: Bool = True

def helper(value: Int) -> Int:
    doubled = value * 2
    if doubled > 10:
        return doubled - 1
    elif doubled < 4:
        return 1
    else:
        return doubled + 1

export def add(a: Int, b: Int) -> Int:
    return a + b

export def classify(n: Int) -> Int:
    total = 0
    i = 0
    while i < n:
        i = i + 1
        if i == 2:
            continue
        if i == 7:
            break
        total = total + i
    if total > 100 and n > 0 or not (n == 0):
        return helper(total)
    return total

export def float_math(x: Float) -> Float:
    return (x / 2.0) + 1.25 * 3.0 - 0.5

export def strings(name: String) -> String:
    if name == "abc" and name != "xyz":
        return name + "!"
    return "none"

export def bools(a: Bool, b: Bool) -> Bool:
    return a and not b or a == b

def unused() -> None:
    pass
)";

    void test_valid_program()
    {
        lucid::Module module = test::compile_ok(kValidProgram, "main", "main.luc");
        CHECK_EQ(module.name, std::string("main"));
        CHECK_EQ(module.sources.size(), std::size_t(1));
        CHECK_EQ(module.sources[0], std::string("main.luc"));
        CHECK(module.source_hash.rfind("sha256:", 0) == 0);
        CHECK_EQ(module.source_hash.size(), std::size_t(7 + 64));
        CHECK_EQ(module.states.size(), std::size_t(4));
        CHECK_EQ(module.states[0].name, std::string("counter"));
        CHECK(!module.states[0].formerly.size());
        CHECK_EQ(module.exports.size(), std::size_t(5));
        CHECK_EQ(module.functions.size(), std::size_t(7));
        CHECK_EQ(module.imports.size(), std::size_t(0));

        bool saw_add = false;
        for (const lucid::Export &ex : module.exports)
        {
            if (ex.name == "add")
            {
                saw_add = true;
                const lucid::Function &fn = module.functions[ex.function];
                CHECK_EQ(fn.signature.params.size(), std::size_t(2));
                CHECK(fn.signature.params[0] == lucid::TypeKind::Int);
                CHECK(fn.signature.params[1] == lucid::TypeKind::Int);
                CHECK(fn.signature.ret == lucid::TypeKind::Int);
            }
        }
        CHECK(saw_add);
        // Every function must have line info matching its code count.
        for (const lucid::Function &fn : module.functions)
        {
            CHECK_EQ(fn.lines.size(), std::size_t(fn.code_count));
            CHECK(fn.code_count > 0);
        }
        // Source hash changes with source changes.
        lucid::Module other =
            test::compile_ok(std::string(kValidProgram) + "\n", "main", "main.luc");
        CHECK(module.source_hash != other.source_hash);
    }

    void test_extern_and_state_defaults()
    {
        const char *source = R"(extern def print(text: String) -> None
extern def read_value() -> Int

state nested: Bool = False
state greeting: String = "hi\n"

export def run() -> Int:
    print(greeting)
    return read_value() + 1
)";
        lucid::Module module = test::compile_ok(source);
        CHECK_EQ(module.imports.size(), std::size_t(2));
        CHECK_EQ(module.imports[0].name, std::string("print"));
        CHECK(module.imports[0].signature.ret == lucid::TypeKind::None);
        CHECK(module.imports[1].signature.ret == lucid::TypeKind::Int);
        CHECK_EQ(module.states[0].default_value.boolean, false);
        CHECK_EQ(module.states[1].default_value.string, std::string("hi\n"));
        CHECK(module.states[1].abi_compatible);
        CHECK(module.states[1].serializable);
    }

    void test_int_literal_to_float()
    {
        const char *source = R"(state ratio: Float = 3
state exact: Float = -16777216

export def calc() -> Float:
    return ratio + 2
)";
        lucid::Module module = test::compile_ok(source);
        CHECK(module.states[0].default_value.type == lucid::TypeKind::Float);
        CHECK_EQ(module.states[0].default_value.floating, 3.0);
        CHECK_EQ(module.states[1].default_value.floating, -16777216.0);
        CHECK_EQ(module.constants.size() >= 1, true);
    }

    void test_non_exact_int_to_float_rejected()
    {
        lucid::Diagnostic diag =
            test::compile_fail("state ratio: Float = 9007199254740993\n");
        CHECK(diag.line == 1);
    }

    void test_untyped_locals_inferred()
    {
        const char *source = R"(export def calc() -> Int:
    x = 10
    y: Int = x + 5
    y = y * 2
    return y
)";
        lucid::Module module = test::compile_ok(source);
        CHECK_EQ(module.exports.size(), std::size_t(1));
    }

    void test_parse_errors()
    {
        lucid::Diagnostic d1 = test::compile_fail("def f( -> Int:\n    return 1\n");
        CHECK(d1.line == 1);
        lucid::Diagnostic d2 = test::compile_fail("export def f() -> Int:\nreturn 1\n");
        CHECK(d2.line >= 1);
        lucid::Diagnostic d3 = test::compile_fail("x = 1\n");
        CHECK(d3.line == 1);
        lucid::Diagnostic d4 = test::compile_fail("def f() Int:\n    return 1\n");
        CHECK(d4.line == 1);
        // Statements after a return are unreachable but still parsed.
        test::compile_ok("export def f() -> Int:\n    return 1\n    y = 2\n");
    }

    void test_semantic_errors()
    {
        test::compile_fail("def f() -> Int:\n    return missing\n");
        test::compile_fail("def f(x: Int) -> Int:\n    x = True\n    return x\n");
        test::compile_fail("def f() -> Int:\n    return True\n");
        test::compile_fail("def f() -> Int:\n    return 1.5\n");
        test::compile_ok("def f() -> Float:\n    return 1 / 2\n");
        test::compile_fail("def f(a: Int, b: Int) -> Float:\n    return a + 1.0\n");
        test::compile_fail("def f() -> Int:\n    if 1:\n        return 1\n    return 2\n");
        test::compile_fail("def f() -> Int:\n    return 1 + True\n");
        test::compile_fail("def f() -> Int:\n    break\n");
        test::compile_fail("def f() -> Int:\n    continue\n");
        test::compile_fail("state x: Int = 1\nstate x: Int = 2\ndef f() -> Int:\n    return 1\n");
        test::compile_fail("def f() -> Int:\n    return 1\ndef f() -> Int:\n    return 2\n");
        test::compile_fail("def f() -> Int:\n    return 1\nstate f: Int = 2\n");
        test::compile_fail("def f() -> Int:\n    return 1\ndef f() -> Int:\n    return 2\n");
        test::compile_fail("export def f() -> None:\n    return 1\n");
        test::compile_fail("def f() -> Int:\n    return 1\n    return True\n");
        test::compile_fail("def f() -> None:\n    x = 1\n    return x\n");
    }

    void test_flow_and_conditions()
    {
        test::compile_fail("def f() -> Int:\n    pass\n");
        test::compile_fail("def f() -> Int:\n    if True:\n        return 1\n");
        test::compile_fail("def f() -> Int:\n    while True:\n        return 1\n");
        test::compile_ok("def f() -> Int:\n    while True:\n        break\n    return 0\n");
        test::compile_ok("def f() -> None:\n    if False:\n        return\n    pass\n");
        test::compile_ok("def f() -> None:\n    return None\n    x = 1\n");
    }

    void test_operator_semantics()
    {
        test::compile_ok("def f() -> Bool:\n    return \"a\" < \"b\"\n");
        test::compile_ok("def f() -> Int:\n    return 7 % 3 + 7 // 3\n");
        test::compile_ok("def f(x: Float) -> Bool:\n    return x < 1.0 or x >= 2.0\n");
        test::compile_ok("def f(x: Float) -> Float:\n    return -x\n");
        test::compile_ok("def f(x: Int) -> Int:\n    return -x\n");
        test::compile_fail("def f() -> Bool:\n    return \"a\" < 1\n");
        test::compile_ok("def f() -> String:\n    return \"tab\\tquote\\\"hex\\x41\"\n");
    }

    void test_write_and_reload()
    {
        lucid::Module module = test::compile_ok(kValidProgram);
        std::vector<std::uint8_t> bytes = lucid::write_module(module);
        CHECK(bytes.size() > 32);
        CHECK(bytes[0] == 'L' && bytes[1] == 'U' && bytes[2] == 'X' && bytes[3] == 'M');
        lucid::Module loaded = test::load_ok(bytes);
        CHECK_EQ(loaded.name, module.name);
        CHECK_EQ(loaded.states.size(), module.states.size());
        CHECK_EQ(loaded.functions.size(), module.functions.size());
        CHECK_EQ(loaded.code.size(), module.code.size());
        CHECK_EQ(loaded.exports.size(), module.exports.size());
        std::vector<std::uint8_t> rewritten = lucid::write_module(loaded);
        CHECK(rewritten == bytes);
    }

    void test_diagnostics_cache_and_lsp()
    {
        lucid::Diagnostic diagnostic =
            test::compile_fail("export Int f()\n    return missing\nend\n");
        std::string json = lucid::diagnostic_json(diagnostic);
        CHECK(json.find("\"code\":\"unknown-name\"") != std::string::npos);
        CHECK(json.find("\"line\":2") != std::string::npos);
        CHECK(json.find("\"severity\":\"error\"") != std::string::npos);

        const std::string near = "export Int f()\n    Int value = 1\n    return valu\nend\n";
        lucid::Diagnostic spelling = test::compile_fail(near);
        CHECK(spelling.code == "unknown-name");
        CHECK(!spelling.suggestions.empty());
        CHECK(spelling.suggestions[0].replacement == "value");
        CHECK(lucid::diagnostic_text("main.luc", near, spelling).find("suggestion: value") !=
              std::string::npos);

        lucid::Diagnostic mixed = test::compile_fail(
            "export Int f()\n    Float x = 1.5\n    return x\nend\n");
        CHECK(mixed.code == "int-float-mix");
        CHECK(mixed.explanation.find("Int and Float") != std::string::npos);

        lucid::Diagnostic condition = test::compile_fail(
            "export Int f()\n    Int x = 1\n    if x then\n        return x\n    end\nend\n");
        CHECK(condition.code == "condition-not-bool");

        lucid::Diagnostic optional = test::compile_fail(
            "export Int f()\n    Int? value = Some(1)\n    return value\nend\n");
        CHECK(optional.code == "unchecked-optional");
        CHECK(!optional.suggestions.empty());
        CHECK(optional.suggestions[0].replacement == "!");

        lucid::Diagnostic missing_return = test::compile_fail("export Int f()\nend\n");
        CHECK(missing_return.code == "missing-return");
        CHECK(!missing_return.suggestions.empty());
        CHECK(missing_return.suggestions[0].replacement.find("return 0") != std::string::npos);

        lucid::Diagnostic colon = test::compile_fail("state attempts Int = 0\n");
        CHECK(colon.code == "missing-colon");
        CHECK(!colon.suggestions.empty());
        CHECK(colon.suggestions[0].replacement == ":");

        lucid::Diagnostic field = test::compile_fail("class Box\n    Int value\nend\n");
        CHECK(field.code == "missing-field-default");
        CHECK(field.suggestions[0].replacement == " = 0");

        lucid::Diagnostic waited = test::compile_fail("export Int bad()\n    return wait\nend\n");
        CHECK(waited.code == "invalid-wait");

        lucid::CompileOptions formerly_options;
        formerly_options.previous_manifest =
            "{\"schema\":\"lucid.manifest/1\",\"states\":[{\"name\":\"main.tries\",\"type\":{\"kind\":\"int\"}}]}";
        lucid::CompileResult renamed = lucid::compile_source(
            "state attempts: Int = 0\n", "main", "main.luc", formerly_options);
        CHECK(!renamed.ok);
        CHECK(renamed.diagnostic.code == "missing-formerly");
        CHECK(!renamed.diagnostic.suggestions.empty());
        CHECK(renamed.diagnostic.suggestions[0].replacement.find("@formerly(\"tries\")") !=
              std::string::npos);

        lucid::CompileResult kept = lucid::compile_source(
            "@formerly(\"tries\")\nstate attempts: Int = 0\n", "main", "main.luc", formerly_options);
        CHECK(kept.ok);

        lucid::CompileResult batch = lucid::compile_source(
            "state a Int = 0\nstate b Int = 0\n", "main", "main.luc");
        CHECK(!batch.ok);
        CHECK(batch.diagnostics.size() >= 2);

        lucid::CompileResult statements = lucid::compile_source(
            "export Int f()\n    return )\n    Int x =\nend\n", "main", "main.luc");
        CHECK(!statements.ok);
        CHECK(statements.diagnostics.size() >= 2);

        lucid::CompileResult blocks = lucid::compile_source(
            "export Int g()\n    if )\n    end\n    return )\nend\n"
            "class Box\n    Int\n    Int value\nend\n",
            "main", "main.luc");
        CHECK(!blocks.ok);
        CHECK(blocks.diagnostics.size() >= 3);

        const std::filesystem::path cache =
            std::filesystem::temp_directory_path() / "lucid-cache-milestone6";
        std::filesystem::remove_all(cache);
        lucid::CompileOptions options;
        options.cache_enabled = true;
        options.cache_directory = cache.string();
        const std::string source = "export Int Id(Int x)\n    return x\nend\n";
        lucid::CompileResult first = lucid::compile_source(source, "main", "main.luc", options);
        CHECK(first.ok);
        CHECK(!first.cache_hit);
        lucid::CompileResult second = lucid::compile_source(source, "main", "main.luc", options);
        CHECK(second.ok);
        CHECK(second.cache_hit);
        CHECK_EQ(second.module.functions.size(), first.module.functions.size());
        for (const std::filesystem::directory_entry &entry :
             std::filesystem::directory_iterator(cache))
        {
            std::ofstream output(entry.path(), std::ios::binary | std::ios::trunc);
            output << "corrupt";
        }
        lucid::CompileResult third = lucid::compile_source(source, "main", "main.luc", options);
        CHECK(third.ok);
        CHECK(!third.cache_hit);
        std::filesystem::remove_all(cache);

        std::stringstream input;
        std::stringstream output;
        auto send = [&](const std::string &body) {
            input << "Content-Length: " << body.size() << "\r\n\r\n" << body;
        };
        send("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
        send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
             "\"uri\":\"file:///main.luc\",\"text\":\"export Int f()\\n    return missing\\nend\\n\"}}}");
        send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
             "\"uri\":\"file:///add.luc\",\"text\":\"export Int add(Int a, Int b)\\n    return a + b\\nend\\n\"}}}");
        send("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/hover\",\"params\":{"
             "\"textDocument\":{\"uri\":\"file:///add.luc\"},\"position\":{\"line\":0,\"character\":12}}}");
        send("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/definition\",\"params\":{"
             "\"textDocument\":{\"uri\":\"file:///add.luc\"},\"position\":{\"line\":1,\"character\":12}}}");
        send("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/completion\",\"params\":{"
             "\"textDocument\":{\"uri\":\"file:///add.luc\"},\"position\":{\"line\":1,\"character\":4}}}");
        send("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/semanticTokens/full\",\"params\":{"
             "\"textDocument\":{\"uri\":\"file:///add.luc\"}}}");
        send("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
        CHECK(lucid::run_language_server(input, output) == 0);
        const std::string messages = output.str();
        CHECK(messages.find("hoverProvider") != std::string::npos);
        CHECK(messages.find("publishDiagnostics") != std::string::npos);
        CHECK(messages.find("unknown name") != std::string::npos);
        CHECK(messages.find("Int add") != std::string::npos);
        CHECK(messages.find("\"label\":\"add\"") != std::string::npos);
        CHECK(messages.find("\"data\":[") != std::string::npos);

        std::stringstream defs_in;
        std::stringstream defs_out;
        auto send_def = [&](const std::string &body) {
            defs_in << "Content-Length: " << body.size() << "\r\n\r\n" << body;
        };
        send_def("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
        send_def("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
                 "\"uri\":\"file:///main.luc\",\"text\":\"attribute range(Int min, Int max)\\n"
                 "@range(0, 1)\\nstate attempts: Int = 0\\n"
                 "enum Mode\\n    Idle\\nend\\n"
                 "class Box\\n    Int value = 0\\n    Int get()\\n        return self.value\\n    end\\nend\\n"
                 "import util\\n"
                 "export Int f(Int count)\\n    Int total = count\\n    Mode mode = Mode.Idle\\n"
                 "    return total + util.answer\\nend\\n\"}}}");
        send_def("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
                 "\"uri\":\"file:///util.luc\",\"text\":\"export Int answer()\\n    return 1\\nend\\n\"}}}");
        send_def("{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"textDocument/definition\",\"params\":{"
                 "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":16,\"character\":11}}}");
        send_def("{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"textDocument/definition\",\"params\":{"
                 "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":14,\"character\":16}}}");
        send_def("{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"textDocument/definition\",\"params\":{"
                 "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":9,\"character\":20}}}");
        send_def("{\"jsonrpc\":\"2.0\",\"id\":13,\"method\":\"textDocument/definition\",\"params\":{"
                 "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":15,\"character\":21}}}");
        send_def("{\"jsonrpc\":\"2.0\",\"id\":14,\"method\":\"textDocument/definition\",\"params\":{"
                 "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":1,\"character\":1}}}");
        send_def("{\"jsonrpc\":\"2.0\",\"id\":15,\"method\":\"textDocument/definition\",\"params\":{"
                 "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":16,\"character\":24}}}");
        send_def("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
        CHECK(lucid::run_language_server(defs_in, defs_out) == 0);
        const std::string defs = defs_out.str();
        CHECK(defs.find("\"id\":10") != std::string::npos);
        CHECK(defs.find("\"line\":14") != std::string::npos);
        CHECK(defs.find("\"line\":13") != std::string::npos);
        CHECK(defs.find("\"line\":7") != std::string::npos);
        CHECK(defs.find("\"line\":4") != std::string::npos);
        CHECK(defs.find("\"line\":0") != std::string::npos);
        CHECK(defs.find("util.luc") != std::string::npos);

        std::filesystem::path disk_dir =
            std::filesystem::temp_directory_path() / "lucid_lsp_bundle";
        std::error_code ec;
        std::filesystem::create_directories(disk_dir, ec);
        std::filesystem::path disk_main = disk_dir / "main.luc";
        std::filesystem::path disk_util = disk_dir / "util.luc";
        {
            std::ofstream stream(disk_util, std::ios::binary | std::ios::trunc);
            stream << "export Int answer()\n    return 1\nend\n";
        }
        const std::string disk_uri = "file:///" + disk_main.generic_string();
        std::stringstream disk_in;
        std::stringstream disk_out;
        auto send_disk = [&](const std::string &body) {
            disk_in << "Content-Length: " << body.size() << "\r\n\r\n" << body;
        };
        send_disk("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
        send_disk("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
                  "\"uri\":\"" +
                  disk_uri +
                  "\",\"text\":\"import util\\nexport Int go()\\n    return util.answer()\\nend\\n\"}}}");
        send_disk("{\"jsonrpc\":\"2.0\",\"id\":20,\"method\":\"textDocument/definition\",\"params\":{"
                  "\"textDocument\":{\"uri\":\"" +
                  disk_uri + "\"},\"position\":{\"line\":2,\"character\":16}}}");
        send_disk("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
        CHECK(lucid::run_language_server(disk_in, disk_out) == 0);
        const std::string disk = disk_out.str();
        CHECK(disk.find("util.luc") != std::string::npos);
        CHECK(disk.find("\"line\":0") != std::string::npos);
        std::filesystem::remove_all(disk_dir, ec);

        std::stringstream hover_in;
        std::stringstream hover_out;
        auto send_hover = [&](const std::string &body) {
            hover_in << "Content-Length: " << body.size() << "\r\n\r\n" << body;
        };
        send_hover("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
        send_hover("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
                   "\"uri\":\"file:///main.luc\",\"text\":\"attribute range(Int min, Int max)\\n"
                   "@range(0, 1)\\nstate attempts: Int = 0\\n"
                   "export Int f(Int count)\\n    Int total = count\\n    return total\\nend\\n\"}}}");
        send_hover("{\"jsonrpc\":\"2.0\",\"id\":30,\"method\":\"textDocument/hover\",\"params\":{"
                   "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":2,\"character\":6}}}");
        send_hover("{\"jsonrpc\":\"2.0\",\"id\":31,\"method\":\"textDocument/hover\",\"params\":{"
                   "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":3,\"character\":17}}}");
        send_hover("{\"jsonrpc\":\"2.0\",\"id\":32,\"method\":\"textDocument/hover\",\"params\":{"
                   "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":4,\"character\":8}}}");
        send_hover("{\"jsonrpc\":\"2.0\",\"id\":33,\"method\":\"textDocument/hover\",\"params\":{"
                   "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":3,\"character\":11}}}");
        send_hover("{\"jsonrpc\":\"2.0\",\"id\":34,\"method\":\"textDocument/hover\",\"params\":{"
                   "\"textDocument\":{\"uri\":\"file:///main.luc\"},\"position\":{\"line\":2,\"character\":22}}}");
        send_hover("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
        CHECK(lucid::run_language_server(hover_in, hover_out) == 0);
        const std::string hovers = hover_out.str();
        CHECK(hovers.find("main.attempts: Int") != std::string::npos);
        CHECK(hovers.find("@range(0, 1)") != std::string::npos);
        CHECK(hovers.find("main.f.count: Int") != std::string::npos);
        CHECK(hovers.find("main.f.total: Int") != std::string::npos);
        CHECK(hovers.find("Int f(") != std::string::npos);
        CHECK(hovers.find("0: Int") != std::string::npos);
    }

    void test_lsp_incremental_protocol()
    {
        std::stringstream in, out;
        auto send = [&](const std::string &body) {
            in << "Content-Length: " << body.size() << "\r\n\r\n" << body;
        };
        send(R"({"jsonrpc":"2.0","id":1,"method":"initialize"})");
        send(R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/util.luc","version":1,"text":"export Int pick(String label, Int amount)\n    return amount\nend\n"}}})");
        send(R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc","version":1,"text":"from util import pick\nclass Box\n    Int field = 0\nend\nInt run(Int value)\n    return pick(\"\uD83D\uDE00\", valu)\nend\n"}}})");
        send(R"({"jsonrpc":"2.0","id":2,"method":"textDocument/codeAction","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc"},"range":{"start":{"line":5,"character":22},"end":{"line":5,"character":26}},"context":{"diagnostics":[]}}})");
        send(R"({"jsonrpc":"2.0","id":3,"method":"textDocument/signatureHelp","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc"},"position":{"line":5,"character":22}}})");
        send(R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc","version":2},"contentChanges":[{"range":{"start":{"line":5,"character":17},"end":{"line":5,"character":19}},"text":"\uD83D\uDE00\uD83D\uDE00"},{"range":{"start":{"line":5,"character":24},"end":{"line":5,"character":28}},"text":"value"}]}})");
        send(R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc","version":1},"contentChanges":[{"text":"stale update"}]}})");
        send(R"({"jsonrpc":"2.0","id":4,"method":"textDocument/semanticTokens/full","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc"}}})");
        send(R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc","version":3},"contentChanges":[{"text":"import util\nInt run()\n    return util.\nend\n"}]}})");
        send(R"({"jsonrpc":"2.0","id":5,"method":"textDocument/completion","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc"},"position":{"line":2,"character":16}}})");
        send(R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc","version":4},"contentChanges":[{"text":"Int n()\n    things = [1]\n    things."}]}})");
        send(R"({"jsonrpc":"2.0","id":6,"method":"textDocument/completion","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc"},"position":{"line":2,"character":11}}})");
        send(R"({"jsonrpc":"2.0","method":"textDocument/didClose","params":{"textDocument":{"uri":"file:///C:/lucid-lsp-fixture/main.luc"}}})");
        send(R"({"jsonrpc":"2.0","method":"exit"})");
        CHECK_EQ(lucid::run_language_server(in, out), 0);

        const std::string messages = out.str();
        auto reply = [&](int id) {
            const auto begin = messages.find("\"id\":" + std::to_string(id) + ",");
            if (begin == std::string::npos)
                return std::string{};
            return messages.substr(begin, messages.find("Content-Length:", begin) - begin);
        };
        CHECK(reply(1).find("\"textDocumentSync\":2") != std::string::npos);
        CHECK(reply(1).find("\"positionEncoding\":\"utf-16\"") != std::string::npos);
        CHECK(messages.find("\"version\":1,\"diagnostics\":[{\"range\":{\"start\":{\"line\":5,\"character\":22},\"end\":{\"line\":5,\"character\":26}}") != std::string::npos);
        CHECK(messages.find("\"version\":2,\"diagnostics\":[]") != std::string::npos);
        CHECK(reply(2).find("\"kind\":\"quickfix\"") != std::string::npos);
        CHECK(reply(2).find("\"newText\":\"value\"") != std::string::npos);
        CHECK(reply(3).find("Int pick(String label, Int amount)") != std::string::npos);
        CHECK(reply(3).find("\"activeParameter\":1") != std::string::npos);
        CHECK(reply(5).find("\"label\":\"pick\"") != std::string::npos);
        CHECK(reply(5).find("\"textEdit\"") != std::string::npos);
        CHECK(reply(6).find("\"label\":\"push\"") != std::string::npos);
        CHECK(reply(6).find("Void push(Int value)") != std::string::npos);
        CHECK(messages.find("\"uri\":\"file:///C:/lucid-lsp-fixture/main.luc\",\"diagnostics\":[]") != std::string::npos);

        const std::string tokens = reply(4);
        const auto data = tokens.find("\"data\":[");
        bool parameter = false, field = false;
        if (data != std::string::npos)
        {
            std::istringstream encoded(tokens.substr(data + 8));
            int line = 0, column = 0;
            int dl, dc, length, kind, modifiers;
            char comma;
            while (encoded >> dl >> comma >> dc >> comma >> length >> comma >> kind >> comma >> modifiers)
            {
                line += dl;
                column = dl ? dc : column + dc;
                parameter |= line == 4 && column == 12 && length == 5 && kind == 7;
                field |= line == 2 && column == 8 && length == 5 && kind == 9;
                encoded >> comma;
            }
        }
        CHECK(parameter);
        CHECK(field);
    }

    void test_lsp_symbol_requests()
    {
        const auto directory = std::filesystem::temp_directory_path() / "lucid lsp symbols";
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        {
            std::ofstream file(directory / "util.luc", std::ios::binary);
            file << "export Int pick(String label, Int amount)\n    return amount\nend\n";
        }
        std::string path = directory.generic_string();
        for (auto i = path.find(' '); i != std::string::npos; i = path.find(' ', i + 3))
            path.replace(i, 1, "%20");
        const auto base = (path.front() == '/' ? "file://" : "file:///") + path;
        const auto main = base + "/main.luc";
        const auto util = base + "/util.luc";

        std::stringstream in, out;
        auto send = [&](const std::string &body) {
            in << "Content-Length: " << body.size() << "\r\n\r\n" << body;
        };
        auto request = [&](int id, const std::string &method, const std::string &extra = {}) {
            send("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
                 ",\"method\":\"textDocument/" + method + "\",\"params\":{\"textDocument\":{\"uri\":\"" +
                 main + "\"}" + extra + "}}");
        };
        send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
             "\"uri\":\"" + main + "\",\"version\":1,\"text\":\"import util\\nclass Box\\n"
             "    Int field = 1\\n    Int read(Int offset)\\n        total = self.field + offset\\n"
             "        return util.pick(\\\"\\uD83D\\uDE00\\\", total)\\n    end\\nend\\n"
             "Int run(Int amount, Int other)\\n    return util.pick(\\\"x\\\", amount)\\nend\\n\"}}}");
        request(1, "references", R"(,"position":{"line":5,"character":22},"context":{"includeDeclaration":true})");
        request(2, "rename", R"(,"position":{"line":4,"character":10},"newName":"sum")");
        request(3, "rename", R"(,"position":{"line":8,"character":13},"newName":"other")");
        request(4, "rename", R"(,"position":{"line":5,"character":21},"newName":"choose")");
        request(5, "inlayHint", R"(,"range":{"start":{"line":0,"character":0},"end":{"line":11,"character":0}})");
        request(6, "documentSymbol");
        request(7, "definition", R"(,"position":{"line":4,"character":23})");
        request(8, "hover", R"(,"position":{"line":4,"character":10})");
        send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
             "\"uri\":\"" + util + "\",\"version\":1,\"text\":\"export String pick(String label, Int amount)\\n"
             "    return label\\nend\\n\"}}}");
        request(9, "hover", R"(,"position":{"line":3,"character":9})");
        request(10, "hover", R"(,"position":{"line":5,"character":21})");
        send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didClose\",\"params\":{\"textDocument\":{\"uri\":\"" +
             util + "\"}}}");
        request(11, "hover", R"(,"position":{"line":5,"character":21})");
        send(R"({"jsonrpc":"2.0","method":"exit"})");
        CHECK_EQ(lucid::run_language_server(in, out), 0);
        std::filesystem::remove_all(directory, ec);

        const auto messages = out.str();
        auto reply = [&](int id) {
            const auto begin = messages.find("\"id\":" + std::to_string(id) + ",");
            return begin == std::string::npos ? std::string{} :
                messages.substr(begin, messages.find("Content-Length:", begin) - begin);
        };
        CHECK(reply(1).find(util) != std::string::npos);
        CHECK(reply(1).find("\"line\":5,\"character\":20") != std::string::npos);
        CHECK(reply(1).find("\"line\":9,\"character\":16") != std::string::npos);
        CHECK(reply(2).find("\"line\":4,\"character\":8") != std::string::npos);
        CHECK(reply(2).find("\"line\":5,\"character\":31") != std::string::npos);
        CHECK(reply(2).find("\"newText\":\"sum\"") != std::string::npos);
        CHECK(reply(3).find("\"result\":null") != std::string::npos);
        CHECK(reply(4).find("\"result\":null") != std::string::npos);
        CHECK(reply(5).find("\"label\":\": Int\",\"kind\":1") != std::string::npos);
        CHECK(reply(5).find("\"label\":\"label:\",\"kind\":2") != std::string::npos);
        const auto amount_hint = reply(5).find("\"label\":\"amount:\"");
        CHECK(amount_hint != std::string::npos);
        CHECK(reply(5).find("\"label\":\"amount:\"", amount_hint + 1) == std::string::npos);
        CHECK(reply(6).find("\"name\":\"Box\",\"kind\":5") != std::string::npos);
        CHECK(reply(6).find("\"name\":\"field\",\"kind\":8") != std::string::npos);
        CHECK(reply(6).find("\"name\":\"read\",\"kind\":6") != std::string::npos);
        CHECK(reply(7).find("\"line\":2,\"character\":8") != std::string::npos);
        CHECK(reply(8).find("main.Box.read.total: Int") != std::string::npos);
        CHECK(reply(9).find("Int read(Int offset)") != std::string::npos);
        CHECK(reply(9).find("self") == std::string::npos);
        CHECK(reply(10).find("String pick(String label, Int amount)") != std::string::npos);
        CHECK(reply(11).find("Int pick(String label, Int amount)") != std::string::npos);

        // Highlights use the same binding as references, but never include the other file.
        in.clear();
        in.str("");
        out.str("");
        send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
             "\"uri\":\"" + main + "\",\"text\":\"Int run(Int value)\\n    return value\\nend\\n"
             "Int other(Int value)\\n    return value\\nend\\nexport Int api()\\n    return 0\\nend\\n\"}}}");
        request(12, "prepareRename", R"(,"position":{"line":1,"character":12})");
        request(13, "documentHighlight", R"(,"position":{"line":1,"character":12})");
        request(14, "prepareRename", R"(,"position":{"line":6,"character":12})");
        CHECK_EQ(lucid::run_language_server(in, out), 0);
        const auto bindings = out.str();
        CHECK(bindings.find(R"("id":12,"result":{"range":{"start":{"line":1,"character":11},"end":{"line":1,"character":16}},"placeholder":"value"})") != std::string::npos);
        const auto highlights = bindings.substr(bindings.find("\"id\":13,"));
        CHECK(highlights.find(R"("line":0,"character":12)") != std::string::npos);
        CHECK(highlights.find(R"("line":1,"character":11)") != std::string::npos);
        CHECK(highlights.find(R"("line":3)") == std::string::npos);
        CHECK(highlights.find(R"("line":4)") == std::string::npos);
        CHECK(bindings.find(R"("id":14,"result":null)") != std::string::npos);
    }

    void test_lsp_workspace_requests()
    {
        namespace fs = std::filesystem;
        const auto directory = fs::temp_directory_path() / "lucid-lsp-workspace-requests";
        fs::remove_all(directory);
        fs::create_directories(directory / "nested");
        fs::create_directories(directory / ".git");
        auto write = [](const fs::path &path, const char *text) {
            std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
        };
        const auto library = directory / "library.luc";
        write(library, "export Int answer(Int guess)\n    return guess\nend\nInt answerPrivate()\n    return 0\nend\n");
        write(directory / "library_extra.luc", "export Int answer()\n    return 0\nend\n"
              "export Int anchor()\n    return 0\nend\nexport struct VisibleType\n    Int value\nend\n");
        write(directory / "cycle.luc", "import cycle_bridge\nexport Int answerCycle()\n    return 0\nend\n");
        write(directory / "cycle_bridge.luc", "import main\n");
        write(directory / "nested" / "types.luc", "struct DistantThing\n    Int value\nend\n");
        write(directory / ".git" / "ignored.luc", "struct IgnoredThing\n    Int value\nend\n");
        const auto before = fs::last_write_time(library);
        auto path = directory.generic_string();
        for (auto i = path.find(' '); i != std::string::npos; i = path.find(' ', i + 3))
            path.replace(i, 1, "%20");
        const auto root = (path.front() == '/' ? "file://" : "file:///") + path;
        const auto main = root + "/main.luc";
        const auto lib = root + "/library.luc";
        std::stringstream in;
        struct Output : std::stringbuf
        {
            std::function<void(const std::string &)> flushed;
            int sync() override
            {
                if (flushed) flushed(str());
                return 0;
            }
        } buffer;
        std::ostream out(&buffer);
        bool replaced = false, removed = false;
        buffer.flushed = [&](const std::string &messages) {
            if (!replaced && messages.find("\"id\":6,") != std::string::npos)
            {
                replaced = true;
                write(library, "export Int across(Int guess)\n    return guess\nend\nInt answerPrivate()\n    return 0\nend\n");
                fs::last_write_time(library, before);
                write(directory / "nested" / "new.luc", "struct NewThing\n    Int value\nend\n");
            }
            if (!removed && messages.find("\"id\":8,") != std::string::npos)
            {
                removed = true;
                fs::remove(library);
            }
        };
        auto send = [&](const std::string &body) {
            in << "Content-Length: " << body.size() << "\r\n\r\n" << body;
        };
        auto search = [&](int id, const std::string &query) {
            send("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
                 ",\"method\":\"workspace/symbol\",\"params\":{\"query\":\"" + query + "\"}}");
        };
        auto open = [&](const std::string &uri, const std::string &text) {
            send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
                 "\"uri\":\"" + uri + "\",\"version\":1,\"text\":\"" + text + "\"}}}");
        };
        auto change = [&](int version, const std::string &text) {
            send("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"" +
                 main + "\",\"version\":" + std::to_string(version) +
                 "},\"contentChanges\":[{\"text\":\"" + text + "\"}]}}");
        };
        auto complete = [&](int id, int line, int character) {
            send("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
                 ",\"method\":\"textDocument/completion\",\"params\":{\"textDocument\":{\"uri\":\"" +
                 main + "\"},\"position\":{\"line\":" + std::to_string(line) +
                 ",\"character\":" + std::to_string(character) + "}}}");
        };
        auto watch = [&](const std::string &uri, int type) {
            send("{\"jsonrpc\":\"2.0\",\"method\":\"workspace/didChangeWatchedFiles\",\"params\":{\"changes\":["
                 "{\"uri\":\"" + uri + "\",\"type\":" + std::to_string(type) + "}]}}");
        };
        send("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"rootUri\":\"file:///unused\","
             "\"workspaceFolders\":[{\"uri\":\"" + root + "\",\"name\":\"fixture\"}],"
             "\"capabilities\":{\"workspace\":{\"didChangeWatchedFiles\":{\"dynamicRegistration\":true}}}}}");
        send(R"({"jsonrpc":"2.0","method":"initialized"})");
        send(R"({"jsonrpc":"2.0","id":"lucid-watch-files","result":null})");
        search(2, "THING");
        open(main, "Int run()\\n    return answ\\nend\\n");
        complete(3, 1, 15);
        change(2, "from library import answer\\nInt run()\\n    return answer(1)\\nend\\n");
        complete(4, 2, 15);
        search(6, "answer");
        watch(lib, 2);
        watch(root + "/nested/new.luc", 1);
        search(7, "newthing");
        search(8, "across");
        open(lib, "export Int overlay()\\n    return 42\\nend\\n");
        watch(lib, 3);
        search(9, "overlay");
        search(10, "across");
        change(3, "from library_extra import anchor\\r\\nInt run()\\r\\n    return answ\\r\\nend\\r\\n");
        complete(11, 2, 15);
        change(4, "Int run(Int answer)\\n    return answ\\nend\\n");
        complete(12, 1, 15);
        change(5, "Vis value\\r\\n");
        complete(13, 0, 3);
        CHECK_EQ(lucid::run_language_server(in, out), 0);
        const auto messages = buffer.str();
        auto reply = [&](int id) {
            const auto begin = messages.find("\"id\":" + std::to_string(id) + ",");
            return begin == std::string::npos ? std::string{} :
                messages.substr(begin, messages.find("Content-Length:", begin) - begin);
        };
        CHECK(reply(1).find(R"("workspaceSymbolProvider":true)") != std::string::npos);
        CHECK(reply(1).find(R"("documentHighlightProvider":true)") != std::string::npos);
        CHECK(reply(1).find(R"("renameProvider":{"prepareProvider":true})") != std::string::npos);
        CHECK(messages.find(R"("method":"client/registerCapability")") != std::string::npos);
        CHECK(messages.find(R"("globPattern":"**/*.luc")") != std::string::npos);
        CHECK(reply(2).find("DistantThing") != std::string::npos);
        CHECK(reply(2).find("IgnoredThing") == std::string::npos);
        CHECK(reply(3).find(R"("label":"answer")") != std::string::npos);
        CHECK(reply(3).find("Int answer(Int guess)") != std::string::npos);
        CHECK(reply(3).find("answerPrivate") == std::string::npos);
        CHECK(reply(3).find("answerCycle") == std::string::npos);
        const auto first_answer = reply(3).find(R"("label":"answer")");
        CHECK(reply(3).find(R"("label":"answer")", first_answer + 1) == std::string::npos);
        CHECK(reply(3).find(R"("additionalTextEdits":[{"range":{"start":{"line":0,"character":0},"end":{"line":0,"character":0}},"newText":"from library import answer\n"})") != std::string::npos);
        CHECK(reply(3).find(R"("textEdit":{"range":{"start":{"line":1,"character":11},"end":{"line":1,"character":15}},"newText":"answer"})") != std::string::npos);
        CHECK(reply(4).find(R"("label":"answer")") != std::string::npos);
        CHECK(reply(4).find("additionalTextEdits") == std::string::npos);
        const auto watched = messages.substr(messages.find("\"id\":6,"), messages.find("\"id\":7,") - messages.find("\"id\":6,"));
        CHECK(watched.find("\"version\":2") != std::string::npos);
        CHECK(watched.find("not exported") != std::string::npos);
        CHECK(reply(7).find("NewThing") != std::string::npos);
        CHECK(reply(8).find("across") != std::string::npos);
        CHECK(reply(9).find("overlay") != std::string::npos);
        CHECK(reply(10).find(R"("result":[])") != std::string::npos);
        CHECK(reply(11).find(R"("additionalTextEdits":[{"range":{"start":{"line":0,"character":32},"end":{"line":0,"character":32}},"newText":", answer"})") != std::string::npos);
        CHECK(reply(12).find(R"("label":"answer")") != std::string::npos);
        CHECK(reply(12).find("additionalTextEdits") == std::string::npos);
        CHECK(reply(13).find(R"("additionalTextEdits":[{"range":{"start":{"line":1,"character":0},"end":{"line":1,"character":0}},"newText":"from library_extra import VisibleType\r\n"})") != std::string::npos);

        // A client that did not opt into registration can still send events.
        in.clear();
        in.str("");
        buffer.str("");
        buffer.flushed = {};
        send("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"rootUri\":\"" + root + "\"}}");
        send(R"({"jsonrpc":"2.0","method":"initialized"})");
        search(2, "Distant");
        buffer.flushed = [&](const std::string &current) {
            if (current.find("\"id\":2,") != std::string::npos)
                fs::remove(directory / "nested" / "types.luc");
        };
        watch(root + "/nested/types.luc", 3);
        search(3, "Distant");
        CHECK_EQ(lucid::run_language_server(in, out), 0);
        fs::remove_all(directory);
        CHECK(buffer.str().find("client/registerCapability") == std::string::npos);
        CHECK(buffer.str().find("DistantThing") != std::string::npos);
        CHECK(buffer.str().find(R"("id":3,"result":[])") != std::string::npos);
    }
    std::int64_t run_int(const lucid::Module &source, const std::string &name,
                         std::vector<lucid::Value> args = {})
    {
        const auto module = test::load_ok(lucid::write_module(source));
        std::vector<lucid::Value> states;
        lucid::VmContext context;
        context.module = &module;
        context.state = &states;
        context.max_stack_depth = 32;
        context.memory_limit = 1024 * 1024;
        lucid::VmExecution execution;
        lucid::VmError error;
        CHECK_EQ(lucid::vm_start(context, test::find_function(module, name), args, execution, error),
                 LUCID_OK);
        CHECK_EQ(lucid::vm_run(context, execution, 10000, error), LUCID_OK);
        CHECK_EQ(execution.result.type, lucid::kTypeInt);
        return execution.result.integer;
    }

    void test_import_aliases()
    {
        lucid::CompileOptions options;
        options.bundled_sources["math"] =
            "export Int doubleIt(Int x)\n    return x * 2\nend\n";
        const auto result = lucid::compile_source(
            "import math as m\nfrom math import doubleIt as twice\n"
            "export Int run()\n    return m.doubleIt(twice(3))\nend\n",
            "app", "app.luc", options);
        if (!result.ok) std::fprintf(stderr, "%s\n", result.diagnostic.message.c_str());
        CHECK(result.ok);
        CHECK_EQ(run_int(result.module, "run"), 12);
        const auto hidden = lucid::compile_source(
            "import math as m\nInt run()\n    return math.doubleIt(1)\nend\n",
            "app", "app.luc", options);
        CHECK(!hidden.ok);
        const auto duplicate = lucid::compile_source(
            "import math as m\nfrom math import doubleIt as m\n",
            "app", "app.luc", options);
        CHECK(!duplicate.ok);
        CHECK(duplicate.diagnostic.message.find("already used") != std::string::npos);
        const auto declaration = lucid::compile_source(
            "import math as m\nInt m = 1\n", "app", "app.luc", options);
        CHECK(!declaration.ok);
    }

    void test_lsp_import_aliases()
    {
        std::stringstream input, output;
        auto send = [&](const std::string &body) {
            input << "Content-Length: " << body.size() << "\r\n\r\n" << body;
        };
        send(R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///C:/lucid-alias-fixture/library.luc","text":"export Int Answer()\n    return 42\nend\n"}}})");
        send(R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///C:/lucid-alias-fixture/app.luc","text":"import library as lib\nfrom library import Answer as answer\nInt run()\n    return lib.Answer() + answer()\nend\n"}}})");
        send(R"({"jsonrpc":"2.0","id":1,"method":"textDocument/definition","params":{"textDocument":{"uri":"file:///C:/lucid-alias-fixture/app.luc"},"position":{"line":3,"character":16}}})");
        send(R"({"jsonrpc":"2.0","id":2,"method":"textDocument/definition","params":{"textDocument":{"uri":"file:///C:/lucid-alias-fixture/app.luc"},"position":{"line":3,"character":27}}})");
        send(R"({"jsonrpc":"2.0","id":3,"method":"textDocument/rename","params":{"textDocument":{"uri":"file:///C:/lucid-alias-fixture/app.luc"},"position":{"line":3,"character":27},"newName":"respond"}})");
        send(R"({"jsonrpc":"2.0","method":"exit"})");
        CHECK_EQ(lucid::run_language_server(input, output), 0);
        const auto text = output.str();
        const auto def = text.find(R"("id":1,"result":{)");
        CHECK(def != std::string::npos);
        CHECK(text.find("library.luc", def) < text.find(R"("id":2)", def));
        const auto alias = text.find(R"("id":2,"result":{)");
        CHECK(alias != std::string::npos);
        CHECK(text.find(R"("line":1,"character":30)", alias) < text.find(R"("id":3)", alias));
        const auto rename = text.find(R"("id":3,"result":{"changes":{)");
        CHECK(rename != std::string::npos);
        CHECK(text.find(R"("newText":"respond")", rename) != std::string::npos);
        CHECK(text.find("library.luc", rename) == std::string::npos);
    }

    void test_compiler_lints()
    {
        lucid::CompileOptions options;
        options.bundled_sources["math"] =
            "export Int doubleIt(Int x)\n    return x * 2\nend\n";
        const auto result = lucid::compile_source(
            "import math as m\nfrom math import doubleIt as twice\n"
            "Int run(Int m)\n    Int unused = 1\n    Int _ignored = 0\n"
            "    return twice(m)\n    unused = 2\nend\n",
            "app", "app.luc", options);
        CHECK(result.ok);
        auto count = [&](const std::string &code) {
            std::size_t n = 0;
            for (const auto &warning : result.warnings)
                if (warning.code == code && warning.severity == "warning") ++n;
            return n;
        };
        CHECK_EQ(count("unused-import"), std::size_t{1});
        CHECK_EQ(count("unused-local"), std::size_t{1});
        CHECK_EQ(count("shadowing"), std::size_t{1});
        CHECK_EQ(count("unreachable-code"), std::size_t{1});
    }

    void test_enum_match()
    {
        const std::string prefix = "enum Mode\n    Idle\n    Busy\nend\n"
                                   "export Int run(Bool busy)\n    Mode mode = Mode.Idle\n"
                                   "    if busy\n        mode = Mode.Busy\n    end\n    match mode:\n";
        const std::string idle = "    case Mode.Idle:\n        return 1\n";
        const std::string busy = "    case Mode.Busy:\n        return 2\n";
        const std::string end = "    end\nend\n";
        const auto result = lucid::compile_source(prefix + idle + busy + end, "app", "app.luc");
        if (!result.ok) std::fprintf(stderr, "%u:%u: %s\n", result.diagnostic.line,
                                     result.diagnostic.column, result.diagnostic.message.c_str());
        CHECK(result.ok);
        CHECK_EQ(run_int(result.module, "run", {lucid::Value::boolean_value(false)}), 1);
        CHECK_EQ(run_int(result.module, "run", {lucid::Value::boolean_value(true)}), 2);
        const auto missing = lucid::compile_source(prefix + idle + end, "app", "app.luc");
        CHECK(!missing.ok);
        CHECK_EQ(missing.diagnostic.code, std::string("non-exhaustive-match"));
        CHECK(missing.diagnostic.message.find("Busy") != std::string::npos);
        const auto duplicate = lucid::compile_source(prefix + idle + idle + busy + end,
                                                     "app", "app.luc");
        CHECK(!duplicate.ok);
        CHECK_EQ(duplicate.diagnostic.code, std::string("duplicate-pattern"));
        CHECK(lucid::compile_source(prefix + idle + "    case _:\n        return 3\n" + end,
                                    "app", "app.luc").ok);
    }

    void test_enum_payload()
    {
        const char *source = "enum Reading\n    Missing\n    Value(Int)\nend\n"
                             "export Int run(Bool missing)\n"
                             "    Reading reading = Reading.Value(42)\n"
                             "    if missing\n        reading = Reading.Missing\n    end\n"
                             "    match reading:\n"
                             "    case Reading.Missing:\n        return -1\n"
                             "    case Reading.Value(value):\n        return value\n"
                             "    end\nend\n";
        const auto result = lucid::compile_source(source, "app", "app.luc");
        if (!result.ok) std::fprintf(stderr, "%u:%u: %s\n", result.diagnostic.line,
                                     result.diagnostic.column, result.diagnostic.message.c_str());
        CHECK(result.ok);
        const auto bytes = lucid::write_module(result.module);
        CHECK(lucid::load_module(bytes.data(), bytes.size()).status == lucid::LoadStatus::Ok);
        CHECK_EQ(run_int(result.module, "run", {lucid::Value::boolean_value(false)}), 42);
        CHECK_EQ(run_int(result.module, "run", {lucid::Value::boolean_value(true)}), -1);
        auto invalid = result.module;
        bool changed = false;
        for (auto &ins : invalid.code)
            if (ins.op == lucid::Op::UnpackVariant)
            {
                ins.a = 0; // the other member has no payload
                changed = true;
            }
        CHECK(changed);
        const auto invalid_bytes = lucid::write_module(invalid);
        CHECK(lucid::load_module(invalid_bytes.data(), invalid_bytes.size()).status != lucid::LoadStatus::Ok);
        auto wrong = lucid::compile_source(
            "enum Reading\n    Value(Int)\nend\n"
            "Int run()\n    Reading reading = Reading.Value(\"bad\")\n    return 0\nend\n",
            "app", "app.luc");
        CHECK(!wrong.ok);
        const auto composite = test::compile_ok(
            "enum Reading\n    Missing\n    Value(Measurement)\nend\n"
            "struct Measurement\n    Int number\nend\n"
            "export Int Run()\n    match Reading.Value(Measurement(7)):\n"
            "        case Reading.Value(measurement):\n            return measurement.number\n"
            "        case _:\n            return 0\n    end\nend\n");
        CHECK_EQ(run_int(composite, "Run"), 7);
    }

    void test_incremental_compilation()
    {
        lucid::IncrementalCompiler compiler;
        lucid::CompileOptions options;
        options.bundled_sources["leaf"] = "export Int Answer()\n    return 40\nend\n";
        options.bundled_sources["middle"] =
            "from leaf import Answer\nexport Int Value()\n    return Answer()\nend\n";
        const std::string root = "import middle\nexport Int Run()\n    return middle.Value()\nend\n";
        auto first = compiler.compile(root, "app", "app.luc", options);
        CHECK(first.ok);
        CHECK_EQ(first.reused_modules, std::size_t{0});
        auto second = compiler.compile(root + "\n", "app", "app.luc", options);
        CHECK(second.ok);
        CHECK_EQ(second.reused_modules, std::size_t{2});
        CHECK_EQ(lucid::write_module(second.module),
                 lucid::write_module(lucid::compile_source(root + "\n", "app", "app.luc", options).module));
        options.bundled_sources["leaf"] = "export String Answer()\n    return \"bad\"\nend\n";
        auto stale = compiler.compile(root + "\n", "app", "app.luc", options);
        CHECK(!stale.ok);
        CHECK_EQ(stale.reused_modules, std::size_t{0});
        options.bundled_sources["leaf"] = "export Int Answer()\n    return 42\nend\n";
        const auto recovered = compiler.compile(root, "app", "app.luc", options);
        CHECK(recovered.ok);
        CHECK_EQ(run_int(recovered.module, "Run"), 42);
        options.strip_locals = true;
        auto stripped = compiler.compile(root, "app", "app.luc", options);
        CHECK(stripped.ok);
        CHECK_EQ(stripped.reused_modules, std::size_t{0});
        options.include_debug_lines = false;
        auto no_lines = compiler.compile(root, "app", "app.luc", options);
        CHECK(no_lines.ok);
        CHECK_EQ(no_lines.reused_modules, std::size_t{0});
        for (const auto &fn : no_lines.module.functions) CHECK(fn.lines.empty());
        CHECK_EQ(run_int(no_lines.module, "Run"), 42);
    }

    void test_incremental_artifact_cache()
    {
        const auto temp = std::filesystem::temp_directory_path() / "lucid-roadmap-artifact-cache";
        std::filesystem::remove_all(temp);
        std::filesystem::create_directories(temp);
        auto write = [&](const char *name, const char *text) {
            std::ofstream file(temp / name, std::ios::binary);
            file << text;
            CHECK(static_cast<bool>(file));
        };
        write("leaf.luc", "export Int Answer()\n    return 40\nend\n");
        write("middle.luc", "from leaf import Answer\nexport Int Value()\n    return Answer()\nend\n");
        lucid::CompileOptions options;
        options.cache_enabled = true;
        options.base_directory = temp.string();
        options.cache_directory = (temp / "cache").string();
        auto build = [&] {
            return lucid::compile_source("import middle\nexport Int Run()\n    return middle.Value()\nend\n",
                                         "app", (temp / "app.luc").string(), options);
        };
        const auto first = build();
        CHECK(first.ok && !first.cache_hit);
        CHECK_EQ(run_int(first.module, "Run"), 40);
        write("unused.luc", "Int value = 33\n");
        CHECK(build().cache_hit);
        write("leaf.luc", "export Int Answer()\n    return 42\nend\n");
        const auto changed = build();
        CHECK(changed.ok && !changed.cache_hit);
        CHECK_EQ(run_int(changed.module, "Run"), 42);
        std::filesystem::remove(temp / "leaf.luc");
        CHECK(!build().ok);
        std::filesystem::remove_all(temp);
    }

    void test_user_generics()
    {
        const char *source = "struct Box<T>\n    T value\nend\n"
                             "T identity<T>(T value)\n    return value\nend\n"
                             "T unbox<T>(Box<T> box)\n    return box.value\nend\n"
                             "export Int Run()\n"
                             "    () -> Int offset = lambda: 1\n"
                             "    Box<Int> first = Box::<Int>(identity(42))\n"
                             "    Box<Bool> second = Box::<Bool>(identity(True))\n"
                             "    if second.value\n        return unbox::<Int>(first) + offset() - 1\n    end\n"
                             "    return 0\nend\n";
        const auto result = lucid::compile_source(source, "app", "app.luc");
        if (!result.ok) std::fprintf(stderr, "%u:%u: %s\n", result.diagnostic.line,
                                     result.diagnostic.column, result.diagnostic.message.c_str());
        CHECK(result.ok);
        const auto bytes = lucid::write_module(result.module);
        CHECK(lucid::load_module(bytes.data(), bytes.size()).status == lucid::LoadStatus::Ok);
        CHECK_EQ(run_int(result.module, "Run"), 42);
        CHECK(!lucid::compile_source("export T identity<T>(T value)\n    return value\nend\n",
                                     "app", "app.luc").ok);
        CHECK(!lucid::compile_source("struct Box<T>\n    T value\nend\n"
                                     "Int bad()\n    Box<String> box = Box::<String>(\"bad\")\n"
                                     "    return 0\nend\n", "app", "app.luc").ok);
        CHECK(!lucid::compile_source("struct Box<T>\n    T value\nend\n"
                                     "export Box<Int> Make()\n    return Box::<Int>(2)\nend\n",
                                     "app", "app.luc").ok);
    }
} // namespace

int main()
{
    test_import_aliases();
    test_lsp_import_aliases();
    test_compiler_lints();
    test_enum_match();
    test_enum_payload();
    test_incremental_compilation();
    test_incremental_artifact_cache();
    test_user_generics();
    test_valid_program();
    test_extern_and_state_defaults();
    test_int_literal_to_float();
    test_non_exact_int_to_float_rejected();
    test_untyped_locals_inferred();
    test_parse_errors();
    test_semantic_errors();
    test_flow_and_conditions();
    test_operator_semantics();
    test_write_and_reload();
    test_diagnostics_cache_and_lsp();
    test_lsp_incremental_protocol();
    test_lsp_symbol_requests();
    test_lsp_workspace_requests();
    std::printf("compiler_tests passed\n");
    return 0;
}
