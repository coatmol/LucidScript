#pragma once

#include "compiler.hpp"
#include "module_io.hpp"

#include <lucid/lucid.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(cond)                                                                      \
    do                                                                                   \
    {                                                                                    \
        if (!(cond))                                                                     \
        {                                                                                \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

#define CHECK_EQ(actual, expected)                                                       \
    do                                                                                   \
    {                                                                                    \
        auto _a = (actual);                                                              \
        auto _e = (expected);                                                            \
        if (!(_a == _e))                                                                 \
        {                                                                                \
            std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s == %s\n", __FILE__,         \
                         __LINE__, #actual, #expected);                                  \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

namespace test
{

    inline lucid::Module compile_ok(const std::string &source,
                                    const std::string &module_name = "main",
                                    const std::string &source_name = "main.luc")
    {
        lucid::CompileResult result = lucid::compile_source(source, module_name, source_name);
        if (!result.ok)
        {
            std::fprintf(stderr, "compile failed at %u:%u: %s\n", result.diagnostic.line,
                         result.diagnostic.column, result.diagnostic.message.c_str());
            std::exit(1);
        }
        return std::move(result.module);
    }

    inline lucid::Diagnostic compile_fail(const std::string &source,
                                          const std::string &module_name = "main",
                                          const std::string &source_name = "main.luc")
    {
        lucid::CompileResult result = lucid::compile_source(source, module_name, source_name);
        if (result.ok)
        {
            std::fprintf(stderr,
                         "expected compilation to fail but it succeeded:\n---\n%s\n---\n",
                         source.c_str());
            std::exit(1);
        }
        CHECK(result.diagnostic.valid);
        CHECK(!result.diagnostic.message.empty());
        return result.diagnostic;
    }

    inline std::vector<std::uint8_t> compile_bytes(const std::string &source,
                                                   const std::string &module_name = "main")
    {
        return lucid::write_module(compile_ok(source, module_name));
    }

    inline lucid::Module load_ok(const std::vector<std::uint8_t> &bytes)
    {
        lucid::ModuleLoadResult loaded = lucid::load_module(bytes.data(), bytes.size());
        if (loaded.status != lucid::LoadStatus::Ok)
        {
            std::fprintf(stderr, "load failed: %s\n", loaded.message.c_str());
            std::exit(1);
        }
        return std::move(loaded.module);
    }

    inline std::uint32_t find_function(const lucid::Module &module, const std::string &name)
    {
        for (std::size_t i = 0; i < module.functions.size(); ++i)
        {
            if (module.functions[i].name == name)
            {
                return static_cast<std::uint32_t>(i);
            }
        }
        std::fprintf(stderr, "function '%s' not found\n", name.c_str());
        std::exit(1);
    }

} // namespace test
