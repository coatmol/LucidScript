#pragma once

#include "module.hpp"

#include <string>
#include <vector>

namespace lucid
{

    struct CompileOptions
    {
        bool include_debug_lines = true;
        bool naming_warnings = true;
    };

    struct CompileResult
    {
        bool ok = false;
        Module module;
        Diagnostic diagnostic;
        std::vector<Diagnostic> warnings;
    };

    CompileResult compile_source(const std::string &source,
                                 const std::string &module_name,
                                 const std::string &source_name,
                                 const CompileOptions &options = CompileOptions{});

} // namespace lucid
