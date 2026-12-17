#include "test_common.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    struct Ctx
    {
        lucid_runtime *rt = nullptr;
        lucid_module mod{0};
        lucid_instance inst{0};
        lucid_error error{};

        Ctx() { std::memset(&error, 0, sizeof(error)); }
        Ctx(const Ctx &) = delete;
        Ctx &operator=(const Ctx &) = delete;
        ~Ctx() { close(); }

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

        void open(const std::string &source, const lucid_limits *limits = nullptr)
        {
            std::vector<std::uint8_t> bytes = test::compile_bytes(source);
            open_bytes(bytes, limits);
        }

        void open_module(const lucid::Module &module, const lucid_limits *limits = nullptr)
        {
            open_bytes(lucid::write_module(module), limits);
        }

        void open_bytes(const std::vector<std::uint8_t> &bytes, const lucid_limits *limits = nullptr)
        {
            close();
            CHECK(lucid_runtime_create(&rt, &error) == LUCID_OK);
            CHECK(lucid_module_load(rt, bytes.data(), bytes.size(), &mod, &error) == LUCID_OK);
            CHECK(lucid_instance_create(rt, mod, limits, nullptr, 0, &inst, &error) == LUCID_OK);
        }
    };

    std::string str_of(lucid_str s)
    {
        return s.data ? std::string(s.data, s.length) : std::string();
    }

    std::string value_str(const lucid_data_value &v)
    {
        CHECK(v.kind == LUCID_DATA_STRING);
        return str_of(v.as.string);
    }

    lucid_snapshot take_snapshot(Ctx &ctx, lucid_snapshot_info *info = nullptr)
    {
        lucid_snapshot snap{0};
        lucid_snapshot_info local;
        CHECK(lucid_snapshot_take(ctx.rt, ctx.inst, &snap, info ? info : &local, &ctx.error) ==
              LUCID_OK);
        CHECK(snap.token != 0);
        return snap;
    }

    const char *kBasicSource = R"(state i: Int = 10
state s: String = "start"
state f: Float = 2.5
state b: Bool = True
)";

    void test_basic_snapshot_and_read()
    {
        Ctx ctx;
        ctx.open(kBasicSource);
        lucid_value v = lucid_value_int(77);
        CHECK(lucid_instance_set_state(ctx.rt, ctx.inst, lucid_str_from_cstr("i"), &v,
                                       &ctx.error) == LUCID_OK);
        lucid_str sval{"changed", 7};
        lucid_value sv = lucid_value_string(sval);
        CHECK(lucid_instance_set_state(ctx.rt, ctx.inst, lucid_str_from_cstr("s"), &sv,
                                       &ctx.error) == LUCID_OK);

        lucid_snapshot_info info;
        lucid_snapshot snap = take_snapshot(ctx, &info);
        CHECK_EQ(info.flags, 0u);
        CHECK_EQ(info.field_count, 4u);
        CHECK_EQ(info.serialized_count, 4u);
        CHECK_EQ(info.skipped_count, 0u);
        lucid_snapshot_info info2;
        CHECK(lucid_snapshot_get_info(ctx.rt, snap, &info2, &ctx.error) == LUCID_OK);
        CHECK_EQ(info2.field_count, 4u);
        uint32_t count = 0;
        CHECK(lucid_snapshot_field_count(ctx.rt, snap, &count, &ctx.error) == LUCID_OK);
        CHECK_EQ(count, 4u);

        const char *names[4] = {"main.i", "main.s", "main.f", "main.b"};
        for (uint32_t index = 0; index < 4; ++index)
        {
            lucid_snapshot_field_info field_info;
            CHECK(lucid_snapshot_get_field_info(ctx.rt, snap, index, &field_info, &ctx.error) ==
                  LUCID_OK);
            CHECK_EQ(str_of(field_info.name), std::string(names[index]));
            CHECK_EQ(field_info.flags, static_cast<uint32_t>(LUCID_SNAPSHOT_FIELD_SERIALIZED));
        }
        lucid_data_value field;
        CHECK(lucid_snapshot_read_field(ctx.rt, snap, 0, &field, &ctx.error) == LUCID_OK);
        CHECK(field.kind == LUCID_DATA_INT);
        CHECK_EQ(field.as.integer, 77);
        lucid_type_info ti;
        CHECK(lucid_type_get_info(ctx.rt, field.type, &ti, &ctx.error) == LUCID_OK);
        CHECK(ti.kind == LUCID_TYPE_INT);
        CHECK(lucid_snapshot_read_field(ctx.rt, snap, 1, &field, &ctx.error) == LUCID_OK);
        CHECK_EQ(value_str(field), std::string("changed"));
        CHECK(lucid_snapshot_read_field(ctx.rt, snap, 2, &field, &ctx.error) == LUCID_OK);
        CHECK(field.kind == LUCID_DATA_FLOAT);
        CHECK(std::fabs(field.as.floating - 2.5) < 1e-12);
        CHECK(lucid_snapshot_read_field(ctx.rt, snap, 3, &field, &ctx.error) == LUCID_OK);
        CHECK(field.kind == LUCID_DATA_BOOL);
        CHECK_EQ(field.as.boolean, 1u);
        CHECK(lucid_snapshot_read_field(ctx.rt, snap, 4, &field, &ctx.error) ==
              LUCID_ERR_OUT_OF_BOUNDS);

        lucid_data_value named;
        CHECK(lucid_snapshot_read_field_by_name(ctx.rt, snap, lucid_str_from_cstr("main.i"),
                                                &named, &ctx.error) == LUCID_OK);
        CHECK_EQ(named.as.integer, 77);
        CHECK(lucid_snapshot_read_field_by_name(ctx.rt, snap, lucid_str_from_cstr("i"),
                                                &named, &ctx.error) ==
              LUCID_ERR_UNKNOWN_FIELD);

        // Encode/decode roundtrip and restore into a fresh instance.
        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(ctx.rt, snap, &encoded, &ctx.error) == LUCID_OK);
        CHECK(encoded.length > 8);
        CHECK(encoded.data[0] == 'L' && encoded.data[1] == 'U' && encoded.data[2] == 'X' &&
              encoded.data[3] == 'S');
        lucid_snapshot decoded{0};
        CHECK(lucid_snapshot_decode(ctx.rt, encoded.data, encoded.length, &decoded,
                                    &ctx.error) == LUCID_OK);

        lucid_instance fresh{0};
        CHECK(lucid_instance_create(ctx.rt, ctx.mod, nullptr, nullptr, 0, &fresh, &ctx.error) ==
              LUCID_OK);
        lucid_restore_report report{0};
        CHECK(lucid_instance_restore(ctx.rt, fresh, decoded, 0, &report, &ctx.error) ==
              LUCID_OK);
        uint32_t entries = 0;
        CHECK(lucid_restore_report_count(ctx.rt, report, &entries, &ctx.error) == LUCID_OK);
        CHECK_EQ(entries, 4u);
        for (uint32_t i = 0; i < entries; ++i)
        {
            lucid_restore_entry entry;
            CHECK(lucid_restore_report_info(ctx.rt, report, i, &entry, &ctx.error) ==
                  LUCID_OK);
            CHECK(entry.outcome == LUCID_RESTORE_RESTORED);
            CHECK_EQ(str_of(entry.field_name), std::string(names[i]));
            CHECK_EQ(str_of(entry.snapshot_field_name), std::string(names[i]));
        }
        lucid_restore_entry out_of_bounds_entry;
        CHECK(lucid_restore_report_info(ctx.rt, report, 4, &out_of_bounds_entry, &ctx.error) ==
              LUCID_ERR_OUT_OF_BOUNDS);
        lucid_value out = lucid_value_none();
        CHECK(lucid_instance_get_state(ctx.rt, fresh, lucid_str_from_cstr("i"), &out,
                                       &ctx.error) == LUCID_OK);
        CHECK_EQ(out.as.integer, 77);
        CHECK(lucid_instance_get_state(ctx.rt, fresh, lucid_str_from_cstr("s"), &out,
                                       &ctx.error) == LUCID_OK);
        CHECK_EQ(str_of(out.as.string), std::string("changed"));

        CHECK(lucid_restore_report_release(ctx.rt, report, &ctx.error) == LUCID_OK);
        CHECK(lucid_restore_report_release(ctx.rt, report, &ctx.error) ==
              LUCID_ERR_BAD_HANDLE);
        lucid_bytes_release(ctx.rt, &encoded);
        CHECK(lucid_snapshot_release(ctx.rt, decoded, &ctx.error) == LUCID_OK);
        CHECK(lucid_snapshot_release(ctx.rt, snap, &ctx.error) == LUCID_OK);
        CHECK(lucid_snapshot_release(ctx.rt, snap, &ctx.error) == LUCID_ERR_BAD_HANDLE);
        CHECK(lucid_instance_destroy(ctx.rt, fresh, &ctx.error) == LUCID_OK);
    }

    void test_skipped_fields()
    {
        lucid::Module module = test::compile_ok(kBasicSource);
        module.states[1].serializable = false;
        Ctx ctx;
        ctx.open_module(module);
        lucid_snapshot_info info;
        lucid_snapshot snap = take_snapshot(ctx, &info);
        CHECK_EQ(info.field_count, 4u);
        CHECK_EQ(info.serialized_count, 3u);
        CHECK_EQ(info.skipped_count, 1u);
        lucid_snapshot_field_info field_info;
        CHECK(lucid_snapshot_get_field_info(ctx.rt, snap, 1, &field_info, &ctx.error) ==
              LUCID_OK);
        CHECK_EQ(field_info.flags, static_cast<uint32_t>(LUCID_SNAPSHOT_FIELD_SKIPPED));
        lucid_data_value value;
        CHECK(lucid_snapshot_read_field(ctx.rt, snap, 1, &value, &ctx.error) ==
              LUCID_ERR_UNSUPPORTED_TYPE);

        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(ctx.rt, snap, &encoded, &ctx.error) == LUCID_OK);
        lucid_snapshot decoded{0};
        CHECK(lucid_snapshot_decode(ctx.rt, encoded.data, encoded.length, &decoded,
                                    &ctx.error) == LUCID_OK);
        lucid_snapshot_info decoded_info;
        CHECK(lucid_snapshot_get_info(ctx.rt, decoded, &decoded_info, &ctx.error) ==
              LUCID_OK);
        CHECK_EQ(decoded_info.skipped_count, 1u);
        CHECK(lucid_snapshot_read_field(ctx.rt, decoded, 1, &value, &ctx.error) ==
              LUCID_ERR_UNSUPPORTED_TYPE);

        lucid_instance fresh{0};
        CHECK(lucid_instance_create(ctx.rt, ctx.mod, nullptr, nullptr, 0, &fresh, &ctx.error) ==
              LUCID_OK);
        lucid_restore_report report{0};
        CHECK(lucid_instance_restore(ctx.rt, fresh, decoded, 0, &report, &ctx.error) ==
              LUCID_OK);
        uint32_t count = 0;
        CHECK(lucid_restore_report_count(ctx.rt, report, &count, &ctx.error) == LUCID_OK);
        CHECK_EQ(count, 4u);
        lucid_restore_entry entry;
        CHECK(lucid_restore_report_info(ctx.rt, report, 1, &entry, &ctx.error) == LUCID_OK);
        CHECK(entry.outcome == LUCID_RESTORE_NOT_SERIALIZABLE);
        CHECK_EQ(str_of(entry.field_name), std::string("main.s"));
        CHECK(lucid_restore_report_release(ctx.rt, report, nullptr) == LUCID_OK);
        lucid_bytes_release(ctx.rt, &encoded);
        lucid_snapshot_release(ctx.rt, decoded, nullptr);
        lucid_snapshot_release(ctx.rt, snap, nullptr);
        lucid_instance_destroy(ctx.rt, fresh, nullptr);
    }

    void test_rename_matching()
    {
        // Old module with old_value, snapshot with value 42.
        Ctx old_ctx;
        old_ctx.open("state old_value: Int = 1\n");
        lucid_value set = lucid_value_int(42);
        CHECK(lucid_instance_set_state(old_ctx.rt, old_ctx.inst,
                                       lucid_str_from_cstr("old_value"), &set,
                                       &old_ctx.error) == LUCID_OK);
        lucid_snapshot old_snap = take_snapshot(old_ctx);
        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(old_ctx.rt, old_snap, &encoded, &old_ctx.error) ==
              LUCID_OK);

        // New module with value: Int = 0 and @formerly(old_value).
        lucid::Module new_module = test::compile_ok("state value: Int = 0\n");
        new_module.states[0].formerly.push_back("old_value");
        Ctx new_ctx;
        new_ctx.open_module(new_module);
        lucid_snapshot decoded{0};
        CHECK(lucid_snapshot_decode(new_ctx.rt, encoded.data, encoded.length, &decoded,
                                    &new_ctx.error) == LUCID_OK);
        lucid_restore_report report{0};
        CHECK(lucid_instance_restore(new_ctx.rt, new_ctx.inst, decoded, 0, &report,
                                     &new_ctx.error) == LUCID_OK);
        uint32_t count = 0;
        CHECK(lucid_restore_report_count(new_ctx.rt, report, &count, &new_ctx.error) ==
              LUCID_OK);
        CHECK_EQ(count, 1u);
        lucid_restore_entry entry;
        CHECK(lucid_restore_report_info(new_ctx.rt, report, 0, &entry, &new_ctx.error) ==
              LUCID_OK);
        CHECK(entry.outcome == LUCID_RESTORE_RESTORED);
        CHECK_EQ(str_of(entry.field_name), std::string("main.value"));
        CHECK_EQ(str_of(entry.snapshot_field_name), std::string("main.old_value"));
        lucid_value value = lucid_value_none();
        CHECK(lucid_instance_get_state(new_ctx.rt, new_ctx.inst, lucid_str_from_cstr("value"),
                                       &value, &new_ctx.error) == LUCID_OK);
        CHECK_EQ(value.as.integer, 42);

        lucid_bytes_release(old_ctx.rt, &encoded);
        lucid_snapshot_release(old_ctx.rt, old_snap, nullptr);
        lucid_snapshot_release(new_ctx.rt, decoded, nullptr);
        lucid_restore_report_release(new_ctx.rt, report, nullptr);
    }

    void test_report_outcomes()
    {
        // Old module: a (Int=3), b (Int=4), extra (Int=5), same_name?; also missing.
        Ctx old_ctx;
        old_ctx.open("state a: Int = 3\nstate b: Int = 4\nstate extra: Int = 5\n");
        lucid_value v = lucid_value_int(8);
        CHECK(lucid_instance_set_state(old_ctx.rt, old_ctx.inst, lucid_str_from_cstr("a"), &v,
                                       &old_ctx.error) == LUCID_OK);
        lucid_snapshot old_snap = take_snapshot(old_ctx);
        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(old_ctx.rt, old_snap, &encoded, &old_ctx.error) ==
              LUCID_OK);

        // New module: ambiguous value formerly a,b; added; incompatible x (String vs Int old x).
        // Reuse old module that also has x Int by separate snapshot? Use another old module.
        lucid::Module new_module =
            test::compile_ok("state value: Int = 1\nstate added: Int = 2\n");
        new_module.states[0].formerly.push_back("a");
        new_module.states[0].formerly.push_back("b");
        Ctx new_ctx;
        new_ctx.open_module(new_module);
        lucid_snapshot decoded{0};
        CHECK(lucid_snapshot_decode(new_ctx.rt, encoded.data, encoded.length, &decoded,
                                    &new_ctx.error) == LUCID_OK);
        lucid_restore_report report{0};
        CHECK(lucid_instance_restore(new_ctx.rt, new_ctx.inst, decoded, 0, &report,
                                     &new_ctx.error) == LUCID_OK);
        uint32_t count = 0;
        CHECK(lucid_restore_report_count(new_ctx.rt, report, &count, &new_ctx.error) ==
              LUCID_OK);
        // 2 new fields + 3 old fields (a and b not matched because ambiguous; extra unmatched)
        CHECK_EQ(count, 5u);
        lucid_restore_entry entry;
        CHECK(lucid_restore_report_info(new_ctx.rt, report, 0, &entry, &new_ctx.error) ==
              LUCID_OK);
        CHECK(entry.outcome == LUCID_RESTORE_AMBIGUOUS);
        CHECK_EQ(str_of(entry.field_name), std::string("main.value"));
        CHECK(lucid_restore_report_info(new_ctx.rt, report, 1, &entry, &new_ctx.error) ==
              LUCID_OK);
        CHECK(entry.outcome == LUCID_RESTORE_MISSING_IN_SNAPSHOT);
        int missing_module_count = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            CHECK(lucid_restore_report_info(new_ctx.rt, report, i, &entry, &new_ctx.error) ==
                  LUCID_OK);
            if (entry.outcome == LUCID_RESTORE_MISSING_IN_MODULE)
            {
                ++missing_module_count;
                CHECK_EQ(str_of(entry.field_name).rfind("main.", 0), std::size_t(0));
            }
        }
        CHECK_EQ(missing_module_count, 3);
        lucid_value value = lucid_value_none();
        CHECK(lucid_instance_get_state(new_ctx.rt, new_ctx.inst, lucid_str_from_cstr("value"),
                                       &value, &new_ctx.error) == LUCID_OK);
        CHECK_EQ(value.as.integer, 1); // ambiguous field stays at default

        lucid_bytes_release(old_ctx.rt, &encoded);
        lucid_snapshot_release(old_ctx.rt, old_snap, nullptr);
        lucid_snapshot_release(new_ctx.rt, decoded, nullptr);
        lucid_restore_report_release(new_ctx.rt, report, nullptr);

        // Type incompatibility.
        Ctx old2;
        old2.open("state x: Int = 5\n");
        lucid_snapshot snap2 = take_snapshot(old2);
        lucid_bytes enc2{nullptr, 0};
        CHECK(lucid_snapshot_encode(old2.rt, snap2, &enc2, &old2.error) == LUCID_OK);
        Ctx new2;
        new2.open("state x: String = \"new\"\n");
        lucid_snapshot dec2{0};
        CHECK(lucid_snapshot_decode(new2.rt, enc2.data, enc2.length, &dec2, &new2.error) ==
              LUCID_OK);
        lucid_restore_report rep2{0};
        CHECK(lucid_instance_restore(new2.rt, new2.inst, dec2, 0, &rep2, &new2.error) ==
              LUCID_OK);
        lucid_restore_entry e2;
        CHECK(lucid_restore_report_info(new2.rt, rep2, 0, &e2, &new2.error) == LUCID_OK);
        CHECK(e2.outcome == LUCID_RESTORE_TYPE_INCOMPATIBLE);
        lucid_value unchanged = lucid_value_none();
        CHECK(lucid_instance_get_state(new2.rt, new2.inst, lucid_str_from_cstr("x"),
                                       &unchanged, &new2.error) == LUCID_OK);
        CHECK_EQ(str_of(unchanged.as.string), std::string("new"));
        lucid_snapshot_release(new2.rt, dec2, nullptr);
        lucid_restore_report_release(new2.rt, rep2, nullptr);
        lucid_bytes_release(old2.rt, &enc2);
        lucid_snapshot_release(old2.rt, snap2, nullptr);
    }

    void test_poisoned_snapshot_and_inconsistent_restore()
    {
        const char *source = R"(state x: Int = 5
state label: String = "keep"

export def boom() -> Int:
    return 5 // 0
)";
        Ctx ctx;
        ctx.open(source);
        lucid_run_outcome outcome = LUCID_RUN_DONE;
        lucid_task task{0};
        lucid_value result = lucid_value_none();
        CHECK(lucid_call(ctx.rt, ctx.inst, lucid_str_from_cstr("boom"), nullptr, 0, 1000,
                         &outcome, &task, &result, &ctx.error) == LUCID_ERR_TRAP_DIV_ZERO);
        lucid_instance_info inst_info;
        CHECK(lucid_instance_get_info(ctx.rt, ctx.inst, &inst_info, &ctx.error) == LUCID_OK);
        CHECK((inst_info.flags & LUCID_INSTANCE_POISONED) != 0);

        lucid_snapshot_info info;
        lucid_snapshot snap = take_snapshot(ctx, &info);
        CHECK((info.flags & LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT) != 0);
        lucid_data_value data;
        CHECK(lucid_snapshot_read_field(ctx.rt, snap, 0, &data, &ctx.error) == LUCID_OK);
        CHECK_EQ(data.as.integer, 5);

        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(ctx.rt, snap, &encoded, &ctx.error) == LUCID_OK);
        lucid_snapshot decoded{0};
        CHECK(lucid_snapshot_decode(ctx.rt, encoded.data, encoded.length, &decoded,
                                    &ctx.error) == LUCID_OK);
        lucid_snapshot_info decoded_info;
        CHECK(lucid_snapshot_get_info(ctx.rt, decoded, &decoded_info, &ctx.error) ==
              LUCID_OK);
        CHECK((decoded_info.flags & LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT) != 0);

        lucid_instance fresh{0};
        CHECK(lucid_instance_create(ctx.rt, ctx.mod, nullptr, nullptr, 0, &fresh, &ctx.error) ==
              LUCID_OK);
        lucid_restore_report report{0};
        lucid_status status =
            lucid_instance_restore(ctx.rt, fresh, decoded, 0, &report, &ctx.error);
        CHECK(status == LUCID_ERR_SNAPSHOT_INCONSISTENT);
        CHECK_EQ(report.token, 0);
        CHECK(ctx.error.status == LUCID_ERR_SNAPSHOT_INCONSISTENT);
        lucid_value state = lucid_value_none();
        CHECK(lucid_instance_get_state(ctx.rt, fresh, lucid_str_from_cstr("x"), &state,
                                       &ctx.error) == LUCID_OK);
        CHECK_EQ(state.as.integer, 5);
        // Explicit opt-in succeeds and poisons? No: healthy instance accepts flagged snapshot.
        CHECK(lucid_instance_restore(ctx.rt, fresh, decoded, LUCID_RESTORE_ALLOW_INCONSISTENT,
                                     &report, &ctx.error) == LUCID_OK);
        lucid_restore_report_release(ctx.rt, report, nullptr);

        // Restoring into the poisoned instance is refused.
        report.token = 0;
        CHECK(lucid_instance_restore(ctx.rt, ctx.inst, decoded, LUCID_RESTORE_ALLOW_INCONSISTENT,
                                     &report, &ctx.error) == LUCID_ERR_POISONED);
        CHECK_EQ(report.token, 0);

        lucid_bytes_release(ctx.rt, &encoded);
        lucid_snapshot_release(ctx.rt, decoded, nullptr);
        lucid_snapshot_release(ctx.rt, snap, nullptr);
        lucid_instance_destroy(ctx.rt, fresh, nullptr);
    }

    void test_cross_runtime()
    {
        Ctx a;
        a.open("state n: Int = 9\nstate text: String = \"cross\"\n");
        lucid_snapshot snap = take_snapshot(a);
        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(a.rt, snap, &encoded, &a.error) == LUCID_OK);
        lucid_snapshot_release(a.rt, snap, nullptr);

        Ctx b;
        b.open("state n: Int = 0\nstate text: String = \"\"\n");
        lucid_snapshot decoded{0};
        CHECK(lucid_snapshot_decode(b.rt, encoded.data, encoded.length, &decoded,
                                    &b.error) == LUCID_OK);
        lucid_restore_report report{0};
        CHECK(lucid_instance_restore(b.rt, b.inst, decoded, 0, &report, &b.error) ==
              LUCID_OK);
        lucid_value n = lucid_value_none();
        CHECK(lucid_instance_get_state(b.rt, b.inst, lucid_str_from_cstr("n"), &n,
                                       &b.error) == LUCID_OK);
        CHECK_EQ(n.as.integer, 9);
        lucid_value s = lucid_value_none();
        CHECK(lucid_instance_get_state(b.rt, b.inst, lucid_str_from_cstr("text"), &s,
                                       &b.error) == LUCID_OK);
        CHECK_EQ(str_of(s.as.string), std::string("cross"));
        lucid_restore_report_release(b.rt, report, nullptr);
        lucid_snapshot_release(b.rt, decoded, nullptr);
        lucid_bytes_release(a.rt, &encoded);
    }

    void append_u8(std::vector<std::uint8_t> &out, std::uint8_t v) { out.push_back(v); }
    void append_u16(std::vector<std::uint8_t> &out, std::uint16_t v)
    {
        append_u8(out, static_cast<std::uint8_t>(v & 0xFF));
        append_u8(out, static_cast<std::uint8_t>((v >> 8) & 0xFF));
    }
    void append_u32(std::vector<std::uint8_t> &out, std::uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
        {
            append_u8(out, static_cast<std::uint8_t>((v >> (i * 8)) & 0xFF));
        }
    }
    void append_u64(std::vector<std::uint8_t> &out, std::uint64_t v)
    {
        for (int i = 0; i < 8; ++i)
        {
            append_u8(out, static_cast<std::uint8_t>((v >> (i * 8)) & 0xFF));
        }
    }
    void append_str(std::vector<std::uint8_t> &out, const std::string &s)
    {
        append_u32(out, static_cast<std::uint32_t>(s.size()));
        out.insert(out.end(), s.begin(), s.end());
    }

    void test_malformed_snapshot_bytes()
    {
        Ctx ctx;
        ctx.open(kBasicSource);
        lucid_snapshot snap = take_snapshot(ctx);
        lucid_bytes encoded{nullptr, 0};
        CHECK(lucid_snapshot_encode(ctx.rt, snap, &encoded, &ctx.error) == LUCID_OK);
        std::vector<std::uint8_t> valid(encoded.data, encoded.data + encoded.length);

        auto expect_format_error = [&](const std::vector<std::uint8_t> &data) {
            lucid_snapshot out{0};
            lucid_error error;
            std::memset(&error, 0, sizeof(error));
            lucid_status status =
                lucid_snapshot_decode(ctx.rt, data.data(), data.size(), &out, &error);
            CHECK(status == LUCID_ERR_SNAPSHOT_FORMAT);
            CHECK(out.token == 0);
            CHECK(error.status == LUCID_ERR_SNAPSHOT_FORMAT);
        };

        for (std::size_t length = 0; length < valid.size(); ++length)
        {
            expect_format_error(std::vector<std::uint8_t>(valid.begin(),
                                                         valid.begin() + length));
        }
        {
            auto bad = valid;
            bad[0] = 'X';
            expect_format_error(bad);
        }
        {
            auto bad = valid;
            bad.push_back(0);
            expect_format_error(bad);
        }
        {
            auto bad = valid;
            bad[4] = 2; // major version
            expect_format_error(bad);
        }
        {
            auto bad = valid;
            bad[8] = 0x80; // unknown flags
            expect_format_error(bad);
        }
        {
            // Duplicate field names.
            std::vector<std::uint8_t> data;
            data.insert(data.end(), {'L', 'U', 'X', 'S'});
            append_u16(data, 1);
            append_u16(data, 0);
            append_u32(data, 0);
            append_str(data, "main");
            append_u32(data, 2);
            for (int i = 0; i < 2; ++i)
            {
                append_str(data, "main.x");
                append_u8(data, static_cast<std::uint8_t>(lucid::TypeKind::Int));
                append_u8(data, 1);
                append_u64(data, 1);
            }
            expect_format_error(data);
        }
        {
            // Invalid bool encoding.
            std::vector<std::uint8_t> data;
            data.insert(data.end(), {'L', 'U', 'X', 'S'});
            append_u16(data, 1);
            append_u16(data, 0);
            append_u32(data, 0);
            append_str(data, "main");
            append_u32(data, 1);
            append_str(data, "main.b");
            append_u8(data, static_cast<std::uint8_t>(lucid::TypeKind::Bool));
            append_u8(data, 1);
            append_u8(data, 2);
            expect_format_error(data);
        }
        {
            // Unknown field type.
            std::vector<std::uint8_t> data;
            data.insert(data.end(), {'L', 'U', 'X', 'S'});
            append_u16(data, 1);
            append_u16(data, 0);
            append_u32(data, 0);
            append_str(data, "main");
            append_u32(data, 1);
            append_str(data, "main.x");
            append_u8(data, 99);
            append_u8(data, 1);
            expect_format_error(data);
        }
        {
            // Invalid UTF-8 field name.
            std::vector<std::uint8_t> data;
            data.insert(data.end(), {'L', 'U', 'X', 'S'});
            append_u16(data, 1);
            append_u16(data, 0);
            append_u32(data, 0);
            append_str(data, "main");
            append_u32(data, 1);
            std::string bad_name = "main.";
            bad_name.push_back(static_cast<char>(0xFF));
            append_str(data, bad_name);
            append_u8(data, static_cast<std::uint8_t>(lucid::TypeKind::Int));
            append_u8(data, 1);
            append_u64(data, 7);
            expect_format_error(data);
        }

        lucid_bytes_release(ctx.rt, &encoded);
        lucid_snapshot_release(ctx.rt, snap, nullptr);
    }
} // namespace

int main()
{
    test_basic_snapshot_and_read();
    test_skipped_fields();
    test_rename_matching();
    test_report_outcomes();
    test_poisoned_snapshot_and_inconsistent_restore();
    test_cross_runtime();
    test_malformed_snapshot_bytes();
    std::printf("snapshot_tests passed\n");
    return 0;
}
