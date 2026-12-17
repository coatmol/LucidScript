#include "test_common.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace
{
    const char *kArithmeticSource = R"(state count: Int = 10
state name: String = "lucid"
state scale: Float = 2.5

export def add(a: Int, b: Int) -> Int:
    return a + b

export def sub(a: Int, b: Int) -> Int:
    return a - b

export def mul(a: Int, b: Int) -> Int:
    return a * b

export def floor_div(a: Int, b: Int) -> Int:
    return a // b

export def floor_mod(a: Int, b: Int) -> Int:
    return a % b

export def neg(a: Int) -> Int:
    return -a

export def divide(a: Float, b: Float) -> Float:
    return a / b

export def poly(x: Float) -> Float:
    return x * x + 2.0 * x + 1.0

export def compare_int(a: Int, b: Int) -> Bool:
    return a < b

export def compare_float(a: Float, b: Float) -> Bool:
    return a >= b

export def concat(a: String, b: String) -> String:
    return a + b

export def eqstr(a: String, b: String) -> Bool:
    return a == b

export def strless(a: String, b: String) -> Bool:
    return a < b

export def logic(a: Bool, b: Bool) -> Bool:
    return a and not b or a == b

export def choose(x: Int) -> String:
    if x < 0:
        return "neg"
    elif x == 0:
        return "zero"
    elif x < 10:
        return "small"
    else:
        return "big"

export def sum_to(n: Int) -> Int:
    total = 0
    i = 0
    while i < n:
        i = i + 1
        if i % 2 == 0:
            continue
        if i > 9:
            break
        total = total + i
    return total

def fact_helper(n: Int) -> Int:
    if n <= 1:
        return 1
    return n * fact_helper(n - 1)

export def factorial(n: Int) -> Int:
    return fact_helper(n)

export def read_count() -> Int:
    return count

export def bump() -> Int:
    count = count + 1
    return count

export def read_name() -> String:
    return name
)";

    struct Loaded
    {
        lucid_runtime *rt = nullptr;
        lucid_module mod{0};
        lucid_instance inst{0};

        Loaded() = default;
        Loaded(const Loaded &) = delete;
        Loaded &operator=(const Loaded &) = delete;
        ~Loaded()
        {
            cleanup();
        }

        void cleanup()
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

        void open_source(const std::string &source, const lucid_limits *limits = nullptr,
                         const lucid_host_import *imports = nullptr, uint32_t import_count = 0)
        {
            cleanup();
            lucid_error error;
            std::memset(&error, 0, sizeof(error));
            std::vector<std::uint8_t> bytes = test::compile_bytes(source);
            CHECK(lucid_runtime_create(&rt, &error) == LUCID_OK);
            CHECK(lucid_module_load(rt, bytes.data(), bytes.size(), &mod, &error) == LUCID_OK);
            CHECK(lucid_instance_create(rt, mod, limits, imports, import_count, &inst, &error) ==
                  LUCID_OK);
        }
    };

    lucid_value call_ok(lucid_runtime *rt, lucid_instance inst, const std::string &name,
                        std::vector<lucid_value> args = {}, uint64_t fuel = LUCID_DEFAULT_FUEL)
    {
        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        lucid_status status =
            lucid_call(rt, inst, lucid_str{name.data(), name.size()},
                       args.empty() ? nullptr : args.data(), static_cast<uint32_t>(args.size()),
                       fuel, &outcome, &task, &result, &error);
        if (status != LUCID_OK)
        {
            std::fprintf(stderr, "call '%s' failed: status=%d message=%s\n", name.c_str(),
                         static_cast<int>(status), error.message);
            std::abort();
        }
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(task.token, 0);
        return result;
    }

    lucid_status call_status(lucid_runtime *rt, lucid_instance inst, const std::string &name,
                             std::vector<lucid_value> args, lucid_error &error,
                             lucid_value *result = nullptr, uint64_t fuel = LUCID_DEFAULT_FUEL)
    {
        std::memset(&error, 0, sizeof(error));
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value local_result = lucid_value_none();
        lucid_status status =
            lucid_call(rt, inst, lucid_str{name.data(), name.size()},
                       args.empty() ? nullptr : args.data(), static_cast<uint32_t>(args.size()),
                       fuel, &outcome, &task, &local_result, &error);
        if (result)
        {
            *result = local_result;
        }
        return status;
    }

    std::int64_t expect_i64(lucid_value value, std::int64_t expected)
    {
        CHECK(value.kind == LUCID_VALUE_INT);
        CHECK_EQ(value.as.integer, expected);
        return value.as.integer;
    }

    bool expect_bool(lucid_value value, bool expected)
    {
        CHECK(value.kind == LUCID_VALUE_BOOL);
        CHECK_EQ(value.as.boolean != 0, expected);
        return value.as.boolean != 0;
    }

    std::string expect_string(lucid_value value, const std::string &expected)
    {
        CHECK(value.kind == LUCID_VALUE_STRING);
        std::string actual(value.as.string.data ? value.as.string.data : "",
                           value.as.string.data ? value.as.string.length : 0);
        CHECK_EQ(actual, expected);
        return actual;
    }

    void test_arithmetic_and_strings()
    {
        Loaded env;
        env.open_source(kArithmeticSource);
        auto calli = [&](const std::string &name, std::int64_t a, std::int64_t b) {
            return call_ok(env.rt, env.inst, name,
                           {lucid_value_int(a), lucid_value_int(b)});
        };
        expect_i64(calli("add", 20, 22), 42);
        expect_i64(calli("sub", 5, 8), -3);
        expect_i64(calli("mul", -6, 7), -42);
        expect_i64(calli("floor_div", 7, 3), 2);
        expect_i64(calli("floor_div", -7, 3), -3);
        expect_i64(calli("floor_div", 7, -3), -3);
        expect_i64(calli("floor_div", -7, -3), 2);
        expect_i64(calli("floor_mod", 7, 3), 1);
        expect_i64(calli("floor_mod", -7, 3), 2);
        expect_i64(calli("floor_mod", 7, -3), -2);
        expect_i64(calli("floor_mod", -7, -3), -1);
        expect_i64(call_ok(env.rt, env.inst, "neg", {lucid_value_int(9)}), -9);
    }

    void test_floats_and_bools()
    {
        Loaded env;
        env.open_source(kArithmeticSource);
        lucid_value division = call_ok(env.rt, env.inst, "divide",
                                       {lucid_value_float(7.5), lucid_value_float(2.5)});
        CHECK(division.kind == LUCID_VALUE_FLOAT);
        CHECK(std::fabs(division.as.floating - 3.0) < 1e-12);
        lucid_value poly = call_ok(env.rt, env.inst, "poly", {lucid_value_float(3.0)});
        CHECK(poly.kind == LUCID_VALUE_FLOAT);
        CHECK(std::fabs(poly.as.floating - 16.0) < 1e-12);
        expect_bool(call_ok(env.rt, env.inst, "compare_int",
                            {lucid_value_int(2), lucid_value_int(3)}),
                    true);
        expect_bool(call_ok(env.rt, env.inst, "compare_int",
                            {lucid_value_int(3), lucid_value_int(3)}),
                    false);
        expect_bool(call_ok(env.rt, env.inst, "compare_float",
                            {lucid_value_float(2.0), lucid_value_float(2.0)}),
                    true);
        expect_bool(call_ok(env.rt, env.inst, "logic",
                            {lucid_value_bool(1), lucid_value_bool(0)}),
                    true);
        expect_bool(call_ok(env.rt, env.inst, "logic",
                            {lucid_value_bool(0), lucid_value_bool(1)}),
                    false);
        expect_bool(call_ok(env.rt, env.inst, "logic",
                            {lucid_value_bool(1), lucid_value_bool(1)}),
                    true);
    }

    void test_strings()
    {
        Loaded env;
        env.open_source(kArithmeticSource);
        lucid_str a{"hello", 5};
        lucid_str b{" world", 6};
        lucid_value joined = call_ok(env.rt, env.inst, "concat",
                                     {lucid_value_string(a), lucid_value_string(b)});
        expect_string(joined, "hello world");
        expect_bool(call_ok(env.rt, env.inst, "eqstr",
                            {lucid_value_string(a), lucid_value_string(a)}),
                    true);
        expect_bool(call_ok(env.rt, env.inst, "eqstr",
                            {lucid_value_string(a), lucid_value_string(b)}),
                    false);
        // " world" sorts before "hello" (space < 'h').
        expect_bool(call_ok(env.rt, env.inst, "strless",
                            {lucid_value_string(a), lucid_value_string(b)}),
                    false);
        lucid_str unicode{"héllo", 6};
        expect_bool(call_ok(env.rt, env.inst, "eqstr",
                            {lucid_value_string(unicode), lucid_value_string(unicode)}),
                    true);
    }

    void test_control_flow_calls_and_state()
    {
        Loaded env;
        env.open_source(kArithmeticSource);
        CHECK_EQ(call_ok(env.rt, env.inst, "choose", {lucid_value_int(-1)}).kind,
                 LUCID_VALUE_STRING);
        expect_string(call_ok(env.rt, env.inst, "choose", {lucid_value_int(-1)}), "neg");
        expect_string(call_ok(env.rt, env.inst, "choose", {lucid_value_int(0)}), "zero");
        expect_string(call_ok(env.rt, env.inst, "choose", {lucid_value_int(5)}), "small");
        expect_string(call_ok(env.rt, env.inst, "choose", {lucid_value_int(50)}), "big");
        // sum_to(20): odd numbers below 10 (1+3+5+7+9) = 25, stops at 11.
        expect_i64(call_ok(env.rt, env.inst, "sum_to", {lucid_value_int(20)}), 25);
        expect_i64(call_ok(env.rt, env.inst, "sum_to", {lucid_value_int(4)}), 4);
        expect_i64(call_ok(env.rt, env.inst, "factorial", {lucid_value_int(0)}), 1);
        expect_i64(call_ok(env.rt, env.inst, "factorial", {lucid_value_int(1)}), 1);
        expect_i64(call_ok(env.rt, env.inst, "factorial", {lucid_value_int(5)}), 120);
        expect_i64(call_ok(env.rt, env.inst, "factorial", {lucid_value_int(10)}), 3628800);
        expect_i64(call_ok(env.rt, env.inst, "read_count"), 10);
        expect_i64(call_ok(env.rt, env.inst, "bump"), 11);
        expect_i64(call_ok(env.rt, env.inst, "bump"), 12);
        expect_i64(call_ok(env.rt, env.inst, "read_count"), 12);
        expect_string(call_ok(env.rt, env.inst, "read_name"), "lucid");
    }

    void test_traps_and_traces()
    {
        const char *source = R"(def inner(x: Int) -> Int:
    return x // x

export def outer(x: Int) -> Int:
    return inner(x)

export def add_one(x: Int) -> Int:
    return x + 1

export def neg(x: Int) -> Int:
    return -x

export def mod_zero(x: Int) -> Int:
    return x % 0
)";
        Loaded env;
        env.open_source(source);
        lucid_error error;
        lucid_status status =
            call_status(env.rt, env.inst, "outer", {lucid_value_int(0)}, error);
        CHECK(status == LUCID_ERR_TRAP_DIV_ZERO);
        CHECK(error.status == LUCID_ERR_TRAP_DIV_ZERO);
        CHECK(std::strstr(error.message, "zero") != nullptr ||
              std::strstr(error.message, "division") != nullptr);
        CHECK_EQ(std::string(error.source), std::string("main.luc"));
        CHECK_EQ(error.line, 2u);
        CHECK(error.frame_count >= 2);
        CHECK_EQ(std::string(error.frames[0].function), std::string("inner"));
        CHECK_EQ(std::string(error.frames[1].function), std::string("outer"));
        CHECK(error.frames[0].line == 2);
        CHECK(error.frames[1].line == 5);

        lucid_instance_info info;
        CHECK(lucid_instance_get_info(env.rt, env.inst, &info, nullptr) == LUCID_OK);
        CHECK((info.flags & LUCID_INSTANCE_POISONED) != 0);
        CHECK(call_status(env.rt, env.inst, "add_one", {lucid_value_int(1)}, error) ==
              LUCID_ERR_POISONED);
        lucid_value value = lucid_value_none();
        CHECK(lucid_instance_get_state(env.rt, env.inst, lucid_str_from_cstr("count"), &value,
                                       nullptr) == LUCID_ERR_POISONED);
        CHECK(lucid_instance_set_state(env.rt, env.inst, lucid_str_from_cstr("count"),
                                       &value, nullptr) == LUCID_ERR_POISONED);

        // Overflow, negation overflow, and modulo by zero on fresh instances.
        Loaded env2;
        env2.open_source(source);
        status = call_status(env2.rt, env2.inst, "add_one",
                             {lucid_value_int(std::numeric_limits<std::int64_t>::max())}, error);
        CHECK(status == LUCID_ERR_TRAP_OVERFLOW);
        CHECK(error.status == LUCID_ERR_TRAP_OVERFLOW);

        Loaded env3;
        env3.open_source(source);
        status = call_status(env3.rt, env3.inst, "neg",
                             {lucid_value_int(std::numeric_limits<std::int64_t>::min())}, error);
        CHECK(status == LUCID_ERR_TRAP_OVERFLOW);

        Loaded env4;
        env4.open_source(source);
        status = call_status(env4.rt, env4.inst, "mod_zero", {lucid_value_int(5)}, error);
        CHECK(status == LUCID_ERR_TRAP_DIV_ZERO);
    }

    void test_host_imports()
    {
        const char *source = R"(extern def echo_int(value: Int) -> Int
extern def join(a: String, b: String) -> String
extern def notify(msg: String) -> None
extern def explode() -> Int

export def use_echo(x: Int) -> Int:
    return echo_int(x) + 1

export def use_join(a: String, b: String) -> String:
    return join(a, b)

export def use_notify(msg: String) -> Int:
    notify(msg)
    return 7

export def do_explode() -> Int:
    return explode()
)";
        struct HostState
        {
            int notify_count = 0;
            std::string last_message;
            bool reentrant_attempted = false;
            lucid_status reentrant_status = LUCID_OK;
            lucid_runtime *runtime = nullptr;
            lucid_instance *instance = nullptr;
        } host;

        auto callback = [](void *context, const lucid_value *arguments,
                           uint32_t argument_count, lucid_value *result,
                           lucid_error *error) -> lucid_status {
            HostState *state = static_cast<HostState *>(context);
            if (argument_count == 1 && arguments[0].kind == LUCID_VALUE_INT)
            {
                if (arguments[0].as.integer == 999999)
                {
                    // Deliberate reentrant call into the same instance.
                    state->reentrant_attempted = true;
                    lucid_run_outcome outcome = LUCID_RUN_DONE;
                    lucid_task task{0};
                    lucid_value reentrant_result = lucid_value_none();
                    lucid_error reentrant_error;
                    state->reentrant_status =
                        lucid_call(state->runtime, *state->instance,
                                   lucid_str_from_cstr("use_echo"), arguments, argument_count,
                                   100, &outcome, &task, &reentrant_result, &reentrant_error);
                    *result = lucid_value_int(0);
                    return LUCID_OK;
                }
                *result = lucid_value_int(arguments[0].as.integer + 100);
                return LUCID_OK;
            }
            if (argument_count == 2 && arguments[0].kind == LUCID_VALUE_STRING &&
                arguments[1].kind == LUCID_VALUE_STRING)
            {
                static std::string joined;
                joined = std::string(arguments[0].as.string.data, arguments[0].as.string.length) +
                         ":" +
                         std::string(arguments[1].as.string.data, arguments[1].as.string.length);
                *result = lucid_value_string(lucid_str{joined.data(), joined.size()});
                return LUCID_OK;
            }
            if (argument_count == 1 && arguments[0].kind == LUCID_VALUE_STRING)
            {
                ++state->notify_count;
                state->last_message.assign(arguments[0].as.string.data,
                                           arguments[0].as.string.length);
                *result = lucid_value_none();
                return LUCID_OK;
            }
            if (argument_count == 0)
            {
                lucid_error_set_message(error, LUCID_ERR_HOST, "callback exploded");
                return LUCID_ERR_HOST;
            }
            return LUCID_ERR_INVALID_ARGUMENT;
        };

        lucid_host_import bindings[4] = {
            {lucid_str_from_cstr("main.echo_int"), callback, &host},
            {lucid_str_from_cstr("join"), callback, &host},
            {lucid_str_from_cstr("main.notify"), callback, &host},
            {lucid_str_from_cstr("main.explode"), callback, &host},
        };
        Loaded env;
        env.open_source(source, nullptr, bindings, 4);
        host.runtime = env.rt;
        host.instance = &env.inst;

        expect_i64(call_ok(env.rt, env.inst, "use_echo", {lucid_value_int(5)}), 106);
        lucid_str a{"a", 1};
        lucid_str b{"b", 1};
        expect_string(call_ok(env.rt, env.inst, "use_join",
                              {lucid_value_string(a), lucid_value_string(b)}),
                      "a:b");
        expect_i64(call_ok(env.rt, env.inst, "use_notify", {lucid_value_string(a)}), 7);
        CHECK_EQ(host.notify_count, 1);
        CHECK_EQ(host.last_message, std::string("a"));

        lucid_error error;
        lucid_status status =
            call_status(env.rt, env.inst, "do_explode", {}, error);
        CHECK(status == LUCID_ERR_HOST);
        CHECK(error.status == LUCID_ERR_HOST);
        CHECK(std::strstr(error.message, "callback exploded") != nullptr);
        CHECK_EQ(error.line, 17u);
        lucid_instance_info info;
        CHECK(lucid_instance_get_info(env.rt, env.inst, &info, nullptr) == LUCID_OK);
        CHECK((info.flags & LUCID_INSTANCE_POISONED) != 0);

        // Reentrant call must be rejected with BUSY without poisoning.
        Loaded reentrant;
        reentrant.open_source(source, nullptr, bindings, 4);
        host.runtime = reentrant.rt;
        host.instance = &reentrant.inst;
        std::memset(&error, 0, sizeof(error));
        expect_i64(call_ok(reentrant.rt, reentrant.inst, "use_echo",
                           {lucid_value_int(999999)}),
                   1);
        CHECK(host.reentrant_attempted);
        CHECK(host.reentrant_status == LUCID_ERR_BUSY);
    }

    void test_missing_import_and_binding_validation()
    {
        const char *source = "extern def needed(x: Int) -> Int\nexport def f(x: Int) -> Int:\n    return needed(x)\n";
        std::vector<std::uint8_t> bytes = test::compile_bytes(source);
        lucid_runtime *rt = nullptr;
        lucid_error error;
        CHECK(lucid_runtime_create(&rt, &error) == LUCID_OK);
        lucid_module mod{0};
        CHECK(lucid_module_load(rt, bytes.data(), bytes.size(), &mod, &error) == LUCID_OK);
        lucid_instance inst{0};
        CHECK(lucid_instance_create(rt, mod, nullptr, nullptr, 0, &inst, &error) ==
              LUCID_ERR_MISSING_IMPORT);
        CHECK_EQ(inst.token, 0);
        CHECK(error.status == LUCID_ERR_MISSING_IMPORT);
        lucid_host_import null_binding{lucid_str_from_cstr("needed"), nullptr, nullptr};
        CHECK(lucid_instance_create(rt, mod, nullptr, &null_binding, 1, &inst, &error) ==
              LUCID_ERR_INVALID_ARGUMENT);
        lucid_limits bad_limits = lucid_limits_default();
        bad_limits.reserved = 1;
        lucid_host_import good_binding{lucid_str_from_cstr("needed"),
                                       [](void *, const lucid_value *, uint32_t,
                                          lucid_value *result, lucid_error *) {
                                           *result = lucid_value_int(3);
                                           return LUCID_OK;
                                       },
                                       nullptr};
        CHECK(lucid_instance_create(rt, mod, &bad_limits, &good_binding, 1, &inst, &error) ==
              LUCID_ERR_INVALID_ARGUMENT);
        CHECK(lucid_instance_create(rt, mod, nullptr, &good_binding, 1, &inst, &error) ==
              LUCID_OK);
        expect_i64(call_ok(rt, inst, "f", {lucid_value_int(1)}), 3);
        CHECK(lucid_instance_destroy(rt, inst, nullptr) == LUCID_OK);
        CHECK(lucid_module_release(rt, mod, nullptr) == LUCID_OK);
        lucid_runtime_destroy(rt);
    }

    void test_state_api_and_instances()
    {
        const char *source = R"(state count: Int = 10
state name: String = "lucid"
state ratio: Float = 2.5
state flag: Bool = False

export def get_all() -> String:
    return name

export def bump() -> Int:
    count = count + 1
    return count
)";
        std::vector<std::uint8_t> bytes = test::compile_bytes(source);
        lucid_runtime *rt = nullptr;
        lucid_error error;
        CHECK(lucid_runtime_create(&rt, &error) == LUCID_OK);
        lucid_module mod{0};
        CHECK(lucid_module_load(rt, bytes.data(), bytes.size(), &mod, &error) == LUCID_OK);
        lucid_instance a{0};
        lucid_instance b{0};
        CHECK(lucid_instance_create(rt, mod, nullptr, nullptr, 0, &a, &error) == LUCID_OK);
        CHECK(lucid_instance_create(rt, mod, nullptr, nullptr, 0, &b, &error) == LUCID_OK);

        lucid_value value = lucid_value_none();
        CHECK(lucid_instance_get_state(rt, a, lucid_str_from_cstr("main.count"), &value,
                                       &error) == LUCID_OK);
        expect_i64(value, 10);
        CHECK(lucid_instance_get_state(rt, a, lucid_str_from_cstr("count"), &value, &error) ==
              LUCID_OK);
        expect_i64(value, 10);
        CHECK(lucid_instance_get_state(rt, a, lucid_str_from_cstr("name"), &value, &error) ==
              LUCID_OK);
        expect_string(value, "lucid");
        CHECK(lucid_instance_get_state(rt, a, lucid_str_from_cstr("ratio"), &value, &error) ==
              LUCID_OK);
        CHECK(value.kind == LUCID_VALUE_FLOAT);
        CHECK(std::fabs(value.as.floating - 2.5) < 1e-12);
        CHECK(lucid_instance_get_state(rt, a, lucid_str_from_cstr("flag"), &value, &error) ==
              LUCID_OK);
        expect_bool(value, false);
        CHECK(lucid_instance_get_state(rt, a, lucid_str_from_cstr("missing"), &value, &error) ==
              LUCID_ERR_UNKNOWN_STATE);

        lucid_value count = lucid_value_int(41);
        CHECK(lucid_instance_set_state(rt, a, lucid_str_from_cstr("main.count"), &count,
                                       &error) == LUCID_OK);
        expect_i64(call_ok(rt, a, "bump"), 42);
        expect_i64(call_ok(rt, b, "bump"), 11);
        lucid_value bad = lucid_value_bool(1);
        CHECK(lucid_instance_set_state(rt, a, lucid_str_from_cstr("count"), &bad, &error) ==
              LUCID_ERR_TYPE_MISMATCH);
        lucid_str invalid_utf8{"\xFF\xFE", 2};
        lucid_value bad_string = lucid_value_string(invalid_utf8);
        CHECK(lucid_instance_set_state(rt, a, lucid_str_from_cstr("name"), &bad_string,
                                       &error) == LUCID_ERR_INVALID_UTF8);
        lucid_str good_name{"renamed", 7};
        lucid_value good_string = lucid_value_string(good_name);
        CHECK(lucid_instance_set_state(rt, a, lucid_str_from_cstr("name"), &good_string,
                                       &error) == LUCID_OK);
        expect_string(call_ok(rt, a, "get_all"), "renamed");
        expect_string(call_ok(rt, b, "get_all"), "lucid");

        lucid_limits limits;
        CHECK(lucid_instance_get_limits(rt, a, &limits, &error) == LUCID_OK);
        CHECK_EQ(limits.memory_bytes, LUCID_DEFAULT_MEMORY_BYTES);
        CHECK_EQ(limits.max_stack_depth, LUCID_DEFAULT_STACK_DEPTH);
        limits.memory_bytes = 123456;
        limits.max_stack_depth = 7;
        CHECK(lucid_instance_set_limits(rt, a, &limits, &error) == LUCID_OK);
        lucid_limits read_limits;
        CHECK(lucid_instance_get_limits(rt, a, &read_limits, &error) == LUCID_OK);
        CHECK_EQ(read_limits.memory_bytes, 123456ull);
        CHECK_EQ(read_limits.max_stack_depth, 7u);

        // Argument validation never poisons.
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        CHECK(lucid_call(rt, a, lucid_str_from_cstr("bump"),
                         (const lucid_value *)&count, 1, 1000, &outcome, &task, &result,
                         &error) == LUCID_ERR_TYPE_MISMATCH);
        CHECK(lucid_call(rt, a, lucid_str_from_cstr("unknown"), nullptr, 0, 1000, &outcome,
                         &task, &result, &error) == LUCID_ERR_UNKNOWN_EXPORT);
        lucid_instance_info info;
        CHECK(lucid_instance_get_info(rt, a, &info, &error) == LUCID_OK);
        CHECK_EQ(info.flags, 0u);

        CHECK(lucid_instance_destroy(rt, a, &error) == LUCID_OK);
        CHECK(lucid_instance_destroy(rt, a, &error) == LUCID_ERR_BAD_HANDLE);
        CHECK(lucid_instance_destroy(rt, b, &error) == LUCID_OK);
        CHECK(lucid_module_release(rt, mod, &error) == LUCID_OK);
        lucid_runtime_destroy(rt);
    }

    void test_metadata_and_tokens_and_stats()
    {
        Loaded env;
        env.open_source(kArithmeticSource);
        lucid_error error;
        lucid_module_details details;
        CHECK(lucid_module_get_info(env.rt, env.mod, &details, &error) == LUCID_OK);
        CHECK_EQ(std::string(details.name.data, details.name.length), std::string("main"));
        CHECK_EQ(details.format_major, 1u);
        CHECK_EQ(details.format_minor, 0u);
        CHECK_EQ(details.state_count, 3u);
        CHECK_EQ(details.export_count, 20u);
        CHECK_EQ(details.import_count, 0u);
        CHECK_EQ(details.source_count, 1u);
        CHECK(details.source_hash.length == 71);
        lucid_str source_name;
        CHECK(lucid_module_source_name(env.rt, env.mod, 0, &source_name, &error) == LUCID_OK);
        CHECK_EQ(std::string(source_name.data, source_name.length), std::string("main.luc"));
        CHECK(lucid_module_source_name(env.rt, env.mod, 1, &source_name, &error) ==
              LUCID_ERR_OUT_OF_BOUNDS);

        uint32_t state_count = 0;
        CHECK(lucid_module_state_count(env.rt, env.mod, &state_count, &error) == LUCID_OK);
        CHECK_EQ(state_count, 3u);
        lucid_state_info state_info;
        CHECK(lucid_module_get_state_info(env.rt, env.mod, 0, &state_info, &error) ==
              LUCID_OK);
        CHECK_EQ(std::string(state_info.name.data, state_info.name.length),
                 std::string("main.count"));
        CHECK(state_info.flags == (LUCID_STATE_SERIALIZABLE | LUCID_STATE_ABI_COMPATIBLE));
        lucid_type_info type_info;
        CHECK(lucid_type_get_info(env.rt, state_info.type, &type_info, &error) == LUCID_OK);
        CHECK(type_info.kind == LUCID_TYPE_INT);
        CHECK_EQ(std::string(type_info.name.data, type_info.name.length), std::string("Int"));

        uint32_t export_count = 0;
        CHECK(lucid_module_export_count(env.rt, env.mod, &export_count, &error) == LUCID_OK);
        CHECK_EQ(export_count, 20u);
        lucid_export_info export_info;
        bool found_add = false;
        for (uint32_t i = 0; i < export_count; ++i)
        {
            CHECK(lucid_module_get_export_info(env.rt, env.mod, i, &export_info, &error) ==
                  LUCID_OK);
            std::string name(export_info.name.data, export_info.name.length);
            if (name == "main.add")
            {
                found_add = true;
                lucid_type_info fn_info;
                CHECK(lucid_type_get_info(env.rt, export_info.type, &fn_info, &error) ==
                      LUCID_OK);
                CHECK(fn_info.kind == LUCID_TYPE_FUNCTION);
                CHECK_EQ(fn_info.param_count, 2u);
                CHECK_EQ(fn_info.child_count, 3u);
                lucid_type child{0};
                lucid_type_info child_info;
                CHECK(lucid_type_get_child(env.rt, export_info.type, 0, &child, &error) ==
                      LUCID_OK);
                CHECK(lucid_type_get_info(env.rt, child, &child_info, &error) == LUCID_OK);
                CHECK(child_info.kind == LUCID_TYPE_INT);
                CHECK(lucid_type_get_child(env.rt, export_info.type, 2, &child, &error) ==
                      LUCID_OK);
                CHECK(lucid_type_get_info(env.rt, child, &child_info, &error) == LUCID_OK);
                CHECK(child_info.kind == LUCID_TYPE_INT);
                CHECK(lucid_type_get_child(env.rt, export_info.type, 3, &child, &error) ==
                      LUCID_ERR_OUT_OF_BOUNDS);
            }
        }
        CHECK(found_add);
        CHECK(lucid_module_get_export_info(env.rt, env.mod, export_count, &export_info,
                                           &error) == LUCID_ERR_OUT_OF_BOUNDS);

        lucid_bytes json{nullptr, 0};
        CHECK(lucid_module_manifest_json(env.rt, env.mod, 0, &json, &error) == LUCID_OK);
        std::string manifest(json.data, json.data + json.length);
        CHECK(manifest.find("\"schema\":\"lucid.manifest/1\"") != std::string::npos);
        CHECK(manifest.find("\"source_hash\"") != std::string::npos);
        CHECK(lucid_module_manifest_json(env.rt, env.mod, 1, &json, &error) ==
              LUCID_ERR_INVALID_ARGUMENT);

        lucid_runtime_stats stats;
        CHECK(lucid_runtime_get_stats(env.rt, &stats, &error) == LUCID_OK);
        CHECK_EQ(stats.live_modules, 1u);
        CHECK_EQ(stats.live_instances, 1u);
        CHECK_EQ(stats.live_buffers, 1u);
        CHECK(stats.module_bytes > 0);
        CHECK(stats.instance_bytes > 0);
        CHECK_EQ(stats.buffer_bytes, json.length);
        lucid_bytes_release(env.rt, &json);
        CHECK(json.data == nullptr && json.length == 0);
        CHECK(lucid_runtime_get_stats(env.rt, &stats, &error) == LUCID_OK);
        CHECK_EQ(stats.live_buffers, 0u);

        // Forged, zero, stale, and cross-runtime tokens are rejected.
        CHECK(lucid_module_get_info(env.rt, lucid_module{0}, &details, &error) ==
              LUCID_ERR_BAD_HANDLE);
        CHECK(lucid_module_get_info(env.rt, lucid_module{0xDEADBEEF12345678ull}, &details,
                                    &error) == LUCID_ERR_BAD_HANDLE);
        lucid_runtime *other = nullptr;
        CHECK(lucid_runtime_create(&other, &error) == LUCID_OK);
        CHECK(lucid_module_get_info(other, env.mod, &details, &error) == LUCID_ERR_BAD_HANDLE);
        lucid_instance_info instance_info;
        CHECK(lucid_instance_get_info(other, env.inst, &instance_info, &error) ==
              LUCID_ERR_BAD_HANDLE);
        lucid_runtime_destroy(other);

        // Module release invalidates module token but pinned instances keep working.
        lucid_module_release(env.rt, env.mod, &error);
        CHECK(lucid_module_get_info(env.rt, env.mod, &details, &error) ==
              LUCID_ERR_BAD_HANDLE);
        env.mod.token = 0;
        expect_i64(call_ok(env.rt, env.inst, "add",
                           {lucid_value_int(1), lucid_value_int(2)}),
                   3);
        CHECK(lucid_instance_destroy(env.rt, env.inst, &error) == LUCID_OK);
        env.inst.token = 0;
        CHECK(lucid_runtime_get_stats(env.rt, &stats, &error) == LUCID_OK);
        CHECK_EQ(stats.live_modules, 0u);
        CHECK_EQ(stats.live_instances, 0u);
        CHECK_EQ(stats.live_tasks, 0u);
        CHECK_EQ(stats.live_snapshots, 0u);
        CHECK_EQ(stats.live_reports, 0u);
        CHECK_EQ(stats.live_buffers, 0u);
        CHECK_EQ(stats.module_bytes, 0ull);
        CHECK_EQ(stats.instance_bytes, 0ull);
        CHECK_EQ(stats.snapshot_bytes, 0ull);
        CHECK_EQ(stats.buffer_bytes, 0ull);
    }
} // namespace

int main()
{
    test_arithmetic_and_strings();
    test_floats_and_bools();
    test_strings();
    test_control_flow_calls_and_state();
    test_traps_and_traces();
    test_host_imports();
    test_missing_import_and_binding_validation();
    test_state_api_and_instances();
    test_metadata_and_tokens_and_stats();
    std::printf("runtime_tests passed\n");
    return 0;
}
