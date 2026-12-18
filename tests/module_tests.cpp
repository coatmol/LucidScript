#include "test_common.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    const char *kSource = R"(state counter: Int = 5
state name: String = "hello"

export def add(a: Int, b: Int) -> Int:
    return a + b

export def loop(n: Int) -> Int:
    total = 0
    i = 0
    while i < n:
        total = total + i
        i = i + 1
    return total

export def describe(flag: Bool) -> String:
    if flag:
        return "yes"
    return "no"
)";

    bool is_load_failure(lucid::LoadStatus status)
    {
        return status == lucid::LoadStatus::BadModule ||
               status == lucid::LoadStatus::UnsupportedFormat;
    }

    void test_roundtrip()
    {
        lucid::Module module = test::compile_ok(kSource);
        std::vector<std::uint8_t> bytes = lucid::write_module(module);
        lucid::Module loaded = test::load_ok(bytes);
        CHECK_EQ(loaded.name, module.name);
        CHECK(loaded.source_hash == module.source_hash);
        CHECK_EQ(loaded.states.size(), module.states.size());
        CHECK_EQ(loaded.functions.size(), module.functions.size());
        CHECK_EQ(loaded.exports.size(), module.exports.size());
        CHECK_EQ(loaded.constants.size(), module.constants.size());
        CHECK_EQ(loaded.code.size(), module.code.size());
        CHECK(lucid::write_module(loaded) == bytes);
        CHECK(loaded.sources == module.sources);
    }

    void test_truncations()
    {
        std::vector<std::uint8_t> bytes = test::compile_bytes(kSource);
        for (std::size_t length = 0; length < bytes.size(); ++length)
        {
            lucid::ModuleLoadResult loaded = lucid::load_module(bytes.data(), length);
            CHECK(is_load_failure(loaded.status));
        }
        lucid::ModuleLoadResult ok = lucid::load_module(bytes.data(), bytes.size());
        CHECK(ok.status == lucid::LoadStatus::Ok);
    }

    void test_header_mutations()
    {
        std::vector<std::uint8_t> valid = test::compile_bytes(kSource);
        auto load = [](const std::vector<std::uint8_t> &bytes) {
            return lucid::load_module(bytes.data(), bytes.size());
        };
        {
            auto bytes = valid;
            bytes[0] = 'X';
            lucid::ModuleLoadResult r = load(bytes);
            CHECK(r.status == lucid::LoadStatus::BadModule);
        }
        {
            auto bytes = valid;
            bytes[4] = 2; // major = 2
            bytes[5] = 0;
            lucid::ModuleLoadResult r = load(bytes);
            CHECK(r.status == lucid::LoadStatus::UnsupportedFormat);
        }
        {
            auto bytes = valid;
            bytes[6] = 1; // minor = 1
            lucid::ModuleLoadResult r = load(bytes);
            CHECK(r.status == lucid::LoadStatus::UnsupportedFormat);
        }
        {
            auto bytes = valid;
            bytes[8] = 0x80; // unknown feature flag
            lucid::ModuleLoadResult r = load(bytes);
            CHECK(r.status == lucid::LoadStatus::UnsupportedFormat);
        }
        {
            auto bytes = valid;
            bytes[32 + 8] = 1; // reserved header? section header starts at 32; field reserved at +4
            lucid::ModuleLoadResult r = load(bytes);
            CHECK(r.status == lucid::LoadStatus::BadModule);
        }
        {
            auto bytes = valid;
            bytes[12] = 0; // section count low byte to 0 (likely changes count)
            lucid::ModuleLoadResult r = load(bytes);
            CHECK(is_load_failure(r.status));
        }
        {
            auto bytes = valid;
            bytes.push_back(0);
            lucid::ModuleLoadResult r = load(bytes);
            CHECK(r.status == lucid::LoadStatus::BadModule);
        }
        {
            auto bytes = valid;
            bytes[32 + 8] = 0xAB; // padding or size corruption
            lucid::ModuleLoadResult r = load(bytes);
            CHECK(is_load_failure(r.status));
        }
    }

    void test_verifier_rejections()
    {
        lucid::Module module = test::compile_ok(kSource);
        std::string error;
        CHECK(lucid::verify_module(module, lucid::ModuleLimits{}, error));

        {
            lucid::Module broken = module;
            std::uint32_t start = broken.functions[0].code_offset;
            broken.code[start].op = lucid::Op::Pop; // stack underflow
            CHECK(!lucid::verify_module(broken, lucid::ModuleLimits{}, error));
            std::vector<std::uint8_t> bytes = lucid::write_module(broken);
            lucid::ModuleLoadResult r = lucid::load_module(bytes.data(), bytes.size());
            CHECK(r.status == lucid::LoadStatus::BadModule);
        }
        {
            lucid::Module broken = module;
            std::uint32_t start = broken.functions[0].code_offset;
            broken.code[start].op = lucid::Op::Jump;
            broken.code[start].b = 999999;
            CHECK(!lucid::verify_module(broken, lucid::ModuleLimits{}, error));
        }
        {
            lucid::Module broken = module;
            std::uint32_t start = broken.functions[0].code_offset;
            broken.code[start].op = lucid::Op::PushConst;
            broken.code[start].b = 999999;
            CHECK(!lucid::verify_module(broken, lucid::ModuleLimits{}, error));
        }
        {
            lucid::Module broken = module;
            std::uint32_t start = broken.functions[0].code_offset;
            broken.code[start].op = lucid::Op::LoadLocal;
            broken.code[start].a = 500;
            CHECK(!lucid::verify_module(broken, lucid::ModuleLimits{}, error));
        }
        {
            lucid::Module broken = module;
            std::uint32_t start = broken.functions[0].code_offset;
            broken.code[start].op = static_cast<lucid::Op>(250);
            CHECK(!lucid::verify_module(broken, lucid::ModuleLimits{}, error));
        }
        {
            lucid::Module broken = module;
            broken.sources[0] = std::string("\xFF\xFE", 2);
            std::vector<std::uint8_t> bytes = lucid::write_module(broken);
            lucid::ModuleLoadResult r = lucid::load_module(bytes.data(), bytes.size());
            CHECK(r.status == lucid::LoadStatus::BadModule);
        }
        {
            lucid::Module broken = module;
            broken.source_hash = "md5:not-valid";
            std::vector<std::uint8_t> bytes = lucid::write_module(broken);
            lucid::ModuleLoadResult r = lucid::load_module(bytes.data(), bytes.size());
            CHECK(r.status == lucid::LoadStatus::BadModule);
        }
        {
            lucid::Module broken = module;
            broken.code.clear();
            CHECK(!lucid::verify_module(broken, lucid::ModuleLimits{}, error));
        }
    }

    void test_loader_fuzz_deterministic()
    {
        std::vector<std::uint8_t> valid = test::compile_bytes(kSource);
        std::uint64_t state = 0x9E3779B97F4A7C15ull;
        auto next = [&]() -> std::uint64_t {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            return state;
        };
        std::size_t successes = 0;
        for (int iteration = 0; iteration < 2000; ++iteration)
        {
            std::vector<std::uint8_t> data = valid;
            int mutations = 1 + static_cast<int>(next() % 4);
            for (int m = 0; m < mutations; ++m)
            {
                std::uint64_t r = next();
                if (r % 3 == 0)
                {
                    // Header / section table bias.
                    std::size_t limit = data.size() < 96 ? data.size() : 96;
                    if (limit > 0)
                    {
                        std::size_t pos = static_cast<std::size_t>(next() % limit);
                        data[pos] = static_cast<std::uint8_t>(next() & 0xFF);
                    }
                }
                else if (r % 3 == 1)
                {
                    if (!data.empty())
                    {
                        std::size_t pos = static_cast<std::size_t>(next() % data.size());
                        data[pos] ^= static_cast<std::uint8_t>(1u << (next() % 8));
                    }
                }
                else
                {
                    if (!data.empty() && (next() % 4 == 0))
                    {
                        std::size_t cut = static_cast<std::size_t>(next() % data.size());
                        data.resize(cut);
                    }
                    else if (!data.empty())
                    {
                        std::size_t pos = static_cast<std::size_t>(next() % data.size());
                        data[pos] = static_cast<std::uint8_t>(next() & 0xFF);
                    }
                }
            }
            lucid::ModuleLoadResult loaded = lucid::load_module(data.data(), data.size());
            CHECK(loaded.status == lucid::LoadStatus::Ok ||
                  loaded.status == lucid::LoadStatus::BadModule ||
                  loaded.status == lucid::LoadStatus::UnsupportedFormat);
            if (loaded.status == lucid::LoadStatus::Ok)
            {
                ++successes;
                std::string error;
                CHECK(lucid::verify_module(loaded.module, lucid::ModuleLimits{}, error));
            }
        }
        // Most mutations of a valid module should still be rejected; at least
        // make sure the fuzzer actually changed inputs and that valid parses
        // remain possible in principle.
        CHECK(successes < 2000);
    }

    void test_random_garbage()
    {
        std::uint64_t state = 0x123456789ABCDEFull;
        auto next = [&]() -> std::uint64_t {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            return state;
        };
        for (int iteration = 0; iteration < 1000; ++iteration)
        {
            std::size_t length = static_cast<std::size_t>(next() % 256);
            std::vector<std::uint8_t> data(length);
            for (std::size_t i = 0; i < length; ++i)
            {
                data[i] = static_cast<std::uint8_t>(next() & 0xFF);
            }
            if (length >= 4 && (next() % 2 == 0))
            {
                data[0] = 'L';
                data[1] = 'U';
                data[2] = 'X';
                data[3] = 'M';
            }
            lucid::ModuleLoadResult loaded = lucid::load_module(data.data(), data.size());
            CHECK(is_load_failure(loaded.status));
        }
    }

    lucid::Module bare_module()
    {
        lucid::Module module;
        lucid::init_primitive_types(module);
        module.name = "main";
        module.source_hash = "sha256:" + std::string(64, 'a');
        module.sources.push_back("main.luc");
        return module;
    }

    void test_type_section_roundtrip()
    {
        std::vector<std::uint8_t> primitive = test::compile_bytes(
            "export Int Id(Int x)\n    return x\nend\n");
        CHECK_EQ(primitive[12], 9);
        lucid::Module primitive_loaded = test::load_ok(primitive);
        CHECK_EQ(primitive_loaded.types.size(), 5u);
        CHECK(lucid::write_module(primitive_loaded) == primitive);

        lucid::Module module = bare_module();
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
        point.fields.push_back(x);
        point.fields.push_back(y);
        module.types.push_back(point);

        lucid::ModuleType mode;
        mode.form = lucid::TypeForm::Enum;
        mode.name = "Mode";
        mode.word_count = 1;
        mode.members = {"Idle", "Running", "Waiting"};
        module.types.push_back(mode);

        std::vector<std::uint8_t> bytes = lucid::write_module(module);
        CHECK_EQ(bytes[12], 10);
        lucid::Module loaded = test::load_ok(bytes);
        CHECK_EQ(loaded.types.size(), 7u);
        CHECK(loaded.types[5].form == lucid::TypeForm::Struct);
        CHECK_EQ(loaded.types[5].name, std::string("Point"));
        CHECK_EQ(loaded.types[5].word_count, 2);
        CHECK_EQ(loaded.types[5].fields.size(), 2u);
        CHECK_EQ(loaded.types[5].fields[0].name, std::string("x"));
        CHECK(loaded.types[5].fields[0].type == lucid::TypeKind::Int);
        CHECK_EQ(loaded.types[5].fields[0].word_offset, 0);
        CHECK_EQ(loaded.types[5].fields[0].word_count, 1);
        CHECK_EQ(loaded.types[5].fields[1].word_offset, 1);
        CHECK(loaded.types[6].form == lucid::TypeForm::Enum);
        CHECK_EQ(loaded.types[6].members.size(), 3u);
        CHECK_EQ(loaded.types[6].members[2], std::string("Waiting"));
        CHECK(lucid::write_module(loaded) == bytes);

        lucid::Module dup = bare_module();
        dup.types.push_back(point);
        dup.types.push_back(point);
        std::string error;
        CHECK(!lucid::verify_module(dup, lucid::ModuleLimits{}, error));

        lucid::Module wide = bare_module();
        lucid::ModuleType wide_struct = point;
        wide_struct.name = "Wide";
        wide_struct.word_count = 9;
        wide.types.push_back(wide_struct);
        CHECK(!lucid::verify_module(wide, lucid::ModuleLimits{}, error));

        lucid::Module cycle = bare_module();
        lucid::ModuleType loop;
        loop.form = lucid::TypeForm::Struct;
        loop.name = "Loop";
        loop.word_count = 1;
        lucid::StructFieldDesc self;
        self.name = "inner";
        self.type = lucid::TypeId{5};
        self.word_offset = 0;
        self.word_count = 1;
        loop.fields.push_back(self);
        cycle.types.push_back(loop);
        CHECK(!lucid::verify_module(cycle, lucid::ModuleLimits{}, error));

        lucid::Module bad_ordinal = module;
        lucid::ConstantValue ordinal;
        ordinal.type = lucid::TypeId{6};
        ordinal.tag = 9;
        bad_ordinal.constants.push_back(ordinal);
        CHECK(!lucid::verify_module(bad_ordinal, lucid::ModuleLimits{}, error));

        lucid::Module missing = module;
        missing.types.resize(5);
        lucid::StateField field;
        field.name = "point";
        field.type = lucid::TypeId{5};
        field.default_value.type = lucid::TypeId{5};
        missing.states.push_back(field);
        std::vector<std::uint8_t> missing_bytes = lucid::write_module(missing);
        lucid::ModuleLoadResult missing_loaded =
            lucid::load_module(missing_bytes.data(), missing_bytes.size());
        CHECK(missing_loaded.status == lucid::LoadStatus::BadModule);
        CHECK(missing_loaded.message.find("type section") != std::string::npos);
    }

    void test_limits()
    {
        std::vector<std::uint8_t> bytes = test::compile_bytes(kSource);
        lucid::ModuleLimits tiny;
        tiny.max_file_bytes = 16;
        lucid::ModuleLoadResult r = lucid::load_module(bytes.data(), bytes.size(), tiny);
        CHECK(r.status == lucid::LoadStatus::BadModule);
        lucid::ModuleLimits zero_sections;
        zero_sections.max_sections = 0;
        r = lucid::load_module(bytes.data(), bytes.size(), zero_sections);
        CHECK(r.status == lucid::LoadStatus::BadModule);
    }
} // namespace

int main()
{
    test_roundtrip();
    test_truncations();
    test_header_mutations();
    test_verifier_rejections();
    test_type_section_roundtrip();
    test_limits();
    test_loader_fuzz_deterministic();
    test_random_garbage();
    std::printf("module_tests passed\n");
    return 0;
}
