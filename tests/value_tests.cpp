#include "test_common.hpp"
#include "vm.hpp"

#include <lucid/lucid.h>

#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace
{

    lucid::Instruction op(lucid::Op code, std::uint16_t a = 0, std::uint32_t b = 0)
    {
        lucid::Instruction ins;
        ins.op = code;
        ins.a = a;
        ins.b = b;
        return ins;
    }

    std::uint32_t add_function(lucid::Module &module, const std::string &name, lucid::TypeId ret,
                               const std::vector<lucid::Instruction> &code)
    {
        lucid::Function fn;
        fn.name = name;
        fn.signature.ret = ret;
        fn.code_offset = static_cast<std::uint32_t>(module.code.size());
        fn.code_count = static_cast<std::uint32_t>(code.size());
        fn.max_stack = 8;
        fn.lines.resize(code.size());
        module.code.insert(module.code.end(), code.begin(), code.end());
        std::uint32_t index = static_cast<std::uint32_t>(module.functions.size());
        module.functions.push_back(std::move(fn));
        return index;
    }

    lucid::Module test_module()
    {
        lucid::Module module;
        lucid::init_primitive_types(module);
        module.name = "main";
        module.source_hash = "sha256:" + std::string(64, 'b');
        module.sources.push_back("value.luc");

        lucid::ModuleType point;
        point.form = lucid::TypeForm::Struct;
        point.name = "Point";
        point.word_count = 2;
        lucid::StructFieldDesc x;
        x.name = "x";
        x.type = lucid::TypeKind::Int;
        x.word_offset = 0;
        x.word_count = 1;
        lucid::StructFieldDesc y = x;
        y.name = "y";
        y.word_offset = 1;
        point.fields = {x, y};
        module.types.push_back(point);
        const std::uint32_t point_ty = 5;

        lucid::ModuleType vec;
        vec.form = lucid::TypeForm::Struct;
        vec.name = "Vec";
        vec.word_count = 2;
        lucid::StructFieldDesc fx = x;
        fx.name = "x";
        fx.type = lucid::TypeKind::Float;
        lucid::StructFieldDesc fy = fx;
        fy.name = "y";
        fy.word_offset = 1;
        vec.fields = {fx, fy};
        module.types.push_back(vec);
        const std::uint32_t vec_ty = 6;

        lucid::ModuleType mode;
        mode.form = lucid::TypeForm::Enum;
        mode.name = "Mode";
        mode.word_count = 1;
        mode.members = {"Idle", "Running"};
        module.types.push_back(mode);
        const std::uint32_t mode_ty = 7;

        lucid::ModuleType pair;
        pair.form = lucid::TypeForm::Tuple;
        pair.children = {lucid::TypeKind::Int, lucid::TypeKind::Int};
        module.types.push_back(pair);
        const std::uint32_t pair_ty = 8;

        lucid::ModuleType one;
        one.form = lucid::TypeForm::Tuple;
        one.children = {lucid::TypeKind::Int};
        module.types.push_back(one);
        const std::uint32_t one_ty = 9;

        lucid::ModuleType opt;
        opt.form = lucid::TypeForm::Optional;
        opt.children = {lucid::TypeKind::Int};
        module.types.push_back(opt);
        const std::uint32_t opt_ty = 10;

        lucid::ModuleType res;
        res.form = lucid::TypeForm::Result;
        res.children = {lucid::TypeKind::Int, lucid::TypeKind::Int};
        module.types.push_back(res);
        const std::uint32_t res_ty = 11;

        module.constants.push_back(lucid::ConstantValue::int_value(1));
        module.constants.push_back(lucid::ConstantValue::int_value(2));
        module.constants.push_back(lucid::ConstantValue::int_value(3));
        module.constants.push_back(lucid::ConstantValue::int_value(4));
        module.constants.push_back(lucid::ConstantValue::int_value(7));
        module.constants.push_back(lucid::ConstantValue::int_value(5));
        module.constants.push_back(lucid::ConstantValue::int_value(0));
        module.constants.push_back(
            lucid::ConstantValue::float_value(std::numeric_limits<double>::quiet_NaN()));
        module.constants.push_back(lucid::ConstantValue::float_value(-0.0));
        module.constants.push_back(lucid::ConstantValue::float_value(0.0));

        auto push_c = [](std::uint32_t index) {
            return op(lucid::Op::PushConst, 0, index);
        };
        auto ret = []() { return op(lucid::Op::Return); };

        add_function(module, "make_point", lucid::TypeId{static_cast<std::uint16_t>(point_ty)},
                     {push_c(2), push_c(3), op(lucid::Op::NewStruct, 0, point_ty), ret()});
        add_function(module, "get_y", lucid::TypeKind::Int,
                     {push_c(2), push_c(3), op(lucid::Op::NewStruct, 0, point_ty),
                      op(lucid::Op::GetField, 1, point_ty), ret()});
        add_function(module, "enum_eq", lucid::TypeKind::Bool,
                     {op(lucid::Op::MakeEnum, 0, mode_ty), op(lucid::Op::Dup),
                      op(lucid::Op::EqValue, 0, mode_ty), ret()});
        add_function(module, "enum_ne", lucid::TypeKind::Bool,
                     {op(lucid::Op::MakeEnum, 0, mode_ty), op(lucid::Op::MakeEnum, 1, mode_ty),
                      op(lucid::Op::NeValue, 0, mode_ty), ret()});
        add_function(module, "tuple_get", lucid::TypeKind::Int,
                     {push_c(0), push_c(1), op(lucid::Op::MakeTuple, 2, pair_ty),
                      op(lucid::Op::GetTuple, 1, pair_ty), ret()});
        add_function(module, "some_unwrap", lucid::TypeKind::Int,
                     {push_c(4), op(lucid::Op::MakeSome, 0, opt_ty), op(lucid::Op::UnwrapOpt, 0, opt_ty),
                      ret()});
        add_function(module, "none_check", lucid::TypeKind::Bool,
                     {op(lucid::Op::MakeNone, 0, opt_ty), op(lucid::Op::IsNone, 0, opt_ty), ret()});
        add_function(module, "none_unwrap", lucid::TypeKind::Int,
                     {op(lucid::Op::MakeNone, 0, opt_ty), op(lucid::Op::UnwrapOpt, 0, opt_ty), ret()});
        add_function(module, "ok_propagate", lucid::TypeId{static_cast<std::uint16_t>(res_ty)},
                     {push_c(0), op(lucid::Op::MakeOk, 0, res_ty), op(lucid::Op::ReturnIfErr, 0, res_ty),
                      op(lucid::Op::MakeOk, 0, res_ty), ret()});
        add_function(module, "err_propagate", lucid::TypeId{static_cast<std::uint16_t>(res_ty)},
                     {push_c(1), op(lucid::Op::MakeErr, 0, res_ty), op(lucid::Op::ReturnIfErr, 0, res_ty),
                      op(lucid::Op::MakeOk, 0, res_ty), ret()});
        add_function(module, "err_unwrap", lucid::TypeKind::Int,
                     {push_c(5), op(lucid::Op::MakeErr, 0, res_ty), op(lucid::Op::UnwrapOk, 0, res_ty),
                      ret()});
        add_function(module, "nan_eq", lucid::TypeKind::Bool,
                     {push_c(7), push_c(7), op(lucid::Op::NewStruct, 0, vec_ty), op(lucid::Op::Dup),
                      op(lucid::Op::EqValue, 0, vec_ty), ret()});
        add_function(module, "negzero_eq", lucid::TypeKind::Bool,
                     {push_c(8), push_c(9), op(lucid::Op::NewStruct, 0, vec_ty), push_c(9), push_c(9),
                      op(lucid::Op::NewStruct, 0, vec_ty), op(lucid::Op::EqValue, 0, vec_ty), ret()});
        add_function(module, "one_tuple", lucid::TypeId{static_cast<std::uint16_t>(one_ty)},
                     {push_c(0), op(lucid::Op::MakeTuple, 1, one_ty), ret()});
        return module;
    }

    lucid::Value run_ok(const lucid::Module &module, std::uint32_t function, std::uint64_t fuel,
                        std::uint64_t memory = 1u << 20)
    {
        lucid::VmContext context;
        context.module = &module;
        context.max_stack_depth = 8;
        context.memory_limit = memory;
        lucid::VmExecution execution;
        lucid::VmError error;
        CHECK(lucid::vm_start(context, function, {}, execution, error) == LUCID_OK);
        lucid_status status = lucid::vm_run(context, execution, fuel, error);
        if (status != LUCID_OK)
        {
            std::fprintf(stderr, "vm_run failed: %s\n", error.message.c_str());
        }
        CHECK(status == LUCID_OK);
        CHECK(execution.done);
        return execution.result;
    }

    lucid::VmError run_fail(const lucid::Module &module, std::uint32_t function, std::uint64_t fuel,
                            std::uint64_t memory, lucid::VmExecution &execution)
    {
        lucid::VmContext context;
        context.module = &module;
        context.max_stack_depth = 8;
        context.memory_limit = memory;
        lucid::VmError error;
        CHECK(lucid::vm_start(context, function, {}, execution, error) == LUCID_OK);
        lucid_status status = lucid::vm_run(context, execution, fuel, error);
        CHECK(status != LUCID_OK);
        CHECK(error.status == status);
        return error;
    }

    std::int64_t word_int(std::uint64_t word)
    {
        std::int64_t value = 0;
        std::memcpy(&value, &word, sizeof(value));
        return value;
    }

    void test_compiled_structs();
    void test_compiled_tuples();
    void test_compiled_optionals();
    void test_compiled_results();
    void test_abi_manifest_snapshot();
    void test_collections();
    void test_iteration_assert_snapshots();
    void test_classes();
    void test_closures();
    void test_imports_and_handles();
    void test_wait_and_tasks();
    void test_attributes();
    void test_debugger();

} // namespace

int main()
{
    lucid::Module module = test_module();
    std::string verify_error;
    if (!lucid::verify_module(module, lucid::ModuleLimits{}, verify_error))
    {
        std::fprintf(stderr, "verify failed: %s\n", verify_error.c_str());
        return 1;
    }

    lucid::Value point = run_ok(module, 0, 100);
    CHECK(point.type == lucid::TypeId{5});
    CHECK_EQ(point.word_count, 2);
    CHECK_EQ(word_int(point.words[0]), 3);
    CHECK_EQ(word_int(point.words[1]), 4);

    lucid::Value y = run_ok(module, 1, 100);
    CHECK(y.type == lucid::TypeKind::Int);
    CHECK_EQ(y.integer, 4);

    lucid::Value same = run_ok(module, 2, 100);
    CHECK(same.boolean);

    lucid::VmExecution fuel_exec;
    lucid::VmError fuel_error = run_fail(module, 2, 1, 1u << 20, fuel_exec);
    CHECK(fuel_error.status == LUCID_ERR_LIMIT_FUEL);

    lucid::Value different = run_ok(module, 3, 100);
    CHECK(different.boolean);

    lucid::Value second = run_ok(module, 4, 100);
    CHECK_EQ(second.integer, 2);

    lucid::Value unwrapped = run_ok(module, 5, 100);
    CHECK_EQ(unwrapped.integer, 7);

    lucid::Value is_none = run_ok(module, 6, 100);
    CHECK(is_none.boolean);

    lucid::VmExecution trap_exec;
    lucid::VmError none_trap = run_fail(module, 7, 100, 1u << 20, trap_exec);
    CHECK(none_trap.status == LUCID_ERR_TRAP_OPTIONAL);
    CHECK(none_trap.message.find("None") != std::string::npos);

    lucid::Value ok = run_ok(module, 8, 100);
    CHECK_EQ(ok.tag, 1);
    CHECK_EQ(ok.items.size(), 1u);
    CHECK_EQ(ok.items[0].integer, 1);

    lucid::Value err = run_ok(module, 9, 100);
    CHECK(err.type == lucid::TypeId{11});
    CHECK_EQ(err.tag, 0);
    CHECK_EQ(err.items.size(), 1u);
    CHECK_EQ(err.items[0].integer, 2);

    lucid::VmExecution err_exec;
    lucid::VmError err_trap = run_fail(module, 10, 100, 1u << 20, err_exec);
    CHECK(err_trap.status == LUCID_ERR_TRAP_OPTIONAL);
    CHECK(err_trap.message.find("Err") != std::string::npos);

    lucid::Value nan_eq = run_ok(module, 11, 100);
    CHECK(!nan_eq.boolean);

    lucid::Value negzero = run_ok(module, 12, 100);
    CHECK(negzero.boolean);

    std::uint64_t frame_bytes = 64 + 8 * sizeof(lucid::Value);
    lucid::VmExecution memory_exec;
    lucid::VmError memory_error = run_fail(module, 13, 100, frame_bytes, memory_exec);
    CHECK(memory_error.status == LUCID_ERR_LIMIT_MEMORY);
    CHECK(!memory_exec.done);
    CHECK_EQ(memory_exec.budget.used, frame_bytes);

    test_compiled_structs();
    test_compiled_tuples();
    test_compiled_optionals();
    test_compiled_results();
    test_abi_manifest_snapshot();
    test_collections();
    test_iteration_assert_snapshots();
    test_classes();
    test_closures();
    test_imports_and_handles();
    test_wait_and_tasks();
    test_attributes();
    test_debugger();
    std::printf("value_tests passed\n");
    return 0;
}

namespace
{
    lucid::Value run_named(const lucid::Module &module, const char *name)
    {
        std::uint32_t index = test::find_function(module, name);
        lucid::VmContext context;
        context.module = &module;
        context.max_stack_depth = 16;
        context.memory_limit = 1u << 20;
        std::vector<lucid::Value> state;
        state.reserve(module.states.size());
        for (const lucid::StateField &field : module.states)
        {
            state.push_back(lucid::Value::from_constant(module, field.default_value));
        }
        context.state = &state;
        lucid::VmExecution execution;
        lucid::VmError error;
        CHECK(lucid::vm_start(context, index, {}, execution, error) == LUCID_OK);
        lucid_status status = lucid::vm_run(context, execution, 10000, error);
        if (status != LUCID_OK)
        {
            std::fprintf(stderr, "vm_run %s failed: %s\n", name, error.message.c_str());
        }
        CHECK(status == LUCID_OK);
        return execution.result;
    }

    void test_compiled_structs()
    {
        lucid::Diagnostic nine = test::compile_fail(
            "struct Wide\n    Int a\n    Int b\n    Int c\n    Int d\n    Int e\n    Int f\n"
            "    Int g\n    Int h\n    Int i\nend\n");
        CHECK(nine.message.find("8") != std::string::npos);

        lucid::Diagnostic text = test::compile_fail("struct Box\n    String name\nend\n");
        CHECK(text.message.find("String") != std::string::npos);

        lucid::Diagnostic cycle = test::compile_fail(
            "struct A\n    B b\nend\nstruct B\n    A a\nend\n");
        CHECK(cycle.message.find("cycle") != std::string::npos);

        lucid::Diagnostic order = test::compile_fail(
            "enum Mode\n    Idle\n    Running\nend\n"
            "Bool bad()\n    return Mode.Idle < Mode.Running\nend\n");
        CHECK(order.message.find("==") != std::string::npos);

        lucid::Diagnostic cast = test::compile_fail(
            "enum Mode\n    Idle\nend\nBool bad()\n    return Mode.Idle == 0\nend\n");
        CHECK(cast.message.find("incompatible") != std::string::npos);

        test::compile_fail("struct Point\n    Int x\n    Int y\nend\n"
                           "Int bad()\n    Point v = Point(1, 2)\n    v.x = 1\n    return v.x\nend\n");

        test::compile_ok("export struct Vec2\n    Float x\n    Float y\nend\n");
        test::compile_ok("struct Vec2\n    Float x\n    Float y\nend\n");
        test::compile_ok("struct Empty\nend\n");

        lucid::Module module = test::compile_ok(
            "struct Point\n    Int x\n    Int y\nend\n"
            "enum Mode\n    Idle\n    Running\nend\n"
            "state origin: Point = Point(1, 2)\n"
            "state mode: Mode = Mode.Idle\n"
            "Point replace(Point p)\n    p = Point(8, 8)\n    return p\nend\n"
            "Int kept()\n    Point a = Point(1, 2)\n    Point b = a\n    b = Point(9, 9)\n"
            "    Point c = replace(a)\n    return a.x + a.y + c.x\nend\n"
            "Bool same()\n    return Mode.Idle == Mode.Idle\nend\n"
            "Bool different()\n    return Mode.Idle != Mode.Running\nend\n");

        CHECK(lucid::type_form(module, module.states[0].type) == lucid::TypeForm::Struct);
        CHECK(module.states[0].abi_compatible);
        CHECK(module.states[0].serializable);
        CHECK_EQ(module.states[0].default_value.words.size(), 2u);
        CHECK_EQ(word_int(module.states[0].default_value.words[0]), 1);
        CHECK_EQ(word_int(module.states[0].default_value.words[1]), 2);
        CHECK(lucid::type_form(module, module.states[1].type) == lucid::TypeForm::Enum);
        CHECK(!module.states[1].abi_compatible);
        CHECK(module.states[1].serializable);
        CHECK_EQ(module.states[1].default_value.tag, 0);

        std::string verify_error;
        if (!lucid::verify_module(module, lucid::ModuleLimits{}, verify_error))
        {
            std::fprintf(stderr, "struct module verify failed: %s\n", verify_error.c_str());
            std::exit(1);
        }
        CHECK_EQ(run_named(module, "kept").integer, 11);
        CHECK(run_named(module, "same").boolean);
        CHECK(run_named(module, "different").boolean);
    }

    void test_compiled_tuples()
    {
        lucid::Diagnostic mismatch = test::compile_fail(
            "Int bad()\n    Int a = 0\n    Int b = 0\n    a, b = (1,)\n    return a\nend\n");
        CHECK(mismatch.message.find("length") != std::string::npos);

        lucid::Diagnostic compare = test::compile_fail(
            "Bool bad()\n    return (1, 2) == (1,)\nend\n");
        CHECK(compare.message.find("incompatible") != std::string::npos);

        test::compile_fail("Bool bad()\n    return ()\nend\n");

        lucid::Module module = test::compile_ok(
            "state pair: (Int, String,) = (1, \"two\")\n"
            "(Int, String,) replace((Int, String,) p)\n"
            "    p = (8, \"no\")\n"
            "    return p\n"
            "end\n"
            "Int kept()\n"
            "    (Int, String,) a = (1, \"two\")\n"
            "    (Int, String,) b = a\n"
            "    b = (9, \"nine\")\n"
            "    (Int, String,) c = replace(a)\n"
            "    Int x = 0\n"
            "    String s = \"\"\n"
            "    Int y = 0\n"
            "    String t = \"\"\n"
            "    x, s = a\n"
            "    y, t = c\n"
            "    return x + y\n"
            "end\n"
            "String original()\n"
            "    (Int, String,) a = (1, \"two\")\n"
            "    Int n = 0\n"
            "    String s = \"\"\n"
            "    n, s = a\n"
            "    return s\n"
            "end\n"
            "(Int,) one()\n"
            "    (Int,) a = (7,)\n"
            "    (Int,) b = a\n"
            "    return b\n"
            "end\n"
            "Bool same()\n"
            "    return (1, \"two\") == (1, \"two\")\n"
            "end\n");

        CHECK(!module.states[0].abi_compatible);
        CHECK(module.states[0].serializable);
        CHECK_EQ(module.states[0].default_value.items.size(), 2u);
        CHECK_EQ(module.states[0].default_value.items[0].integer, 1);
        CHECK_EQ(module.states[0].default_value.items[1].string, std::string("two"));

        std::string verify_error;
        if (!lucid::verify_module(module, lucid::ModuleLimits{}, verify_error))
        {
            std::fprintf(stderr, "tuple module verify failed: %s\n", verify_error.c_str());
            std::exit(1);
        }
        CHECK_EQ(run_named(module, "kept").integer, 9);
        CHECK_EQ(run_named(module, "original").string, std::string("two"));
        lucid::Value single = run_named(module, "one");
        CHECK(lucid::type_form(module, single.type) == lucid::TypeForm::Tuple);
        CHECK_EQ(single.items.size(), 1u);
        CHECK_EQ(single.items[0].integer, 7);
        CHECK(run_named(module, "same").boolean);
    }

    void test_compiled_optionals()
    {
        lucid::Diagnostic wrapped = test::compile_fail(
            "Int? bad()\n    Int x = 1\n    return x\nend\n");
        CHECK(wrapped.message.find("Int?") != std::string::npos);

        lucid::Diagnostic on_int = test::compile_fail(
            "Bool bad()\n    Int x = 1\n    return x is None\nend\n");
        CHECK(on_int.message.find("optional") != std::string::npos);

        lucid::Diagnostic bang = test::compile_fail(
            "Int bad()\n    Int x = 1\n    return x!\nend\n");
        CHECK(bang.message.find("optional") != std::string::npos);

        lucid::Diagnostic ended = test::compile_fail(
            "Int ended()\n    Int? x = Some(3)\n    Int n = 0\n"
            "    if x is not None\n        n = x\n        x = None\n        n = x\n    end\n"
            "    return n\nend\n");
        CHECK(ended.message.find("Int?") != std::string::npos);

        lucid::Diagnostic reserved = test::compile_fail("Int Some()\n    return 1\nend\n");
        CHECK(reserved.message.find("reserved") != std::string::npos);

        lucid::Module module = test::compile_ok(
            "extern Int tick()\n"
            "state slot: Int? = Some(1)\n"
            "Int present()\n    Int? x = Some(3)\n    if x is not None\n        return x\n    end\n"
            "    return 0\nend\n"
            "Int missing()\n    Int? x = None\n    if x is not None\n        return x\n    end\n"
            "    return 0\nend\n"
            "Int else_arm()\n    Int? x = Some(6)\n    if x is None\n        return 0\n    else\n"
            "        return x\n    end\nend\n"
            "Int chain()\n    Int? x = Some(4)\n    if x is None\n        return 0\n"
            "    elif x > 1\n        return x\n    else\n        return x\n    end\nend\n"
            "Int fine()\n    Int? a = Some(4)\n    return a!\nend\n"
            "export Int boom()\n    Int? a = None\n    return a!\nend\n"
            "export Int after()\n    return 1\nend\n"
            "export Int from_some()\n    Int? a = Some(1)\n    return a ?? tick()\nend\n"
            "export Int from_none()\n    Int? a = None\n    return a ?? tick()\nend\n");

        CHECK(!module.states[0].abi_compatible);
        CHECK(module.states[0].serializable);
        CHECK_EQ(module.states[0].default_value.tag, 1);
        CHECK_EQ(module.states[0].default_value.items.size(), 1u);
        CHECK_EQ(module.states[0].default_value.items[0].integer, 1);

        std::string verify_error;
        if (!lucid::verify_module(module, lucid::ModuleLimits{}, verify_error))
        {
            std::fprintf(stderr, "optional module verify failed: %s\n", verify_error.c_str());
            std::exit(1);
        }
        CHECK_EQ(run_named(module, "present").integer, 3);
        CHECK_EQ(run_named(module, "missing").integer, 0);
        CHECK_EQ(run_named(module, "else_arm").integer, 6);
        CHECK_EQ(run_named(module, "chain").integer, 4);
        CHECK_EQ(run_named(module, "fine").integer, 4);

        int ticks = 0;
        auto tick = [](void *context, const lucid_value *, uint32_t, lucid_value *result,
                       lucid_error *) -> lucid_status {
            ++*static_cast<int *>(context);
            *result = lucid_value_int(5);
            return LUCID_OK;
        };
        std::vector<std::uint8_t> bytes = lucid::write_module(module);
        lucid_runtime *runtime = nullptr;
        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        CHECK(lucid_runtime_create(&runtime, &error) == LUCID_OK);
        lucid_module loaded{0};
        CHECK(lucid_module_load(runtime, bytes.data(), bytes.size(), &loaded, &error) == LUCID_OK);
        lucid_host_import binding{lucid_str_from_cstr("tick"), tick, &ticks};
        lucid_instance instance{0};
        CHECK(lucid_instance_create(runtime, loaded, nullptr, &binding, 1, &instance, &error) ==
              LUCID_OK);

        auto call = [&](const char *name, lucid_value &result) {
            std::memset(&error, 0, sizeof(error));
            lucid_run_outcome outcome = LUCID_RUN_DONE;
            lucid_task task{0};
            result = lucid_value_none();
            return lucid_call(runtime, instance, lucid_str_from_cstr(name), nullptr, 0, 10000,
                              &outcome, &task, &result, &error);
        };
        lucid_value result = lucid_value_none();
        CHECK(call("from_some", result) == LUCID_OK);
        CHECK_EQ(result.as.integer, 1);
        CHECK_EQ(ticks, 0);
        CHECK(call("from_none", result) == LUCID_OK);
        CHECK_EQ(result.as.integer, 5);
        CHECK_EQ(ticks, 1);
        CHECK(call("boom", result) == LUCID_ERR_TRAP_OPTIONAL);
        CHECK(std::strstr(error.message, "None") != nullptr);
        CHECK(call("after", result) == LUCID_ERR_POISONED);
        CHECK(lucid_instance_destroy(runtime, instance, nullptr) == LUCID_OK);
        CHECK(lucid_module_release(runtime, loaded, nullptr) == LUCID_OK);
        lucid_runtime_destroy(runtime);
    }

    void test_compiled_results()
    {
        lucid::Diagnostic bare = test::compile_fail(
            "Int bad()\n    Result<Int, String> value = Err(\"x\")\n    return value?\nend\n");
        CHECK(bare.message.find("Result") != std::string::npos);

        lucid::Diagnostic question = test::compile_fail(
            "Int? bad()\n    Int? value = Some(1)\n    return value?\nend\n");
        CHECK(question.message.find("Result") != std::string::npos);

        lucid::Diagnostic mismatch = test::compile_fail(
            "Result<Int, String> bad()\n    Result<Int, Int> value = Err(1)\n"
            "    Int unwrapped = value?\n    return Ok(unwrapped)\nend\n");
        CHECK(mismatch.message.find("error type") != std::string::npos);

        lucid::Module module = test::compile_ok(
            "state slot: Result<Int, String> = Ok(1)\n"
            "state flag: Int = 0\n"
            "Result<Int, String> fail()\n    return Err(\"nope\")\nend\n"
            "Result<Int, String> succeed()\n    return Ok(3)\nend\n"
            "Result<String, String> propagated()\n"
            "    Int value = fail()?\n"
            "    flag = 1\n"
            "    return Ok(\"ran\")\n"
            "end\n"
            "Result<String, String> kept()\n"
            "    Int value = succeed()?\n"
            "    return Ok(\"yes\")\n"
            "end\n"
            "Int unwrapped()\n"
            "    Result<Int, String> value = Ok(9)\n"
            "    return value!\n"
            "end\n"
            "export Int explode()\n"
            "    Result<Int, String> value = Err(\"x\")\n"
            "    return value!\n"
            "end\n"
            "export Int after()\n    return 1\nend\n"
            "Result<Int, String> divide()\n    return Ok(1 // 0)\nend\n");

        CHECK(!module.states[0].abi_compatible);
        CHECK(!module.states[0].serializable);
        CHECK_EQ(module.states[0].default_value.tag, 1);
        CHECK_EQ(module.states[0].default_value.items[0].integer, 1);

        std::string verify_error;
        if (!lucid::verify_module(module, lucid::ModuleLimits{}, verify_error))
        {
            std::fprintf(stderr, "result module verify failed: %s\n", verify_error.c_str());
            std::exit(1);
        }

        auto run_with_state = [&](const char *name, std::vector<lucid::Value> &state,
                                  lucid::VmError &error) {
            lucid::VmContext context;
            context.module = &module;
            context.max_stack_depth = 16;
            context.memory_limit = 1u << 20;
            context.state = &state;
            lucid::VmExecution execution;
            std::uint32_t index = test::find_function(module, name);
            CHECK(lucid::vm_start(context, index, {}, execution, error) == LUCID_OK);
            lucid_status status = lucid::vm_run(context, execution, 10000, error);
            if (status == LUCID_OK)
            {
                return execution.result;
            }
            return lucid::Value::none();
        };
        std::vector<lucid::Value> state;
        for (const lucid::StateField &field : module.states)
        {
            state.push_back(lucid::Value::from_constant(module, field.default_value));
        }
        lucid::VmError error;
        lucid::Value propagated = run_with_state("propagated", state, error);
        CHECK(error.status == LUCID_OK);
        CHECK(propagated.type == module.functions[test::find_function(module, "propagated")]
                                     .signature.ret);
        CHECK_EQ(propagated.tag, 0);
        CHECK_EQ(propagated.items.size(), 1u);
        CHECK_EQ(propagated.items[0].string, std::string("nope"));
        CHECK_EQ(state[1].integer, 0);

        state[1] = lucid::Value::int_value(0);
        lucid::Value kept = run_with_state("kept", state, error);
        CHECK(error.status == LUCID_OK);
        CHECK_EQ(kept.tag, 1);
        CHECK_EQ(kept.items[0].string, std::string("yes"));
        CHECK_EQ(run_named(module, "unwrapped").integer, 9);

        std::vector<lucid::Value> empty_state = state;
        lucid::VmContext context;
        context.module = &module;
        context.max_stack_depth = 16;
        context.memory_limit = 1u << 20;
        context.state = &empty_state;
        lucid::VmExecution execution;
        lucid::VmError trap;
        CHECK(lucid::vm_start(context, test::find_function(module, "divide"), {}, execution, trap) ==
              LUCID_OK);
        CHECK(lucid::vm_run(context, execution, 10000, trap) == LUCID_ERR_TRAP_DIV_ZERO);

        std::vector<std::uint8_t> bytes = lucid::write_module(module);
        lucid_runtime *runtime = nullptr;
        lucid_error c_error;
        std::memset(&c_error, 0, sizeof(c_error));
        CHECK(lucid_runtime_create(&runtime, &c_error) == LUCID_OK);
        lucid_module loaded{0};
        CHECK(lucid_module_load(runtime, bytes.data(), bytes.size(), &loaded, &c_error) == LUCID_OK);
        lucid_instance instance{0};
        CHECK(lucid_instance_create(runtime, loaded, nullptr, nullptr, 0, &instance, &c_error) ==
              LUCID_OK);
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("explode"), nullptr, 0, 10000,
                         &outcome, &task, &result, &c_error) == LUCID_ERR_TRAP_OPTIONAL);
        CHECK(std::strstr(c_error.message, "Err") != nullptr);
        std::memset(&c_error, 0, sizeof(c_error));
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("after"), nullptr, 0, 10000,
                         &outcome, &task, &result, &c_error) == LUCID_ERR_POISONED);
        CHECK(lucid_instance_destroy(runtime, instance, nullptr) == LUCID_OK);
        CHECK(lucid_module_release(runtime, loaded, nullptr) == LUCID_OK);
        lucid_runtime_destroy(runtime);
    }

    void test_abi_manifest_snapshot()
    {
        lucid::Diagnostic duplicate = test::compile_fail(
            "struct Dup\n    Int x\n    Int x\nend\n");
        CHECK(duplicate.message.find("duplicate") != std::string::npos);
        lucid::Diagnostic empty_enum = test::compile_fail("enum Empty\nend\n");
        CHECK(empty_enum.message.find("at least one") != std::string::npos);
        lucid::Diagnostic enum_export = test::compile_fail(
            "enum Mode\n    Idle\nend\nexport Mode Bad()\n    return Mode.Idle\nend\n");
        CHECK(enum_export.message.find("boundary") != std::string::npos);
        lucid::Diagnostic result_export = test::compile_fail(
            "export Result<Int, String> Bad()\n    return Ok(1)\nend\n");
        CHECK(result_export.message.find("boundary") != std::string::npos);
        lucid::Diagnostic coalesce = test::compile_fail(
            "Result<Int, String> bad(Result<Int, String> value)\n"
            "    return value ?? Ok(1)\n"
            "end\n");
        CHECK(coalesce.message.find("optional") != std::string::npos);

        const char *source =
            "struct Vec3\n"
            "    Float x\n"
            "    Float y\n"
            "    Float z\n"
            "end\n"
            "enum Mode\n"
            "    Idle\n"
            "    Running\n"
            "end\n"
            "state origin: Vec3 = Vec3(1.0, 2.0, 3.0)\n"
            "state mode: Mode = Mode.Idle\n"
            "state slot: Int? = Some(4)\n"
            "state pair: (Int, String,) = (7, \"seven\")\n"
            "state failed: Result<Int, String> = Err(\"no\")\n"
            "export Vec3 Origin()\n"
            "    return Vec3(0.0, 0.0, 0.0)\n"
            "end\n"
            "export Int Take(Vec3 value)\n"
            "    return 1\n"
            "end\n"
            "export None SetRunning()\n"
            "    mode = Mode.Running\n"
            "    return None\n"
            "end\n"
            "export Int ModeRunning()\n"
            "    if mode == Mode.Running\n"
            "        return 1\n"
            "    end\n"
            "    return 0\n"
            "end\n"
            "export Int Probe()\n"
            "    Int? value = slot\n"
            "    if value is not None\n"
            "        return value\n"
            "    end\n"
            "    return 0\n"
            "end\n"
            "export Int PairHead()\n"
            "    Int n = 0\n"
            "    String text = \"\"\n"
            "    n, text = pair\n"
            "    return n\n"
            "end\n";
        lucid::Module module = test::compile_ok(source);
        std::string verify_error;
        CHECK(lucid::verify_module(module, lucid::ModuleLimits{}, verify_error));
        std::vector<std::uint8_t> bytes = lucid::write_module(module);

        lucid_runtime *runtime = nullptr;
        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        CHECK(lucid_runtime_create(&runtime, &error) == LUCID_OK);
        lucid_module loaded{0};
        CHECK(lucid_module_load(runtime, bytes.data(), bytes.size(), &loaded, &error) == LUCID_OK);
        lucid_module_details details;
        std::memset(&details, 0, sizeof(details));
        CHECK(lucid_module_get_info(runtime, loaded, &details, &error) == LUCID_OK);
        CHECK_EQ(details.struct_count, 1u);
        CHECK_EQ(details.enum_count, 1u);
        lucid_type vec3{0};
        CHECK(lucid_module_find_type(runtime, loaded, lucid_str_from_cstr("main.Vec3"), &vec3,
                                     &error) == LUCID_OK);
        lucid_struct_layout layout;
        std::memset(&layout, 0, sizeof(layout));
        CHECK(lucid_type_get_struct_layout(runtime, vec3, &layout, &error) == LUCID_OK);
        CHECK_EQ(layout.word_count, 3u);
        CHECK_EQ(layout.field_count, 3u);
        lucid_struct_field_info field_info;
        std::memset(&field_info, 0, sizeof(field_info));
        CHECK(lucid_type_get_struct_field(runtime, vec3, 0, &field_info, &error) == LUCID_OK);
        CHECK(std::string(field_info.name.data, field_info.name.length) == "x");
        CHECK_EQ(field_info.word_offset, 0u);

        lucid_bytes manifest{nullptr, 0};
        CHECK(lucid_module_manifest_json(runtime, loaded, 0, &manifest, &error) == LUCID_OK);
        std::string json(manifest.data, manifest.data + manifest.length);
        CHECK(json.find("\"name\":\"main.Vec3\"") != std::string::npos);
        CHECK(json.find("\"name\":\"main.Mode\"") != std::string::npos);
        CHECK(json.find("\"member\":\"Idle\"") != std::string::npos);
        CHECK(json.find("\"kind\":\"struct\"") != std::string::npos);
        lucid_bytes_release(runtime, &manifest);

        lucid_instance instance{0};
        CHECK(lucid_instance_create(runtime, loaded, nullptr, nullptr, 0, &instance, &error) ==
              LUCID_OK);
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("Origin"), nullptr, 0, 10000,
                         &outcome, &task, &result, &error) == LUCID_OK);
        CHECK(result.kind == LUCID_VALUE_STRUCT);
        CHECK_EQ(result.as.structure.word_count, 3u);
        CHECK_EQ(result.as.structure.words[0], 0u);

        lucid_value bad = lucid_value_struct(result.as.structure);
        bad.as.structure.word_count = 2;
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("Take"), &bad, 1, 10000, &outcome,
                         &task, &result, &error) == LUCID_ERR_TYPE_MISMATCH);
        CHECK(std::strstr(error.message, "word count") != nullptr);

        lucid_value state = lucid_value_none();
        CHECK(lucid_instance_get_state(runtime, instance, lucid_str_from_cstr("origin"), &state,
                                       &error) == LUCID_OK);
        CHECK(state.kind == LUCID_VALUE_STRUCT);
        double first = 0.0;
        std::memcpy(&first, &state.as.structure.words[0], 8);
        CHECK(first == 1.0);
        CHECK(lucid_instance_get_state(runtime, instance, lucid_str_from_cstr("mode"), &state,
                                       &error) == LUCID_ERR_UNSUPPORTED_TYPE);

        double replacement[3] = {4.0, 5.0, 6.0};
        lucid_struct_value edited{};
        edited.type = vec3;
        edited.word_count = 3;
        for (int i = 0; i < 3; ++i)
        {
            std::memcpy(&edited.words[i], &replacement[i], 8);
        }
        lucid_value edited_value = lucid_value_struct(edited);
        CHECK(lucid_instance_set_state(runtime, instance, lucid_str_from_cstr("origin"),
                                       &edited_value, &error) == LUCID_OK);
        CHECK(lucid_instance_get_state(runtime, instance, lucid_str_from_cstr("origin"), &state,
                                       &error) == LUCID_OK);
        double stored = 0.0;
        std::memcpy(&stored, &state.as.structure.words[2], 8);
        CHECK(stored == 6.0);

        double back[3] = {1.0, 2.0, 3.0};
        lucid_struct_value restored_words{};
        restored_words.type = vec3;
        restored_words.word_count = 3;
        for (int i = 0; i < 3; ++i)
        {
            std::memcpy(&restored_words.words[i], &back[i], 8);
        }
        lucid_value back_value = lucid_value_struct(restored_words);
        CHECK(lucid_instance_set_state(runtime, instance, lucid_str_from_cstr("origin"), &back_value,
                                       &error) == LUCID_OK);

        std::memset(&error, 0, sizeof(error));
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("SetRunning"), nullptr, 0, 10000,
                         &outcome, &task, &result, &error) == LUCID_OK);
        lucid_snapshot snap{0};
        CHECK(lucid_snapshot_take(runtime, instance, &snap, nullptr, &error) == LUCID_OK);
        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(runtime, snap, &encoded, &error) == LUCID_OK);
        lucid_snapshot decoded{0};
        CHECK(lucid_snapshot_decode(runtime, encoded.data, encoded.length, &decoded, &error) ==
              LUCID_OK);
        lucid_instance fresh{0};
        CHECK(lucid_instance_create(runtime, loaded, nullptr, nullptr, 0, &fresh, &error) ==
              LUCID_OK);
        lucid_restore_report report{0};
        CHECK(lucid_instance_restore(runtime, fresh, decoded, 0, &report, &error) == LUCID_OK);
        uint32_t entries = 0;
        CHECK(lucid_restore_report_count(runtime, report, &entries, &error) == LUCID_OK);
        bool saw_result = false;
        for (uint32_t i = 0; i < entries; ++i)
        {
            lucid_restore_entry entry;
            CHECK(lucid_restore_report_info(runtime, report, i, &entry, &error) == LUCID_OK);
            std::string name(entry.field_name.data, entry.field_name.length);
            if (name == "main.failed")
            {
                saw_result = true;
                CHECK(entry.outcome == LUCID_RESTORE_NOT_SERIALIZABLE);
            }
            else
            {
                CHECK(entry.outcome == LUCID_RESTORE_RESTORED);
            }
        }
        CHECK(saw_result);
        CHECK(lucid_call(runtime, fresh, lucid_str_from_cstr("ModeRunning"), nullptr, 0, 10000,
                         &outcome, &task, &result, &error) == LUCID_OK);
        CHECK_EQ(result.as.integer, 1);
        CHECK(lucid_call(runtime, fresh, lucid_str_from_cstr("Probe"), nullptr, 0, 10000, &outcome,
                         &task, &result, &error) == LUCID_OK);
        CHECK_EQ(result.as.integer, 4);
        CHECK(lucid_call(runtime, fresh, lucid_str_from_cstr("PairHead"), nullptr, 0, 10000,
                         &outcome, &task, &result, &error) == LUCID_OK);
        CHECK_EQ(result.as.integer, 7);
        CHECK(lucid_instance_get_state(runtime, fresh, lucid_str_from_cstr("origin"), &state,
                                       &error) == LUCID_OK);
        double restored_number = 0.0;
        std::memcpy(&restored_number, &state.as.structure.words[0], 8);
        CHECK(restored_number == 1.0);

        lucid_bytes_release(runtime, &encoded);
        CHECK(lucid_instance_destroy(runtime, fresh, nullptr) == LUCID_OK);
        CHECK(lucid_instance_destroy(runtime, instance, nullptr) == LUCID_OK);
        CHECK(lucid_module_release(runtime, loaded, nullptr) == LUCID_OK);
        lucid_runtime_destroy(runtime);
    }

    void test_collections()
    {
        lucid::Diagnostic bad_export = test::compile_fail(
            "export Array<Int> Bad()\n    return [1]\nend\n");
        CHECK(bad_export.message.find("boundary") != std::string::npos);
        lucid::Diagnostic bad_key = test::compile_fail(
            "Map<Array<Int>, Int> bad()\n    return Map()\nend\n");
        CHECK(bad_key.message.find("map keys") != std::string::npos);

        lucid::Module module = test::compile_ok(
            "Int shared()\n"
            "    Array<Int> a = [1]\n"
            "    Array<Int> b = a\n"
            "    b.push(2)\n"
            "    return a[1]\n"
            "end\n"
            "Int total()\n"
            "    Array<Int> xs = [1, 2, 3]\n"
            "    Int sum = 0\n"
            "    for x in xs do\n"
            "        sum = sum + x\n"
            "    end\n"
            "    return sum\n"
            "end\n"
            "Int replaced()\n"
            "    Array<Int> xs = [4, 5]\n"
            "    xs[0] = 9\n"
            "    return xs[0] + #xs\n"
            "end\n"
            "Int boom()\n"
            "    Array<Int> xs = [1]\n"
            "    return xs[3]\n"
            "end\n"
            "Int present()\n"
            "    Map<String, Int> values = Map()\n"
            "    values[\"a\"] = 3\n"
            "    return values[\"a\"]\n"
            "end\n"
            "Int missing()\n"
            "    Map<String, Int> values = Map()\n"
            "    return values[\"nope\"]\n"
            "end\n"
            "Int absent()\n"
            "    Map<String, Int> values = Map()\n"
            "    Int? value = values.get(\"a\")\n"
            "    if value is None\n"
            "        return 1\n"
            "    end\n"
            "    return 0\n"
            "end\n"
            "Int grow()\n"
            "    Array<Int> xs = []\n"
            "    Int i = 0\n"
            "    while i < 100 do\n"
            "        xs.push(i)\n"
            "        i = i + 1\n"
            "    end\n"
            "    return #xs\n"
            "end\n"
            "Bool same()\n"
            "    return [1, 2] == [1, 2]\n"
            "end\n");
        std::string verify_error;
        CHECK(lucid::verify_module(module, lucid::ModuleLimits{}, verify_error));
        auto run = [&](const char *name) {
            lucid::VmContext context;
            context.module = &module;
            context.max_stack_depth = 8;
            context.memory_limit = 1u << 20;
            lucid::VmExecution execution;
            lucid::VmError error;
            CHECK(lucid::vm_start(context, test::find_function(module, name), {}, execution,
                                  error) == LUCID_OK);
            CHECK(lucid::vm_run(context, execution, 100000, error) == LUCID_OK);
            return execution.result.integer;
        };
        CHECK_EQ(run("shared"), 2);
        CHECK_EQ(run("total"), 6);
        CHECK_EQ(run("replaced"), 11);
        CHECK_EQ(run("present"), 3);
        CHECK_EQ(run("absent"), 1);
        {
            lucid::VmContext context;
            context.module = &module;
            context.max_stack_depth = 8;
            context.memory_limit = 1u << 20;
            lucid::VmExecution execution;
            lucid::VmError error;
            CHECK(lucid::vm_start(context, test::find_function(module, "same"), {}, execution,
                                  error) == LUCID_OK);
            CHECK(lucid::vm_run(context, execution, 100000, error) == LUCID_OK);
            CHECK(execution.result.boolean);
        }

        lucid::VmContext context;
        context.module = &module;
        context.max_stack_depth = 8;
        context.memory_limit = 1u << 20;
        lucid::VmExecution execution;
        lucid::VmError error;
        CHECK(lucid::vm_start(context, test::find_function(module, "boom"), {}, execution, error) ==
              LUCID_OK);
        CHECK(lucid::vm_run(context, execution, 10000, error) == LUCID_ERR_TRAP_INDEX);
        execution = lucid::VmExecution{};
        error = lucid::VmError{};
        CHECK(lucid::vm_start(context, test::find_function(module, "missing"), {}, execution,
                              error) == LUCID_OK);
        CHECK(lucid::vm_run(context, execution, 10000, error) == LUCID_ERR_TRAP_MISSING_KEY);

        const lucid::Function &grow = module.functions[test::find_function(module, "grow")];
        std::uint64_t frame = 64 + static_cast<std::uint64_t>(grow.locals.size()) * sizeof(lucid::Value) +
                              8 * sizeof(lucid::Value);
        context.memory_limit = frame;
        execution = lucid::VmExecution{};
        error = lucid::VmError{};
        lucid_status started =
            lucid::vm_start(context, test::find_function(module, "grow"), {}, execution, error);
        if (started == LUCID_OK)
        {
            CHECK(lucid::vm_run(context, execution, 100000, error) == LUCID_ERR_LIMIT_MEMORY);
        }
        else
        {
            CHECK(started == LUCID_ERR_LIMIT_MEMORY);
        }
    }

    void test_iteration_assert_snapshots()
    {
        lucid::Diagnostic bad_assert = test::compile_fail(
            "Int bad()\n    assert 1\n    return 0\nend\n");
        CHECK(bad_assert.message.find("Bool") != std::string::npos);

        lucid::Module module = test::compile_ok(
            "Int ranged()\n"
            "    Int sum = 0\n"
            "    for i in range(4)\n"
            "        sum = sum + i\n"
            "    end\n"
            "    return sum\n"
            "end\n"
            "Int window()\n"
            "    Int sum = 0\n"
            "    for i in range(2, 5)\n"
            "        sum = sum + i\n"
            "    end\n"
            "    return sum\n"
            "end\n"
            "Int letters()\n"
            "    String text = \"ab\"\n"
            "    Int count = 0\n"
            "    for ch in text\n"
            "        count = count + #ch\n"
            "    end\n"
            "    return count + #text\n"
            "end\n"
            "String first()\n"
            "    return \"hi\"[0]\n"
            "end\n"
            "Int counted()\n"
            "    Array<Int> xs = [3, 4]\n"
            "    Int sum = 0\n"
            "    for i, value in enumerate(xs)\n"
            "        sum = sum + i + value\n"
            "    end\n"
            "    return sum\n"
            "end\n"
            "Int checked()\n"
            "    assert True\n"
            "    assert 1 == 1, \"nope\"\n"
            "    return 1\n"
            "end\n"
            "Int failed()\n"
            "    assert False, \"boom\"\n"
            "    return 0\n"
            "end\n"
            "String bad_index()\n"
            "    return \"hi\"[4]\n"
            "end\n"
            "state nums: Array<Int> = [1, 2]\n"
            "state scores: Map<String, Int> = Map()\n"
            "export None Fill()\n"
            "    scores[\"a\"] = 7\n"
            "    nums.push(3)\n"
            "    return None\n"
            "end\n"
            "export Int NumAt(Int i)\n"
            "    return nums[i]\n"
            "end\n"
            "export Int Score()\n"
            "    return scores[\"a\"]\n"
            "end\n");
        std::string verify_error;
        CHECK(lucid::verify_module(module, lucid::ModuleLimits{}, verify_error));
        auto integer = [&](const char *name) {
            lucid::VmContext context;
            context.module = &module;
            context.max_stack_depth = 8;
            context.memory_limit = 1u << 20;
            lucid::VmExecution execution;
            lucid::VmError error;
            CHECK(lucid::vm_start(context, test::find_function(module, name), {}, execution,
                                  error) == LUCID_OK);
            CHECK(lucid::vm_run(context, execution, 100000, error) == LUCID_OK);
            return execution.result;
        };
        CHECK_EQ(integer("ranged").integer, 6);
        CHECK_EQ(integer("window").integer, 9);
        CHECK_EQ(integer("letters").integer, 4);
        CHECK(integer("first").string == "h");
        CHECK_EQ(integer("counted").integer, 8);
        CHECK_EQ(integer("checked").integer, 1);

        lucid::VmContext context;
        context.module = &module;
        context.max_stack_depth = 8;
        context.memory_limit = 1u << 20;
        lucid::VmExecution execution;
        lucid::VmError error;
        CHECK(lucid::vm_start(context, test::find_function(module, "failed"), {}, execution,
                              error) == LUCID_OK);
        CHECK(lucid::vm_run(context, execution, 10000, error) == LUCID_ERR_TRAP_ASSERT);
        CHECK(error.message.find("boom") != std::string::npos);
        execution = lucid::VmExecution{};
        error = lucid::VmError{};
        CHECK(lucid::vm_start(context, test::find_function(module, "bad_index"), {}, execution,
                              error) == LUCID_OK);
        CHECK(lucid::vm_run(context, execution, 10000, error) == LUCID_ERR_TRAP_INDEX);

        std::vector<std::uint8_t> bytes = lucid::write_module(module);
        lucid_runtime *runtime = nullptr;
        lucid_error c_error;
        std::memset(&c_error, 0, sizeof(c_error));
        CHECK(lucid_runtime_create(&runtime, &c_error) == LUCID_OK);
        lucid_module loaded{0};
        CHECK(lucid_module_load(runtime, bytes.data(), bytes.size(), &loaded, &c_error) == LUCID_OK);
        lucid_instance instance{0};
        CHECK(lucid_instance_create(runtime, loaded, nullptr, nullptr, 0, &instance, &c_error) ==
              LUCID_OK);
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("Fill"), nullptr, 0, 10000,
                         &outcome, &task, &result, &c_error) == LUCID_OK);
        lucid_snapshot snap{0};
        CHECK(lucid_snapshot_take(runtime, instance, &snap, nullptr, &c_error) == LUCID_OK);
        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(runtime, snap, &encoded, &c_error) == LUCID_OK);
        lucid_snapshot decoded{0};
        CHECK(lucid_snapshot_decode(runtime, encoded.data, encoded.length, &decoded, &c_error) ==
              LUCID_OK);
        lucid_instance fresh{0};
        CHECK(lucid_instance_create(runtime, loaded, nullptr, nullptr, 0, &fresh, &c_error) ==
              LUCID_OK);
        lucid_restore_report report{0};
        CHECK(lucid_instance_restore(runtime, fresh, decoded, 0, &report, &c_error) == LUCID_OK);
        CHECK(lucid_call(runtime, fresh, lucid_str_from_cstr("NumAt"), nullptr, 0, 10000, &outcome,
                         &task, &result, &c_error) != LUCID_OK);
        lucid_value index = lucid_value_int(2);
        CHECK(lucid_call(runtime, fresh, lucid_str_from_cstr("NumAt"), &index, 1, 10000, &outcome,
                         &task, &result, &c_error) == LUCID_OK);
        CHECK_EQ(result.as.integer, 3);
        CHECK(lucid_call(runtime, fresh, lucid_str_from_cstr("Score"), nullptr, 0, 10000, &outcome,
                         &task, &result, &c_error) == LUCID_OK);
        CHECK_EQ(result.as.integer, 7);
        lucid_bytes_release(runtime, &encoded);
        CHECK(lucid_instance_destroy(runtime, fresh, nullptr) == LUCID_OK);
        CHECK(lucid_instance_destroy(runtime, instance, nullptr) == LUCID_OK);
        CHECK(lucid_module_release(runtime, loaded, nullptr) == LUCID_OK);
        lucid_runtime_destroy(runtime);
    }

    void test_classes()
    {
        lucid::Diagnostic early = test::compile_fail(
            "class Counter\n"
            "    Int value = 0\n"
            "    Void init(Int start = 0)\n"
            "        self.value = start\n"
            "    end\n"
            "end\n"
            "class Child(Counter)\n"
            "    Void init()\n"
            "        self.value = 1\n"
            "        super().init(0)\n"
            "    end\n"
            "end\n");
        CHECK(early.message.find("before using self") != std::string::npos);
        lucid::Diagnostic missing = test::compile_fail(
            "class Counter\n"
            "    Int value = 0\n"
            "    Void init(Int start = 0)\n"
            "        self.value = start\n"
            "    end\n"
            "end\n"
            "class Child(Counter)\n"
            "    Void init()\n"
            "        pass\n"
            "    end\n"
            "end\n");
        CHECK(missing.message.find("super().init") != std::string::npos);
        lucid::Diagnostic signature = test::compile_fail(
            "class Counter\n"
            "    Int value = 0\n"
            "    Int bump()\n"
            "        return self.value\n"
            "    end\n"
            "end\n"
            "class Child(Counter)\n"
            "    Int bump(Int extra)\n"
            "        return extra\n"
            "    end\n"
            "end\n");
        CHECK(signature.message.find("signature") != std::string::npos);
        lucid::Diagnostic priv = test::compile_fail(
            "class Counter\n"
            "    Int value = 0\n"
            "end\n"
            "Int peek()\n"
            "    Counter c = Counter()\n"
            "    return c.value\n"
            "end\n");
        CHECK(priv.message.find("private") != std::string::npos);

        std::string fields;
        for (int i = 0; i < 24; ++i)
        {
            fields += "    Int f" + std::to_string(i) + " = 0\n";
        }
        lucid::Module module = test::compile_ok(
            "class Counter\n"
            "    Int value = 0\n"
            "    Int step = 1\n"
            "    Void init(Int start = 0)\n"
            "        self.value = start\n"
            "    end\n"
            "    Int bump()\n"
            "        self.value = self.value + self.step\n"
            "        return self.value\n"
            "    end\n"
            "end\n"
            "class NamedCounter(Counter)\n"
            "    String name = \"\"\n"
            "    Void init(String name, Int start = 0)\n"
            "        super().init(start)\n"
            "        self.name = name\n"
            "    end\n"
            "    Int bump()\n"
            "        return super().bump() + 100\n"
            "    end\n"
            "    String label()\n"
            "        return self.name\n"
            "    end\n"
            "end\n"
            "class Plain(Counter)\n"
            "end\n"
            "export Int Bump()\n"
            "    Counter c = Counter()\n"
            "    return c.bump() + c.bump()\n"
            "end\n"
            "export Int Started()\n"
            "    Counter c = Counter(4)\n"
            "    return c.bump()\n"
            "end\n"
            "export Int Named()\n"
            "    NamedCounter c = NamedCounter(\"ada\", 4)\n"
            "    return c.bump()\n"
            "end\n"
            "export Int Dynamic()\n"
            "    Counter c = NamedCounter(\"ada\", 1)\n"
            "    return c.bump()\n"
            "end\n"
            "export Int Inherited()\n"
            "    Plain c = Plain(5)\n"
            "    return c.bump()\n"
            "end\n"
            "export String Label()\n"
            "    NamedCounter c = NamedCounter(\"ada\")\n"
            "    return c.label()\n"
            "end\n"
            "class Node\n" +
            fields +
            "    Node? next = None\n"
            "    Void link(Node other)\n"
            "        self.next = Some(other)\n"
            "    end\n"
            "end\n"
            "Void make()\n"
            "    Node a = Node()\n"
            "    Node b = Node()\n"
            "    a.link(b)\n"
            "    b.link(a)\n"
            "end\n"
            "export Int Collect()\n"
            "    make()\n"
            "    Node c = Node()\n"
            "    return 1\n"
            "end\n"
            "export Int Hold()\n"
            "    Node a = Node()\n"
            "    Node b = Node()\n"
            "    a.link(b)\n"
            "    b.link(a)\n"
            "    Node c = Node()\n"
            "    return 1\n"
            "end\n");
        std::string verify_error;
        CHECK(lucid::verify_module(module, lucid::ModuleLimits{}, verify_error));
        auto run_int = [&](const char *name, std::uint64_t limit) {
            lucid::VmContext context;
            context.module = &module;
            context.max_stack_depth = 8;
            context.memory_limit = limit;
            lucid::VmExecution execution;
            lucid::VmError error;
            lucid_status started =
                lucid::vm_start(context, test::find_function(module, name), {}, execution, error);
            if (started != LUCID_OK)
            {
                return started;
            }
            return lucid::vm_run(context, execution, 1000000, error);
        };
        CHECK(run_int("Bump", 1u << 20) == LUCID_OK);
        lucid::VmContext context;
        context.module = &module;
        context.max_stack_depth = 8;
        context.memory_limit = 1u << 20;
        auto call = [&](const char *name) {
            lucid::VmExecution execution;
            lucid::VmError error;
            CHECK(lucid::vm_start(context, test::find_function(module, name), {}, execution,
                                  error) == LUCID_OK);
            CHECK(lucid::vm_run(context, execution, 1000000, error) == LUCID_OK);
            return execution.result;
        };
        CHECK_EQ(call("Bump").integer, 3);
        CHECK_EQ(call("Started").integer, 5);
        CHECK_EQ(call("Named").integer, 105);
        CHECK_EQ(call("Dynamic").integer, 102);
        CHECK_EQ(call("Inherited").integer, 6);
        CHECK(call("Label").string == "ada");

        auto frame_bytes = [](const lucid::Function &fn) {
            return 64 + static_cast<std::uint64_t>(fn.locals.size()) * sizeof(lucid::Value) +
                   8 * sizeof(lucid::Value);
        };
        const lucid::Function &collect = module.functions[test::find_function(module, "Collect")];
        const lucid::Function &make = module.functions[test::find_function(module, "make")];
        const lucid::Function &link = module.functions[test::find_function(module, "Node.link")];
        const lucid::Function &hold = module.functions[test::find_function(module, "Hold")];
        std::size_t node_fields = 0;
        for (const lucid::ModuleType &desc : module.types)
        {
            if (desc.form == lucid::TypeForm::Class && desc.name == "Node")
            {
                node_fields = desc.fields.size();
            }
        }
        std::uint64_t object_bytes = lucid::class_object_bytes(node_fields);
        std::uint64_t some_bytes = sizeof(lucid::Value);
        CHECK(frame_bytes(make) + frame_bytes(link) + some_bytes < object_bytes);
        std::uint64_t collect_limit = frame_bytes(collect) + 3 * object_bytes - 1;
        CHECK(run_int("Collect", collect_limit) == LUCID_OK);
        std::uint64_t hold_limit = frame_bytes(hold) + 3 * object_bytes - 1;
        CHECK(run_int("Hold", hold_limit) == LUCID_ERR_LIMIT_MEMORY);
    }

    void test_closures()
    {
        lucid::Diagnostic bare = test::compile_fail(
            "export Int Bad()\n"
            "    return (lambda x: x)(1)\n"
            "end\n");
        CHECK(bare.message.find("function type") != std::string::npos);

        std::string fields;
        for (int i = 0; i < 64; ++i)
        {
            fields += "    Int f" + std::to_string(i) + " = 0\n";
        }
        std::string locals;
        std::string sum = "n";
        for (int i = 0; i < 48; ++i)
        {
            locals += "    Int a" + std::to_string(i) + " = 1\n";
            sum += " + a" + std::to_string(i);
        }
        std::string source =
            "Int id(Int n)\n"
            "    return n\n"
            "end\n"
            "export Int Apply()\n"
            "    (Int) -> Int f = id\n"
            "    return f(4)\n"
            "end\n"
            "export Int Adder()\n"
            "    (Int, Int) -> Int add = lambda x, y: x + y\n"
            "    return add(2, 3)\n"
            "end\n"
            "export Int Capture()\n"
            "    Int box = 1\n"
            "    (Int) -> Int inc = lambda n: box + n\n"
            "    box = 10\n"
            "    return inc(1)\n"
            "end\n"
            "(Int) -> Int make()\n"
            "    Int x = 3\n"
            "    (Int) -> Int f = lambda n: n + x\n"
            "    return f\n"
            "end\n"
            "export Int Escape()\n"
            "    (Int) -> Int f = make()\n"
            "    return f(4)\n"
            "end\n"
            "export Int Loop()\n"
            "    Array<() -> Int> fs = []\n"
            "    for n in range(3) do\n"
            "        fs.push(lambda: n)\n"
            "    end\n"
            "    return fs[0]() + fs[1]() + fs[2]()\n"
            "end\n"
            "(Int) -> Int saved\n"
            "export Int Save()\n"
            "    saved = lambda n: n + 1\n"
            "    return 1\n"
            "end\n"
            "export Int Again()\n"
            "    return saved(4)\n"
            "end\n"
            "class Fat\n" +
            fields +
            "end\n"
            "Void spill()\n" +
            locals +
            "    (Int) -> Int f = lambda n: " + sum + "\n"
            "end\n"
            "(Int) -> Int keep()\n" +
            locals +
            "    return lambda n: " + sum + "\n"
            "end\n"
            "export Int Collect()\n"
            "    spill()\n"
            "    Fat()\n"
            "    return 1\n"
            "end\n"
            "export Int Hold()\n"
            "    (Int) -> Int kept = keep()\n"
            "    Fat()\n"
            "    return kept(0)\n"
            "end\n";
        lucid::Module module = test::compile_ok(source);
        std::string verify_error;
        CHECK(lucid::verify_module(module, lucid::ModuleLimits{}, verify_error));
        lucid::Module loaded = test::load_ok(lucid::write_module(module));
        CHECK(lucid::verify_module(loaded, lucid::ModuleLimits{}, verify_error));

        auto call = [](const lucid::Module &mod, const char *name) {
            lucid::VmContext context;
            context.module = &mod;
            context.max_stack_depth = 16;
            context.memory_limit = 1u << 20;
            lucid::VmExecution execution;
            lucid::VmError error;
            CHECK(lucid::vm_start(context, test::find_function(mod, name), {}, execution, error) ==
                  LUCID_OK);
            CHECK(lucid::vm_run(context, execution, 1000000, error) == LUCID_OK);
            return execution.result;
        };
        CHECK_EQ(call(module, "Apply").integer, 4);
        CHECK_EQ(call(module, "Adder").integer, 5);
        CHECK_EQ(call(module, "Capture").integer, 11);
        CHECK_EQ(call(module, "Escape").integer, 7);
        CHECK_EQ(call(module, "Loop").integer, 3);
        CHECK_EQ(call(loaded, "Loop").integer, 3);
        CHECK_EQ(call(loaded, "Escape").integer, 7);

        std::vector<lucid::Value> state(module.states.size());
        for (std::size_t i = 0; i < module.states.size(); ++i)
        {
            state[i] = lucid::Value::from_constant(module, module.states[i].default_value);
        }
        lucid::GcHeap heap;
        auto persisted = [&](const char *name) {
            lucid::VmContext context;
            context.module = &module;
            context.state = &state;
            context.heap = &heap;
            context.max_stack_depth = 16;
            context.memory_limit = 1u << 20;
            context.base_memory =
                static_cast<std::uint64_t>(state.size()) * sizeof(lucid::Value);
            lucid::VmExecution execution;
            lucid::VmError error;
            CHECK(lucid::vm_start(context, test::find_function(module, name), {}, execution,
                                  error) == LUCID_OK);
            CHECK(lucid::vm_run(context, execution, 1000000, error) == LUCID_OK);
            return execution.result;
        };
        CHECK_EQ(persisted("Save").integer, 1);
        CHECK_EQ(persisted("Again").integer, 5);

        auto frame_bytes = [](const lucid::Function &fn) {
            return 64 + static_cast<std::uint64_t>(fn.locals.size()) * sizeof(lucid::Value) +
                   8 * sizeof(lucid::Value);
        };
        const lucid::Function &collect = module.functions[test::find_function(module, "Collect")];
        const lucid::Function &spill = module.functions[test::find_function(module, "spill")];
        const lucid::Function &keep = module.functions[test::find_function(module, "keep")];
        const lucid::Function &hold = module.functions[test::find_function(module, "Hold")];
        std::size_t fat_fields = 0;
        std::size_t captures = 0;
        for (const lucid::ModuleType &desc : module.types)
        {
            if (desc.form == lucid::TypeForm::Class && desc.name == "Fat")
            {
                fat_fields = desc.fields.size();
            }
        }
        for (const lucid::Function &fn : module.functions)
        {
            if (fn.name.rfind("lambda@", 0) == 0 && fn.capture_from.size() > captures)
            {
                captures = fn.capture_from.size();
            }
        }
        std::uint64_t retained = static_cast<std::uint64_t>(captures) * lucid::cell_object_bytes() +
                                 lucid::closure_object_bytes(captures);
        std::uint64_t fat_bytes = lucid::class_object_bytes(fat_fields);
        CHECK(frame_bytes(spill) < fat_bytes);
        CHECK(frame_bytes(keep) < fat_bytes);
        CHECK(retained > frame_bytes(spill));
        auto run_limit = [&](const char *name, std::uint64_t limit) {
            lucid::VmContext context;
            context.module = &module;
            context.max_stack_depth = 16;
            context.memory_limit = limit;
            lucid::VmExecution execution;
            lucid::VmError error;
            lucid_status started =
                lucid::vm_start(context, test::find_function(module, name), {}, execution, error);
            if (started != LUCID_OK)
            {
                return started;
            }
            return lucid::vm_run(context, execution, 1000000, error);
        };
        std::uint64_t collect_limit = frame_bytes(collect) + retained + fat_bytes - 1;
        CHECK(run_limit("Collect", collect_limit) == LUCID_OK);
        std::uint64_t hold_limit = frame_bytes(hold) + retained + fat_bytes - 1;
        CHECK(run_limit("Hold", hold_limit) == LUCID_ERR_LIMIT_MEMORY);
    }

    lucid::Module compile_with(const std::string &source, const lucid::CompileOptions &options,
                               const std::string &module_name = "main")
    {
        lucid::CompileResult result =
            lucid::compile_source(source, module_name, module_name + ".luc", options);
        if (!result.ok)
        {
            std::fprintf(stderr, "compile failed at %u:%u: %s\n", result.diagnostic.line,
                         result.diagnostic.column, result.diagnostic.message.c_str());
            std::exit(1);
        }
        return std::move(result.module);
    }

    lucid::Value call_module(const lucid::Module &module, const std::string &name,
                             const std::vector<lucid::Value> &args,
                             lucid::VmCallbacks callbacks = {})
    {
        std::vector<lucid::Value> state(module.states.size());
        for (std::size_t i = 0; i < module.states.size(); ++i)
        {
            state[i] = lucid::Value::from_constant(module, module.states[i].default_value);
        }
        lucid::VmContext context;
        context.module = &module;
        context.state = state.empty() ? nullptr : &state;
        context.callbacks = callbacks;
        context.max_stack_depth = 16;
        context.memory_limit = 1u << 20;
        context.base_memory = static_cast<std::uint64_t>(state.size()) * sizeof(lucid::Value);
        lucid::VmExecution execution;
        lucid::VmError error;
        lucid_status started =
            lucid::vm_start(context, test::find_function(module, name), args, execution, error);
        if (started != LUCID_OK)
        {
            std::fprintf(stderr, "vm_start %s failed: %s\n", name.c_str(), error.message.c_str());
            std::exit(1);
        }
        lucid_status status = lucid::vm_run(context, execution, 1000000, error);
        if (status != LUCID_OK)
        {
            std::fprintf(stderr, "vm_run %s failed: %s\n", name.c_str(), error.message.c_str());
            std::exit(1);
        }
        return execution.result;
    }

    void require_status(lucid_status actual, lucid_status expected, const lucid_error &error)
    {
        if (actual != expected)
        {
            std::fprintf(stderr, "status %d expected %d (%s)\n", static_cast<int>(actual),
                         static_cast<int>(expected), error.message);
            std::exit(1);
        }
    }

    void test_imports_and_handles()
    {
        const std::string util =
            "export Int Twice(Int n)\n"
            "    return n * 2\n"
            "end\n"
            "Int hits\n"
            "export Void Bump()\n"
            "    hits = hits + 1\n"
            "    return None\n"
            "end\n"
            "Int hidden(Int n)\n"
            "    return n\n"
            "end\n"
            "export class Counter\n"
            "    Int n = 0\n"
            "    Int add(Int x)\n"
            "        self.n = self.n + x\n"
            "        return self.n\n"
            "    end\n"
            "end\n"
            "export enum Mode\n"
            "    Idle\n"
            "    Ready\n"
            "end\n"
            "extern Void hostWrite(Int n)\n"
            "export Int Ping(Int n)\n"
            "    hostWrite(n)\n"
            "    return n\n"
            "end\n";
        lucid::CompileOptions options;
        options.bundled_sources.emplace("util", util);
        const std::string root =
            "import util\n"
            "Int attempts = 0\n"
            "export Int Go(Int n)\n"
            "    util.Bump()\n"
            "    util.Counter box = util.Counter()\n"
            "    Int added = box.add(n)\n"
            "    util.Mode mode = util.Mode.Ready\n"
            "    if mode == util.Mode.Idle then\n"
            "        return 0\n"
            "    end\n"
            "    attempts = util.Twice(n) + added + util.state.hits\n"
            "    return attempts\n"
            "end\n";
        lucid::Module module = compile_with(root, options);
        CHECK(module.exports.size() == 1);
        CHECK(module.exports[0].name == "Go");
        CHECK(module.sources.size() == 2);
        bool saw_twice = false;
        bool saw_hidden = false;
        for (const lucid::Function &fn : module.functions)
        {
            if (fn.name == "util.Twice")
            {
                saw_twice = true;
            }
            if (fn.name == "util.hidden")
            {
                saw_hidden = true;
            }
        }
        CHECK(saw_twice);
        CHECK(saw_hidden);
        bool saw_hits = false;
        bool saw_attempts = false;
        for (const lucid::StateField &field : module.states)
        {
            if (field.name == "util.hits")
            {
                saw_hits = true;
            }
            if (field.name == "attempts")
            {
                saw_attempts = true;
            }
        }
        CHECK(saw_hits);
        CHECK(saw_attempts);
        CHECK(module.imports.size() == 1);
        CHECK(module.imports[0].name == "util.hostWrite");
        lucid::Value three = lucid::Value::int_value(3);
        CHECK_EQ(call_module(module, "Go", {three}).integer, 10);
        lucid::Module loaded = test::load_ok(lucid::write_module(module));
        CHECK_EQ(call_module(loaded, "Go", {three}).integer, 10);

        const std::string from_root =
            "from util import Twice, Counter, Mode\n"
            "export Int Go(Int n)\n"
            "    Counter box = Counter()\n"
            "    if Mode.Ready == Mode.Idle then\n"
            "        return 0\n"
            "    end\n"
            "    return Twice(n) + box.add(1)\n"
            "end\n";
        lucid::Module from_module = compile_with(from_root, options);
        CHECK_EQ(call_module(from_module, "Go", {three}).integer, 7);

        const std::string ping_root =
            "import util\n"
            "export Int Go(Int n)\n"
            "    return util.Ping(n)\n"
            "end\n";
        lucid::Module ping = compile_with(ping_root, options);
        int seen = -1;
        lucid::VmCallbacks callbacks;
        callbacks.context = &seen;
        callbacks.call_host = [](void *context, std::uint32_t, const lucid::Value *args,
                                 std::uint32_t count, lucid::Value &result, std::string &) {
            if (count == 1)
            {
                *static_cast<int *>(context) = static_cast<int>(args[0].integer);
            }
            result = lucid::Value::none();
            return LUCID_OK;
        };
        CHECK_EQ(call_module(ping, "Go", {lucid::Value::int_value(4)}, callbacks).integer, 4);
        CHECK_EQ(seen, 4);

        lucid::CompileResult missing =
            lucid::compile_source("import missing\n", "main", "main.luc");
        CHECK(!missing.ok);
        CHECK(missing.diagnostic.message.find("cannot find") != std::string::npos);
        lucid::CompileOptions cycle_options;
        cycle_options.bundled_sources.emplace("b", "import a\n");
        lucid::CompileResult cycle =
            lucid::compile_source("import b\n", "a", "a.luc", cycle_options);
        CHECK(!cycle.ok);
        CHECK(cycle.diagnostic.message.find("cycle") != std::string::npos);
        lucid::CompileResult private_call = lucid::compile_source(
            "import util\n"
            "export Int Go()\n"
            "    return util.hidden(1)\n"
            "end\n",
            "main", "main.luc", options);
        CHECK(!private_call.ok);
        CHECK(private_call.diagnostic.message.find("no member") != std::string::npos);
        lucid::CompileResult private_from = lucid::compile_source(
            "from util import hidden\n", "main", "main.luc", options);
        CHECK(!private_from.ok);
        CHECK(private_from.diagnostic.message.find("not exported") != std::string::npos);

        lucid::Diagnostic ordering = lucid::compile_source(
                                         "extern handle Resource\n"
                                         "export Bool bad(Resource left, Resource right)\n"
                                         "    return left < right\n"
                                         "end\n",
                                         "main", "main.luc")
                                         .diagnostic;
        CHECK(ordering.valid);
        CHECK(ordering.message.find("handle") != std::string::npos);

        const std::string handles =
            "extern handle Resource\n"
            "extern handle Other\n"
            "Resource held\n"
            "export Resource echo(Resource value)\n"
            "    return value\n"
            "end\n"
            "export Bool same(Resource left, Resource right)\n"
            "    return left == right\n"
            "end\n"
            "export Void keep(Resource value)\n"
            "    held = value\n"
            "    return None\n"
            "end\n";
        lucid::Module handle_module = test::compile_ok(handles, "app", "app.luc");
        bool held_serializable = true;
        for (const lucid::StateField &field : handle_module.states)
        {
            if (field.name == "held")
            {
                held_serializable = field.serializable;
                CHECK(field.abi_compatible);
            }
        }
        CHECK(!held_serializable);
        std::vector<std::uint8_t> handle_bytes = lucid::write_module(handle_module);
        std::vector<std::uint8_t> other_bytes = lucid::write_module(handle_module);

        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        lucid_runtime *runtime = nullptr;
        require_status(lucid_runtime_create(&runtime, &error), LUCID_OK, error);
        lucid_module first;
        first.token = 0;
        lucid_module second;
        second.token = 0;
        require_status(lucid_module_load(runtime, handle_bytes.data(), handle_bytes.size(), &first,
                                         &error),
                       LUCID_OK, error);
        require_status(lucid_module_load(runtime, other_bytes.data(), other_bytes.size(), &second,
                                         &error),
                       LUCID_OK, error);
        lucid_type resource_v1{0};
        lucid_type resource_v2{0};
        lucid_type other_type{0};
        require_status(lucid_module_find_type(runtime, first, lucid_str_from_cstr("app.Resource"),
                                              &resource_v1, &error),
                       LUCID_OK, error);
        require_status(lucid_module_find_type(runtime, second, lucid_str_from_cstr("app.Resource"),
                                              &resource_v2, &error),
                       LUCID_OK, error);
        require_status(lucid_module_find_type(runtime, second, lucid_str_from_cstr("app.Other"),
                                              &other_type, &error),
                       LUCID_OK, error);
        CHECK(resource_v1.token != 0);
        CHECK(resource_v2.token != 0);
        CHECK(resource_v1.token != resource_v2.token);

        lucid_instance instance;
        instance.token = 0;
        require_status(lucid_instance_create(runtime, second, nullptr, nullptr, 0, &instance, &error),
                       LUCID_OK, error);
        const std::uint64_t bits = 0x8000000000000001ULL;
        lucid_value argument = lucid_value_handle(bits, resource_v1);
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        require_status(lucid_call(runtime, instance, lucid_str_from_cstr("echo"), &argument, 1,
                                  LUCID_FUEL_UNLIMITED, &outcome, &task, &result, &error),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK(result.kind == LUCID_VALUE_HANDLE);
        CHECK(result.as.handle.bits == bits);
        CHECK(result.as.handle.type.token == resource_v2.token);

        lucid_value pair[2] = {lucid_value_handle(bits, resource_v2),
                               lucid_value_handle(bits, resource_v2)};
        require_status(lucid_call(runtime, instance, lucid_str_from_cstr("same"), pair, 2,
                                  LUCID_FUEL_UNLIMITED, &outcome, &task, &result, &error),
                       LUCID_OK, error);
        CHECK(result.kind == LUCID_VALUE_BOOL);
        CHECK(result.as.boolean == 1);
        pair[1] = lucid_value_handle(bits + 1, resource_v2);
        require_status(lucid_call(runtime, instance, lucid_str_from_cstr("same"), pair, 2,
                                  LUCID_FUEL_UNLIMITED, &outcome, &task, &result, &error),
                       LUCID_OK, error);
        CHECK(result.as.boolean == 0);

        lucid_type forged{0xFFFFFFFFFFFFFFFFULL};
        lucid_value forged_value = lucid_value_handle(1, forged);
        require_status(lucid_call(runtime, instance, lucid_str_from_cstr("echo"), &forged_value, 1,
                                  LUCID_FUEL_UNLIMITED, &outcome, &task, &result, &error),
                       LUCID_ERR_BAD_HANDLE, error);
        lucid_value wrong = lucid_value_handle(1, other_type);
        require_status(lucid_call(runtime, instance, lucid_str_from_cstr("echo"), &wrong, 1,
                                  LUCID_FUEL_UNLIMITED, &outcome, &task, &result, &error),
                       LUCID_ERR_TYPE_MISMATCH, error);
        lucid_value integer = lucid_value_int(1);
        require_status(lucid_call(runtime, instance, lucid_str_from_cstr("echo"), &integer, 1,
                                  LUCID_FUEL_UNLIMITED, &outcome, &task, &result, &error),
                       LUCID_ERR_TYPE_MISMATCH, error);

        require_status(lucid_call(runtime, instance, lucid_str_from_cstr("keep"), &argument, 1,
                                  LUCID_FUEL_UNLIMITED, &outcome, &task, &result, &error),
                       LUCID_OK, error);
        lucid_value stored = lucid_value_none();
        require_status(lucid_instance_get_state(runtime, instance, lucid_str_from_cstr("app.held"),
                                                &stored, &error),
                       LUCID_OK, error);
        CHECK(stored.kind == LUCID_VALUE_HANDLE);
        CHECK(stored.as.handle.bits == bits);
        CHECK(stored.as.handle.type.token == resource_v2.token);

        lucid_state_info state_info;
        std::memset(&state_info, 0, sizeof(state_info));
        require_status(lucid_module_get_state_info(runtime, second, 0, &state_info, &error),
                       LUCID_OK, error);
        CHECK(state_info.name.length == std::strlen("app.held"));
        CHECK(std::memcmp(state_info.name.data, "app.held", state_info.name.length) == 0);
        CHECK((state_info.flags & LUCID_STATE_SERIALIZABLE) == 0);
        CHECK((state_info.flags & LUCID_STATE_ABI_COMPATIBLE) != 0);

        lucid_snapshot snapshot;
        snapshot.token = 0;
        require_status(lucid_snapshot_take(runtime, instance, &snapshot, nullptr, &error), LUCID_OK,
                       error);
        std::uint32_t field_count = 0;
        require_status(lucid_snapshot_field_count(runtime, snapshot, &field_count, &error), LUCID_OK,
                       error);
        CHECK(field_count == 1);
        lucid_snapshot_field_info field_info;
        std::memset(&field_info, 0, sizeof(field_info));
        require_status(lucid_snapshot_get_field_info(runtime, snapshot, 0, &field_info, &error),
                       LUCID_OK, error);
        CHECK((field_info.flags & LUCID_SNAPSHOT_FIELD_SKIPPED) != 0);
        require_status(lucid_snapshot_release(runtime, snapshot, &error), LUCID_OK, error);
        lucid_runtime_destroy(runtime);
    }

    void test_wait_and_tasks()
    {
        test::compile_fail("export Int bad()\n    return wait\nend\n");
        lucid::Module module = test::compile_ok(
            "state phase: Int = 0\n"
            "class Box\n"
            "    Int value = 0\n"
            "    Void init(Int v)\n"
            "        self.value = v\n"
            "    end\n"
            "    Int get()\n"
            "        return self.value\n"
            "    end\n"
            "end\n"
            "Int inner()\n"
            "    wait\n"
            "    return 1\n"
            "end\n"
            "export Int outer()\n"
            "    return inner() + 1\n"
            "end\n"
            "export Int work()\n"
            "    phase = 1\n"
            "    wait\n"
            "    phase = 2\n"
            "    return phase\n"
            "end\n"
            "export Int read()\n"
            "    return phase\n"
            "end\n"
            "export Int first()\n"
            "    phase = 1\n"
            "    wait\n"
            "    return phase\n"
            "end\n"
            "export Int second()\n"
            "    phase = phase + 10\n"
            "    wait\n"
            "    return phase\n"
            "end\n"
            "export Int hold()\n"
            "    Box box = Box(7)\n"
            "    wait\n"
            "    return box.get()\n"
            "end\n"
            "export Int poke()\n"
            "    return 1\n"
            "end\n"
            "export Int tick()\n"
            "    wait\n"
            "    return 1\n"
            "end\n"
            "export Int twice()\n"
            "    wait\n"
            "    wait\n"
            "    return 3\n"
            "end\n");
        bool saw_wait = false;
        for (const lucid::Instruction &ins : module.code)
        {
            if (ins.op == lucid::Op::Wait)
            {
                saw_wait = true;
            }
        }
        CHECK(saw_wait);
        std::string verify_error;
        CHECK(lucid::verify_module(module, lucid::ModuleLimits{}, verify_error));

        std::vector<std::uint8_t> bytes = lucid::write_module(module);
        lucid::Module loaded = test::load_ok(bytes);
        CHECK(lucid::verify_module(loaded, lucid::ModuleLimits{}, verify_error));

        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        lucid_runtime *runtime = nullptr;
        require_status(lucid_runtime_create(&runtime, &error), LUCID_OK, error);
        lucid_module loaded_mod;
        loaded_mod.token = 0;
        require_status(lucid_module_load(runtime, bytes.data(), bytes.size(), &loaded_mod, &error),
                       LUCID_OK, error);

        auto make_instance = [&]() {
            lucid_instance instance;
            instance.token = 0;
            require_status(
                lucid_instance_create(runtime, loaded_mod, nullptr, nullptr, 0, &instance, &error),
                LUCID_OK, error);
            return instance;
        };
        auto call_export = [&](lucid_instance instance, const char *name, std::uint64_t fuel,
                               lucid_run_outcome *outcome, lucid_task *task, lucid_value *result) {
            return lucid_call(runtime, instance, lucid_str_from_cstr(name), nullptr, 0, fuel,
                              outcome, task, result, &error);
        };

        lucid_instance nested = make_instance();
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task;
        task.token = 0;
        lucid_value result = lucid_value_none();
        require_status(call_export(nested, "outer", LUCID_FUEL_UNLIMITED, &outcome, &task, &result),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        CHECK(result.kind == LUCID_VALUE_NONE);
        CHECK(task.token != 0);
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK(result.kind == LUCID_VALUE_INT);
        CHECK_EQ(result.as.integer, 2);
        require_status(lucid_task_release(runtime, task, &error), LUCID_OK, error);
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_ERR_BAD_HANDLE, error);

        lucid_instance worker = make_instance();
        task.token = 0;
        require_status(call_export(worker, "work", LUCID_FUEL_UNLIMITED, &outcome, &task, &result),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        lucid_instance_info info;
        std::memset(&info, 0, sizeof(info));
        require_status(lucid_instance_get_info(runtime, worker, &info, &error), LUCID_OK, error);
        CHECK_EQ(info.task_count, 1u);
        outcome = LUCID_RUN_DONE;
        result = lucid_value_none();
        lucid_task ignored;
        ignored.token = 0;
        require_status(call_export(worker, "read", LUCID_FUEL_UNLIMITED, &outcome, &ignored, &result),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 1);
        lucid_snapshot snapshot;
        snapshot.token = 0;
        require_status(lucid_snapshot_take(runtime, worker, &snapshot, nullptr, &error), LUCID_OK,
                       error);
        lucid_data_value field;
        std::memset(&field, 0, sizeof(field));
        require_status(lucid_snapshot_read_field_by_name(runtime, snapshot,
                                                         lucid_str_from_cstr("main.phase"), &field,
                                                         &error),
                       LUCID_OK, error);
        CHECK(field.kind == LUCID_DATA_INT);
        CHECK_EQ(field.as.integer, 1);
        std::uint32_t field_count = 0;
        require_status(lucid_snapshot_field_count(runtime, snapshot, &field_count, &error),
                       LUCID_OK, error);
        CHECK_EQ(field_count, 1u);
        require_status(lucid_snapshot_release(runtime, snapshot, &error), LUCID_OK, error);
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_INTO,
                                      &outcome, &result, &error),
                       LUCID_ERR_INVALID_ARGUMENT, error);
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 2);
        require_status(lucid_instance_get_info(runtime, worker, &info, &error), LUCID_OK, error);
        CHECK_EQ(info.task_count, 1u);
        require_status(lucid_task_release(runtime, task, &error), LUCID_OK, error);
        require_status(lucid_instance_get_info(runtime, worker, &info, &error), LUCID_OK, error);
        CHECK_EQ(info.task_count, 0u);

        lucid_instance pair = make_instance();
        lucid_task first_task;
        first_task.token = 0;
        lucid_task second_task;
        second_task.token = 0;
        require_status(
            call_export(pair, "first", LUCID_FUEL_UNLIMITED, &outcome, &first_task, &result),
            LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        require_status(
            call_export(pair, "second", LUCID_FUEL_UNLIMITED, &outcome, &second_task, &result),
            LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        CHECK(first_task.token != second_task.token);
        require_status(lucid_instance_get_info(runtime, pair, &info, &error), LUCID_OK, error);
        CHECK_EQ(info.task_count, 2u);
        require_status(lucid_task_run(runtime, first_task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 11);
        require_status(lucid_task_run(runtime, second_task, LUCID_FUEL_UNLIMITED,
                                      LUCID_STEP_CONTINUE, &outcome, &result, &error),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 11);
        require_status(lucid_task_release(runtime, first_task, &error), LUCID_OK, error);
        require_status(lucid_task_release(runtime, second_task, &error), LUCID_OK, error);

        lucid_instance holder = make_instance();
        task.token = 0;
        require_status(call_export(holder, "hold", LUCID_FUEL_UNLIMITED, &outcome, &task, &result),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        require_status(call_export(holder, "poke", LUCID_FUEL_UNLIMITED, &outcome, &ignored, &result),
                       LUCID_OK, error);
        CHECK_EQ(result.as.integer, 1);
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 7);
        require_status(lucid_task_release(runtime, task, &error), LUCID_OK, error);

        lucid_instance fuel_instance = make_instance();
        task.token = 0;
        require_status(call_export(fuel_instance, "tick", 1, &outcome, &task, &result), LUCID_OK,
                       error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        require_status(lucid_task_run(runtime, task, 0, LUCID_STEP_CONTINUE, &outcome, &result,
                                      &error),
                       LUCID_ERR_LIMIT_FUEL, error);
        require_status(lucid_instance_get_info(runtime, fuel_instance, &info, &error), LUCID_OK,
                       error);
        CHECK((info.flags & LUCID_INSTANCE_POISONED) != 0);
        CHECK_EQ(info.task_count, 0u);
        require_status(call_export(fuel_instance, "read", LUCID_FUEL_UNLIMITED, &outcome, &ignored,
                                   &result),
                       LUCID_ERR_POISONED, error);

        lucid_instance again = make_instance();
        task.token = 0;
        std::uint64_t token = 0;
        require_status(call_export(again, "twice", LUCID_FUEL_UNLIMITED, &outcome, &task, &result),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        token = task.token;
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        CHECK_EQ(task.token, token);
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 3);
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_ERR_INVALID_ARGUMENT, error);
        require_status(lucid_task_release(runtime, task, &error), LUCID_OK, error);

        lucid_instance abandoned = make_instance();
        task.token = 0;
        require_status(
            call_export(abandoned, "tick", LUCID_FUEL_UNLIMITED, &outcome, &task, &result),
            LUCID_OK, error);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        require_status(lucid_instance_destroy(runtime, abandoned, &error), LUCID_OK, error);
        require_status(lucid_task_run(runtime, task, LUCID_FUEL_UNLIMITED, LUCID_STEP_CONTINUE,
                                      &outcome, &result, &error),
                       LUCID_ERR_BAD_HANDLE, error);
        require_status(lucid_task_release(runtime, task, &error), LUCID_ERR_BAD_HANDLE, error);

        lucid_runtime_destroy(runtime);
    }

    void test_attributes()
    {
        const std::string source =
            "attribute range(Int min, Int max)\n"
            "@range(0, 100)\n"
            "@formerly(\"tries\")\n"
            "state attempts: Int = 0\n"
            "@range(min: 1, max: 3)\n"
            "struct Point\n"
            "    @range(0, 10)\n"
            "    Int x\n"
            "    Int y\n"
            "end\n"
            "@formerly(\"Old\")\n"
            "enum Mode\n"
            "    @formerly(\"Idle\")\n"
            "    Running\n"
            "    Stopped\n"
            "end\n"
            "export class Counter\n"
            "    @formerly(\"n\")\n"
            "    @range(0, 9)\n"
            "    Int value = 0\n"
            "    @formerly(\"inc\")\n"
            "    Void bump()\n"
            "        self.value = self.value + 1\n"
            "    end\n"
            "end\n"
            "export Int read()\n"
            "    return attempts\n"
            "end\n"
            "export Int clamp(@range(0, 10) Int value)\n"
            "    return value\n"
            "end\n";
        lucid::Module module = test::compile_ok(source);
        bool saw_attempts = false;
        for (const lucid::StateField &field : module.states)
        {
            if (field.name == "attempts")
            {
                saw_attempts = true;
                CHECK(field.formerly.size() == 1);
                CHECK(field.formerly[0] == "tries");
                CHECK(field.attributes.size() == 2);
            }
        }
        CHECK(saw_attempts);
        CHECK(module.attribute_types.size() >= 2);

        lucid::Diagnostic builtin = test::compile_fail("attribute formerly(String old_name)\n");
        CHECK(builtin.message.find("built-in") != std::string::npos);
        lucid::Diagnostic empty = test::compile_fail("@formerly(\"\")\nstate attempts: Int = 0\n");
        CHECK(empty.message.find("empty") != std::string::npos);
        lucid::Diagnostic same =
            test::compile_fail("@formerly(\"attempts\")\nstate attempts: Int = 0\n");
        CHECK(same.message.find("differ") != std::string::npos);
        lucid::Diagnostic unknown = test::compile_fail("@nope(1)\nstate attempts: Int = 0\n");
        CHECK(unknown.message.find("unknown attribute") != std::string::npos);
        lucid::Diagnostic missing = test::compile_fail(
            "attribute range(Int min, Int max)\n@range(0)\nstate attempts: Int = 0\n");
        CHECK(missing.message.find("missing") != std::string::npos);
        lucid::Diagnostic order = test::compile_fail(
            "attribute range(Int min, Int max)\n@range(min: 0, 1)\nstate attempts: Int = 0\n");
        CHECK(order.message.find("positional") != std::string::npos);
        lucid::Diagnostic on_function =
            test::compile_fail("@formerly(\"old\")\nexport Int read()\n    return 1\nend\n");
        CHECK(on_function.message.find("not allowed") != std::string::npos);
        lucid::Diagnostic dynamic = test::compile_fail(
            "attribute range(Int min, Int max)\nstate tries: Int = 0\n"
            "@range(tries, 2)\nstate attempts: Int = 0\n");
        CHECK(dynamic.message.find("constant") != std::string::npos);

        lucid::CompileOptions options;
        options.bundled_sources.emplace("util", "export attribute span(Int min, Int max)\n");
        lucid::Module imported = compile_with(
            "import util\n@util.span(1, 2)\nstate attempts: Int = 0\nexport Int read()\n"
            "    return attempts\nend\n",
            options);
        CHECK(!imported.attribute_types.empty());

        std::vector<std::uint8_t> bytes = lucid::write_module(module);
        lucid::Module loaded = test::load_ok(bytes);
        bool loaded_attempts = false;
        for (const lucid::StateField &field : loaded.states)
        {
            if (field.name == "attempts")
            {
                loaded_attempts = true;
                CHECK(field.formerly.size() == 1);
                CHECK(field.formerly[0] == "tries");
                CHECK(field.attributes.size() == 2);
            }
        }
        CHECK(loaded_attempts);

        lucid_runtime *runtime = nullptr;
        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        CHECK(lucid_runtime_create(&runtime, &error) == LUCID_OK);
        lucid_module handle{0};
        CHECK(lucid_module_load(runtime, bytes.data(), bytes.size(), &handle, &error) == LUCID_OK);
        lucid_bytes manifest{nullptr, 0};
        CHECK(lucid_module_manifest_json(runtime, handle, 0, &manifest, &error) == LUCID_OK);
        std::string json(manifest.data, manifest.data + manifest.length);
        CHECK(json.find("{\"schema\":\"lucid.manifest/1\"") == 0);
        CHECK(json.find("\"name\":\"main.range\"") != std::string::npos);
        CHECK(json.find("\"name\":\"main.formerly\"") != std::string::npos);
        CHECK(json.find("\"formerly\":[\"tries\"]") != std::string::npos);
        CHECK(json.find("\"name\":\"main.Point\"") != std::string::npos);
        CHECK(json.find("\"name\":\"main.Counter\"") != std::string::npos);
        CHECK(json.find("\"name\":\"bump\"") != std::string::npos);
        CHECK(json.find("\"min\":0") != std::string::npos);
        CHECK(json.find("\"max\":100") != std::string::npos);
        CHECK(json.find("\"formerly\":[\"Idle\"]") != std::string::npos);
        CHECK(json.find("\"name\":\"value\"") != std::string::npos);
        lucid_bytes_release(runtime, &manifest);

        const std::string old_source =
            "state tries: Int = 0\n"
            "export Void bump()\n"
            "    tries = tries + 1\n"
            "end\n"
            "export Int read()\n"
            "    return tries\n"
            "end\n";
        std::vector<std::uint8_t> old_bytes = test::compile_bytes(old_source);
        lucid_module old_module{0};
        CHECK(lucid_module_load(runtime, old_bytes.data(), old_bytes.size(), &old_module, &error) ==
              LUCID_OK);
        lucid_instance old_instance{0};
        CHECK(lucid_instance_create(runtime, old_module, nullptr, nullptr, 0, &old_instance,
                                    &error) == LUCID_OK);
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        CHECK(lucid_call(runtime, old_instance, lucid_str_from_cstr("bump"), nullptr, 0, 1000,
                         &outcome, &task, &result, &error) == LUCID_OK);
        lucid_snapshot snapshot{0};
        CHECK(lucid_snapshot_take(runtime, old_instance, &snapshot, nullptr, &error) == LUCID_OK);
        lucid_instance restored{0};
        CHECK(lucid_instance_create(runtime, handle, nullptr, nullptr, 0, &restored, &error) ==
              LUCID_OK);
        lucid_restore_report report{0};
        CHECK(lucid_instance_restore(runtime, restored, snapshot, 0, &report, &error) == LUCID_OK);
        std::uint32_t entries = 0;
        CHECK(lucid_restore_report_count(runtime, report, &entries, &error) == LUCID_OK);
        bool renamed = false;
        for (std::uint32_t i = 0; i < entries; ++i)
        {
            lucid_restore_entry entry;
            std::memset(&entry, 0, sizeof(entry));
            CHECK(lucid_restore_report_info(runtime, report, i, &entry, &error) == LUCID_OK);
            std::string name(entry.field_name.data, entry.field_name.data + entry.field_name.length);
            if (name == "main.attempts" && entry.outcome == LUCID_RESTORE_RESTORED)
            {
                renamed = true;
                std::string from(entry.snapshot_field_name.data,
                                 entry.snapshot_field_name.data + entry.snapshot_field_name.length);
                CHECK(from == "main.tries");
            }
        }
        CHECK(renamed);
        CHECK(lucid_call(runtime, restored, lucid_str_from_cstr("read"), nullptr, 0, 1000, &outcome,
                         &task, &result, &error) == LUCID_OK);
        CHECK_EQ(result.as.integer, 1);
        lucid_restore_report_release(runtime, report, &error);
        lucid_snapshot_release(runtime, snapshot, &error);
        lucid_runtime_destroy(runtime);
    }

    void test_debugger()
    {
        const std::string source =
            "export Int add(Int a, Int b)\n"
            "    Int sum = a + b\n"
            "    return sum\n"
            "end\n"
            "export Int tick()\n"
            "    wait\n"
            "    return 1\n"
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
        std::vector<std::uint8_t> bytes = test::compile_bytes(source);
        lucid_runtime *runtime = nullptr;
        lucid_error error;
        std::memset(&error, 0, sizeof(error));
        CHECK(lucid_runtime_create(&runtime, &error) == LUCID_OK);
        lucid_module module{0};
        CHECK(lucid_module_load(runtime, bytes.data(), bytes.size(), &module, &error) == LUCID_OK);
        lucid_instance instance{0};
        CHECK(lucid_instance_create(runtime, module, nullptr, nullptr, 0, &instance, &error) ==
              LUCID_OK);
        std::uint32_t breakpoint = 0;
        CHECK(lucid_debug_set_breakpoint(runtime, instance, lucid_str_from_cstr("main.luc"), 3,
                                         &breakpoint, &error) == LUCID_OK);
        CHECK(breakpoint != 0);
        lucid_value args[2];
        args[0] = lucid_value_int(1);
        args[1] = lucid_value_int(2);
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("add"), args, 2, 1000, &outcome,
                         &task, &result, &error) == LUCID_OK);
        CHECK(outcome == LUCID_RUN_PAUSED);
        std::uint32_t frames = 0;
        CHECK(lucid_debug_frame_count(runtime, task, &frames, &error) == LUCID_OK);
        CHECK(frames >= 1);
        lucid_frame_info frame;
        std::memset(&frame, 0, sizeof(frame));
        CHECK(lucid_debug_frame_info(runtime, task, 0, &frame, &error) == LUCID_OK);
        CHECK(frame.line == 3);
        std::uint32_t locals = 0;
        CHECK(lucid_debug_local_count(runtime, task, 0, &locals, &error) == LUCID_OK);
        bool saw_sum = false;
        for (std::uint32_t i = 0; i < locals; ++i)
        {
            lucid_local_info info;
            std::memset(&info, 0, sizeof(info));
            CHECK(lucid_debug_local_info(runtime, task, 0, i, &info, &error) == LUCID_OK);
            std::string name(info.name.data, info.name.data + info.name.length);
            if (name == "sum")
            {
                lucid_data_value value;
                std::memset(&value, 0, sizeof(value));
                CHECK(lucid_debug_local_get(runtime, task, 0, i, &value, &error) == LUCID_OK);
                CHECK(value.kind == LUCID_DATA_INT);
                CHECK_EQ(value.as.integer, 3);
                saw_sum = true;
            }
        }
        CHECK(saw_sum);
        CHECK(lucid_task_run(runtime, task, 1000, LUCID_STEP_OVER, &outcome, &result, &error) ==
              LUCID_OK);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 3);
        CHECK(lucid_task_release(runtime, task, &error) == LUCID_OK);

        std::uint32_t wait_break = 0;
        CHECK(lucid_debug_set_breakpoint(runtime, instance, lucid_str_from_cstr("main.luc"), 7,
                                         &wait_break, &error) == LUCID_OK);
        task.token = 0;
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("tick"), nullptr, 0, 1000, &outcome,
                         &task, &result, &error) == LUCID_OK);
        CHECK(outcome == LUCID_RUN_SUSPENDED);
        CHECK(lucid_task_run(runtime, task, 1000, LUCID_STEP_INTO, &outcome, &result, &error) ==
              LUCID_ERR_INVALID_ARGUMENT);
        CHECK(lucid_task_run(runtime, task, 1000, LUCID_STEP_CONTINUE, &outcome, &result, &error) ==
              LUCID_OK);
        CHECK(outcome == LUCID_RUN_PAUSED);
        CHECK(lucid_task_run(runtime, task, 1000, LUCID_STEP_CONTINUE, &outcome, &result, &error) ==
              LUCID_OK);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 1);
        CHECK(lucid_task_release(runtime, task, &error) == LUCID_OK);

        std::uint32_t hold_break = 0;
        CHECK(lucid_debug_set_breakpoint(runtime, instance, lucid_str_from_cstr("main.luc"), 17,
                                         &hold_break, &error) == LUCID_OK);
        task.token = 0;
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("hold"), nullptr, 0, 1000, &outcome,
                         &task, &result, &error) == LUCID_OK);
        CHECK(outcome == LUCID_RUN_PAUSED);
        locals = 0;
        CHECK(lucid_debug_local_count(runtime, task, 0, &locals, &error) == LUCID_OK);
        bool saw_box = false;
        for (std::uint32_t i = 0; i < locals; ++i)
        {
            lucid_local_info info;
            std::memset(&info, 0, sizeof(info));
            CHECK(lucid_debug_local_info(runtime, task, 0, i, &info, &error) == LUCID_OK);
            std::string name(info.name.data, info.name.data + info.name.length);
            if (name == "box")
            {
                lucid_data_value value;
                std::memset(&value, 0, sizeof(value));
                CHECK(lucid_debug_local_get(runtime, task, 0, i, &value, &error) == LUCID_OK);
                CHECK(value.kind == LUCID_DATA_OBJECT);
                lucid_data_value field;
                std::memset(&field, 0, sizeof(field));
                CHECK(lucid_view_get_field_by_name(runtime, value.as.view, lucid_str_from_cstr("value"),
                                                   &field, &error) == LUCID_OK);
                CHECK(field.kind == LUCID_DATA_INT);
                CHECK_EQ(field.as.integer, 7);
                saw_box = true;
            }
        }
        CHECK(saw_box);
        CHECK(lucid_task_release(runtime, task, &error) == LUCID_OK);

        CHECK(lucid_debug_clear_breakpoints(runtime, instance, &error) == LUCID_OK);
        std::uint32_t exact = 0;
        CHECK(lucid_debug_set_instruction_breakpoint(runtime, instance, lucid_str_from_cstr("add"),
                                                     0, &exact, &error) == LUCID_OK);
        CHECK(exact != 0);
        std::uint32_t again = 0;
        CHECK(lucid_debug_set_instruction_breakpoint(runtime, instance, lucid_str_from_cstr("add"),
                                                     0, &again, &error) == LUCID_OK);
        CHECK(again == exact);
        task.token = 0;
        CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("add"), args, 2, 1000, &outcome,
                         &task, &result, &error) == LUCID_OK);
        CHECK(outcome == LUCID_RUN_PAUSED);
        std::memset(&frame, 0, sizeof(frame));
        CHECK(lucid_debug_frame_info(runtime, task, 0, &frame, &error) == LUCID_OK);
        CHECK(frame.instruction == 0);
        std::uint32_t during = 0;
        CHECK(lucid_debug_set_breakpoint(runtime, instance, lucid_str_from_cstr("main.luc"), 3,
                                         &during, &error) == LUCID_OK);
        CHECK(lucid_task_run(runtime, task, 1000, LUCID_STEP_CONTINUE, &outcome, &result, &error) ==
              LUCID_OK);
        CHECK(outcome == LUCID_RUN_PAUSED);
        std::memset(&frame, 0, sizeof(frame));
        CHECK(lucid_debug_frame_info(runtime, task, 0, &frame, &error) == LUCID_OK);
        CHECK(frame.line == 3);
        CHECK(lucid_task_run(runtime, task, 1000, LUCID_STEP_CONTINUE, &outcome, &result, &error) ==
              LUCID_OK);
        CHECK(outcome == LUCID_RUN_DONE);
        CHECK_EQ(result.as.integer, 3);
        CHECK(lucid_task_release(runtime, task, &error) == LUCID_OK);
        std::uint32_t missing = 0;
        CHECK(lucid_debug_set_instruction_breakpoint(runtime, instance, lucid_str_from_cstr("missing"),
                                                     0, &missing, &error) ==
              LUCID_ERR_INVALID_ARGUMENT);
        CHECK(lucid_debug_set_instruction_breakpoint(runtime, instance, lucid_str_from_cstr("add"),
                                                     100000, &missing, &error) ==
              LUCID_ERR_INVALID_ARGUMENT);
        lucid_runtime_destroy(runtime);
    }
}
