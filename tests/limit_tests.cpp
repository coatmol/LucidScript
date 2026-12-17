#include "test_common.hpp"

#include <cstring>
#include <string>
#include <vector>

namespace
{
    struct Session
    {
        lucid_runtime *rt = nullptr;
        lucid_module mod{0};
        lucid_error error{};
        std::vector<std::uint8_t> bytes;

        Session() { std::memset(&error, 0, sizeof(error)); }
        ~Session()
        {
            if (rt)
            {
                if (mod.token != 0)
                {
                    lucid_module_release(rt, mod, nullptr);
                }
                lucid_runtime_destroy(rt);
            }
        }

        void load(const std::string &source)
        {
            bytes = test::compile_bytes(source);
            CHECK(lucid_runtime_create(&rt, &error) == LUCID_OK);
            CHECK(lucid_module_load(rt, bytes.data(), bytes.size(), &mod, &error) == LUCID_OK);
        }

        lucid_instance create(const lucid_limits &limits)
        {
            lucid_instance inst{0};
            CHECK(lucid_instance_create(rt, mod, &limits, nullptr, 0, &inst, &error) ==
                  LUCID_OK);
            return inst;
        }
    };

    lucid_status call_once(lucid_runtime *rt, lucid_instance inst, const std::string &name,
                           const std::vector<lucid_value> &args, uint64_t fuel,
                           lucid_error &error, lucid_value *out_result = nullptr)
    {
        std::memset(&error, 0, sizeof(error));
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        lucid_status status =
            lucid_call(rt, inst, lucid_str{name.data(), name.size()},
                       args.empty() ? nullptr : args.data(), static_cast<uint32_t>(args.size()),
                       fuel, &outcome, &task, &result, &error);
        if (out_result)
        {
            *out_result = result;
        }
        if (status == LUCID_OK)
        {
            CHECK(task.token == 0);
            CHECK(outcome == LUCID_RUN_DONE);
        }
        return status;
    }

    const char *kSpinSource = R"(state x: Int = 0
export def spin() -> Int:
    while True:
        x = x + 1
    return x

export def add(a: Int, b: Int) -> Int:
    return a + b
)";

    const char *kRecursiveSource = R"(def down(n: Int) -> Int:
    if n == 0:
        return 0
    return down(n - 1) + 1

export def recurse(n: Int) -> Int:
    return down(n)
)";

    const char *kGrowSource = R"(state blob: String = ""
state count: Int = 0

export def grow() -> String:
    text = "abcd"
    while True:
        text = text + text
    return text

export def touch() -> Int:
    count = count + 1
    return count
)";

    void test_fuel_limit()
    {
        Session session;
        session.load(kSpinSource);
        lucid_limits limits = lucid_limits_default();
        lucid_instance inst = session.create(limits);
        lucid_error error;
        lucid_status status = call_once(session.rt, inst, "spin", {}, 250, error);
        CHECK(status == LUCID_ERR_LIMIT_FUEL);
        CHECK(error.status == LUCID_ERR_LIMIT_FUEL);
        CHECK_EQ(std::string(error.source), std::string("main.luc"));
        CHECK(error.line >= 3 && error.line <= 5);
        CHECK(error.frame_count >= 1);
        CHECK_EQ(std::string(error.frames[0].function), std::string("spin"));
        lucid_instance_info info;
        CHECK(lucid_instance_get_info(session.rt, inst, &info, nullptr) == LUCID_OK);
        CHECK((info.flags & LUCID_INSTANCE_POISONED) != 0);
        // Poisoned instances reject execution and state access, but not snapshots.
        CHECK(call_once(session.rt, inst, "add",
                        {lucid_value_int(1), lucid_value_int(2)}, 100, error) ==
              LUCID_ERR_POISONED);
        lucid_snapshot snap{0};
        CHECK(lucid_snapshot_take(session.rt, inst, &snap, nullptr, &error) == LUCID_OK);
        CHECK(lucid_snapshot_release(session.rt, snap, nullptr) == LUCID_OK);

        // Fresh instance: zero fuel traps immediately, unlimited fuel runs.
        lucid_instance inst2 = session.create(limits);
        status = call_once(session.rt, inst2, "add",
                           {lucid_value_int(2), lucid_value_int(3)}, 0, error);
        CHECK(status == LUCID_ERR_LIMIT_FUEL);
        lucid_instance_info info2;
        CHECK(lucid_instance_get_info(session.rt, inst2, &info2, nullptr) == LUCID_OK);
        CHECK((info2.flags & LUCID_INSTANCE_POISONED) != 0);

        lucid_instance inst3 = session.create(limits);
        lucid_value result = lucid_value_none();
        status = call_once(session.rt, inst3, "add",
                           {lucid_value_int(2), lucid_value_int(3)}, LUCID_FUEL_UNLIMITED,
                           error, &result);
        CHECK(status == LUCID_OK);
        CHECK_EQ(result.as.integer, 5);
        CHECK(lucid_instance_destroy(session.rt, inst, nullptr) == LUCID_OK);
        CHECK(lucid_instance_destroy(session.rt, inst2, nullptr) == LUCID_OK);
        CHECK(lucid_instance_destroy(session.rt, inst3, nullptr) == LUCID_OK);
    }

    void test_stack_limit()
    {
        Session session;
        session.load(kRecursiveSource);
        lucid_limits limits = lucid_limits_default();
        limits.max_stack_depth = 8;
        lucid_instance inst = session.create(limits);
        lucid_error error;
        lucid_status status =
            call_once(session.rt, inst, "recurse", {lucid_value_int(100)}, 100000, error);
        CHECK(status == LUCID_ERR_LIMIT_STACK);
        CHECK(error.status == LUCID_ERR_LIMIT_STACK);
        CHECK(error.frame_count >= 1);
        CHECK(error.frame_count <= LUCID_ERROR_MAX_FRAMES);
        CHECK(error.frame_count <= 8);
        CHECK_EQ(std::string(error.source), std::string("main.luc"));
        lucid_instance_info info;
        CHECK(lucid_instance_get_info(session.rt, inst, &info, nullptr) == LUCID_OK);
        CHECK((info.flags & LUCID_INSTANCE_POISONED) != 0);
        CHECK(call_once(session.rt, inst, "recurse", {lucid_value_int(0)}, 1000, error) ==
              LUCID_ERR_POISONED);

        // Within the depth limit it succeeds.
        lucid_instance shallow = session.create(limits);
        lucid_value result = lucid_value_none();
        status = call_once(session.rt, shallow, "recurse", {lucid_value_int(5)}, 10000,
                           error, &result);
        CHECK(status == LUCID_OK);
        CHECK_EQ(result.as.integer, 5);
        CHECK(lucid_instance_destroy(session.rt, inst, nullptr) == LUCID_OK);
        CHECK(lucid_instance_destroy(session.rt, shallow, nullptr) == LUCID_OK);

        // Zero max stack depth means zero frames.
        lucid_limits zero_depth = lucid_limits_default();
        zero_depth.max_stack_depth = 0;
        lucid_instance zero = session.create(zero_depth);
        status = call_once(session.rt, zero, "recurse", {lucid_value_int(0)}, 1000, error);
        CHECK(status == LUCID_ERR_LIMIT_STACK);
        CHECK(lucid_instance_destroy(session.rt, zero, nullptr) == LUCID_OK);
    }

    void test_memory_limit()
    {
        Session session;
        session.load(kGrowSource);
        lucid_limits limits = lucid_limits_default();
        limits.memory_bytes = 4096;
        lucid_instance inst = session.create(limits);
        lucid_error error;
        lucid_status status =
            call_once(session.rt, inst, "grow", {}, LUCID_FUEL_UNLIMITED, error);
        CHECK(status == LUCID_ERR_LIMIT_MEMORY);
        CHECK(error.status == LUCID_ERR_LIMIT_MEMORY);
        CHECK_EQ(std::string(error.source), std::string("main.luc"));
        CHECK(error.line >= 4 && error.line <= 8);
        CHECK(error.frame_count >= 1);
        CHECK_EQ(std::string(error.frames[0].function), std::string("grow"));
        lucid_instance_info info;
        CHECK(lucid_instance_get_info(session.rt, inst, &info, nullptr) == LUCID_OK);
        CHECK((info.flags & LUCID_INSTANCE_POISONED) != 0);
        // Fuel limit is reached first when memory is large.
        lucid_limits fuel_first = lucid_limits_default();
        lucid_instance inst_fuel = session.create(fuel_first);
        status = call_once(session.rt, inst_fuel, "grow", {}, 50, error);
        CHECK(status == LUCID_ERR_LIMIT_FUEL);
        CHECK(lucid_instance_destroy(session.rt, inst_fuel, nullptr) == LUCID_OK);

        // Lowering the cap below current usage is allowed; allocation fails later.
        lucid_limits generous = lucid_limits_default();
        lucid_instance stateful = session.create(generous);
        std::string big(1000, 'a');
        lucid_value big_value = lucid_value_string(lucid_str{big.data(), big.size()});
        CHECK(lucid_instance_set_state(session.rt, stateful, lucid_str_from_cstr("blob"),
                                       &big_value, &error) == LUCID_OK);
        lucid_limits lowered = lucid_limits_default();
        lowered.memory_bytes = 100;
        CHECK(lucid_instance_set_limits(session.rt, stateful, &lowered, &error) == LUCID_OK);
        lucid_value read_back = lucid_value_none();
        CHECK(lucid_instance_get_state(session.rt, stateful, lucid_str_from_cstr("blob"),
                                       &read_back, &error) == LUCID_OK);
        CHECK_EQ(std::string(read_back.as.string.data, read_back.as.string.length), big);
        std::string more(200, 'b');
        lucid_value more_value = lucid_value_string(lucid_str{more.data(), more.size()});
        CHECK(lucid_instance_set_state(session.rt, stateful, lucid_str_from_cstr("blob"),
                                       &more_value, &error) == LUCID_ERR_LIMIT_MEMORY);
        // Host set_state memory failure does not poison; execution that cannot
        // allocate its frame does.
        lucid_instance_info stateful_info;
        CHECK(lucid_instance_get_info(session.rt, stateful, &stateful_info, nullptr) ==
              LUCID_OK);
        CHECK_EQ(stateful_info.flags, 0u);
        status = call_once(session.rt, stateful, "touch", {}, 1000, error);
        CHECK(status == LUCID_ERR_LIMIT_MEMORY);
        CHECK(lucid_instance_get_info(session.rt, stateful, &stateful_info, nullptr) ==
              LUCID_OK);
        CHECK((stateful_info.flags & LUCID_INSTANCE_POISONED) != 0);

        CHECK(lucid_instance_destroy(session.rt, inst, nullptr) == LUCID_OK);
        CHECK(lucid_instance_destroy(session.rt, stateful, nullptr) == LUCID_OK);
    }

    void test_zero_memory_and_creation_limits()
    {
        // Default state (one Value slot) cannot fit in one byte.
        Session stateful;
        stateful.load(kGrowSource);
        lucid_limits tiny = lucid_limits_default();
        tiny.memory_bytes = 1;
        lucid_instance bad{0};
        CHECK(lucid_instance_create(stateful.rt, stateful.mod, &tiny, nullptr, 0, &bad,
                                    &stateful.error) == LUCID_ERR_LIMIT_MEMORY);
        CHECK_EQ(bad.token, 0);

        // Stateless module can be created with zero memory but cannot execute.
        Session stateless;
        stateless.load("export def zero() -> Int:\n    return 0\n");
        lucid_limits zero_limits = lucid_limits_default();
        zero_limits.memory_bytes = 0;
        lucid_instance inst = stateless.create(zero_limits);
        lucid_error error;
        lucid_status status = call_once(stateless.rt, inst, "zero", {}, 1000, error);
        CHECK(status == LUCID_ERR_LIMIT_MEMORY);
        lucid_instance_info info;
        CHECK(lucid_instance_get_info(stateless.rt, inst, &info, nullptr) == LUCID_OK);
        CHECK((info.flags & LUCID_INSTANCE_POISONED) != 0);
        CHECK(lucid_instance_destroy(stateless.rt, inst, nullptr) == LUCID_OK);
    }
} // namespace

int main()
{
    test_fuel_limit();
    test_stack_limit();
    test_memory_limit();
    test_zero_memory_and_creation_limits();
    std::printf("limit_tests passed\n");
    return 0;
}
