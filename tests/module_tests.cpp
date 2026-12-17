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
    test_limits();
    test_loader_fuzz_deterministic();
    test_random_garbage();
    std::printf("module_tests passed\n");
    return 0;
}
