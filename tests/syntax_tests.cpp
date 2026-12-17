#include "test_common.hpp"

#include "lexer.hpp"
#include "parser.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    const char *kCanonicalSource = R"(Int counter = 0
String label = "ready"
Float ratio = 1.5
Bool flag = True

Int bump()
    counter = counter + 1
    return counter
end

export Int Add(Int a, Int b)
    return a + b
end

export String Greet(String name)
    return "hello " + name
end

export Int StateDemo()
    bump()
    bump()
    return counter
end

export Float Points()
    return 3.0 + 1.5 * 2.0
end

export Int FloorDemo()
    return -7 // 2
end

export Void Nothing()
    pass
end

export Int Choose(Int x)
    if x < 0 then
        return -1
    elif x == 0 then
        return 0
    else
        return 1
    end
end

export Int SumTo(Int n)
    Int total = 0
    Int i = 0
    while i < n do
        i = i + 1
        if i == 3 then
            continue
        end
        if i > 6 then
            break
        end
        total = total + i
    end
    return total
end
)";

    struct Env
    {
        lucid_runtime *rt = nullptr;
        lucid_module mod{0};
        lucid_instance inst{0};
        lucid_error error{};

        Env() { std::memset(&error, 0, sizeof(error)); }
        Env(const Env &) = delete;
        Env &operator=(const Env &) = delete;
        ~Env() { close(); }

        void close()
        {
            if (rt)
            {
                if (inst.token != 0)
                {
                    lucid_instance_destroy(rt, inst, nullptr);
                    inst.token = 0;
                }
                if (mod.token != 0)
                {
                    lucid_module_release(rt, mod, nullptr);
                    mod.token = 0;
                }
                lucid_runtime_destroy(rt);
                rt = nullptr;
            }
        }

        void open(const std::string &source, const lucid::CompileOptions &options = {})
        {
            close();
            lucid::CompileResult compiled = lucid::compile_source(source, "main", "main.luc", options);
            if (!compiled.ok)
            {
                std::fprintf(stderr, "compile failed at %u:%u: %s\n",
                             compiled.diagnostic.line, compiled.diagnostic.column,
                             compiled.diagnostic.message.c_str());
                std::exit(1);
            }
            std::vector<std::uint8_t> bytes = lucid::write_module(compiled.module);
            CHECK(lucid_runtime_create(&rt, &error) == LUCID_OK);
            CHECK(lucid_module_load(rt, bytes.data(), bytes.size(), &mod, &error) == LUCID_OK);
            CHECK(lucid_instance_create(rt, mod, nullptr, nullptr, 0, &inst, &error) == LUCID_OK);
        }
    };

    lucid_value call_ok(lucid_runtime *rt, lucid_instance inst, const std::string &name,
                        std::vector<lucid_value> args = {})
    {
        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        lucid_status status =
            lucid_call(rt, inst, lucid_str{name.data(), name.size()},
                       args.empty() ? nullptr : args.data(), static_cast<uint32_t>(args.size()),
                       LUCID_DEFAULT_FUEL, &outcome, &task, &result, &error);
        if (status != LUCID_OK)
        {
            std::fprintf(stderr, "call '%s' failed: status=%d message=%s\n", name.c_str(),
                         static_cast<int>(status), error.message);
            std::abort();
        }
        CHECK(outcome == LUCID_RUN_DONE);
        return result;
    }

    void test_canonical_syntax_compiles_and_runs()
    {
        Env env;
        env.open(kCanonicalSource);
        lucid_value add = call_ok(env.rt, env.inst, "Add", {lucid_value_int(20), lucid_value_int(22)});
        CHECK(add.kind == LUCID_VALUE_INT);
        CHECK_EQ(add.as.integer, 42);

        lucid_value greet = call_ok(env.rt, env.inst, "Greet",
                                    {lucid_value_string(lucid_str{"world", 5})});
        CHECK(greet.kind == LUCID_VALUE_STRING);
        CHECK_EQ(std::string(greet.as.string.data, greet.as.string.length), "hello world");

        lucid_value state_demo = call_ok(env.rt, env.inst, "StateDemo");
        CHECK(state_demo.kind == LUCID_VALUE_INT);
        CHECK_EQ(state_demo.as.integer, 2);

        lucid_value points = call_ok(env.rt, env.inst, "Points");
        CHECK(points.kind == LUCID_VALUE_FLOAT);
        CHECK(points.as.floating == 6.0);

        lucid_value floor_demo = call_ok(env.rt, env.inst, "FloorDemo");
        CHECK(floor_demo.kind == LUCID_VALUE_INT);
        CHECK_EQ(floor_demo.as.integer, -4);

        lucid_value none = call_ok(env.rt, env.inst, "Nothing");
        CHECK(none.kind == LUCID_VALUE_NONE);

        lucid_value choose = call_ok(env.rt, env.inst, "Choose", {lucid_value_int(-5)});
        CHECK_EQ(choose.as.integer, -1);

        lucid_value sum = call_ok(env.rt, env.inst, "SumTo", {lucid_value_int(10)});
        CHECK_EQ(sum.as.integer, 1 + 2 + 4 + 5 + 6);
    }

    void test_indentation_is_cosmetic()
    {
        const char *source = "Int counter = 0\n"
                             "\n"
                             "export Int Bump()\n"
                             "counter = counter + 1\n"
                             "  return counter\n"
                             "end\n";
        Env env;
        env.open(source);
        lucid_value value = call_ok(env.rt, env.inst, "Bump");
        CHECK_EQ(value.as.integer, 1);

        const char *tabbed = "Int counter = 0\n"
                             "export Int Bump()\n"
                             "\t\tcounter = counter + 1\n"
                             "\treturn counter\n"
                             "end\n";
        Env env2;
        env2.open(tabbed);
        CHECK_EQ(call_ok(env2.rt, env2.inst, "Bump").as.integer, 1);
    }

    void test_naming_warnings()
    {
        const char *source = "const Int max_value = 10\n"
                             "export Int add(Int a, Int b)\n"
                             "    return a + b\n"
                             "end\n"
                             "Int Helper(Int x)\n"
                             "    return x\n"
                             "end\n";
        lucid::CompileResult result = lucid::compile_source(source, "main", "main.luc");
        CHECK(result.ok);
        CHECK(result.warnings.size() >= 3);

        lucid::CompileOptions quiet;
        quiet.naming_warnings = false;
        lucid::CompileResult quiet_result =
            lucid::compile_source(source, "main", "main.luc", quiet);
        CHECK(quiet_result.ok);
        CHECK(quiet_result.warnings.empty());

        const char *preferred = "const Int MAX_VALUE = 10\n"
                                "export Int AddValues(Int a, Int b)\n"
                                "    return a + b\n"
                                "end\n"
                                "Int helperFn(Int x)\n"
                                "    return x\n"
                                "end\n";
        lucid::CompileResult clean = lucid::compile_source(preferred, "main", "main.luc");
        CHECK(clean.ok);
        CHECK(clean.warnings.empty());

        lucid::Diagnostic constant =
            test::compile_fail("const Int LIMIT = 1\n"
                               "export Int F()\n"
                               "    LIMIT = 2\n"
                               "    return LIMIT\n"
                               "end\n");
        CHECK(constant.message.find("constant") != std::string::npos);
    }

    bool parse_source_ok(const std::string &source)
    {
        lucid::LexResult lexed = lucid::lex(source);
        if (!lexed.ok)
        {
            std::fprintf(stderr, "lex failed: %s\n", lexed.message.c_str());
            return false;
        }
        lucid::ParseResult parsed = lucid::parse(lexed.tokens);
        if (!parsed.ok)
        {
            std::fprintf(stderr, "parse failed: %s\n", parsed.message.c_str());
            return false;
        }
        return true;
    }

    void test_future_syntax_parses()
    {
        CHECK(parse_source_ok(R"(struct Vec3
    Float x
    Float y
    Float z
end

enum Mode
    Idle
    Running
    Paused
end

Int? maybe(Int x)
    return x
end

Result<Int, String> work(Int x)
    Int value = maybe(x) ?? 0
    if value is not None then
        return Ok(value)
    end
    return Err("bad")
end

Void loops(Int[] numbers)
    for x in numbers do
        print(x * x)
    end
    for i, n in enumerate(numbers) do
        print(i, n)
    end
    print(#numbers)
    print(numbers.len())
    (1, "two")
end
)"));
        CHECK(!parse_source_ok("Int bad(Int x)\n    return x\n"));
    }

    void test_unsupported_features_report_clear_diagnostics()
    {
        lucid::Diagnostic array = test::compile_fail(
            "export Int F()\n    Int[] xs = [1, 2]\n    return 0\nend\n");
        CHECK(array.message.find("2b") != std::string::npos);

        lucid::Diagnostic loop = test::compile_fail(
            "export Int F()\n    for x in xs do\n        pass\n    end\n    return 0\nend\n");
        CHECK(loop.message.find("2b") != std::string::npos);

        lucid::Diagnostic strukt = test::compile_fail("struct Vec2\n    Float x\n    Float y\nend\n");
        CHECK(strukt.message.find("2a") != std::string::npos);
    }
} // namespace

int main()
{
    test_canonical_syntax_compiles_and_runs();
    test_indentation_is_cosmetic();
    test_naming_warnings();
    test_future_syntax_parses();
    test_unsupported_features_report_clear_diagnostics();
    std::printf("syntax_tests passed\n");
    return 0;
}
