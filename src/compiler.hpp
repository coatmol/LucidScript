#pragma once

#include "module.hpp"

#include <iosfwd>
#include <string>
#include <unordered_map>
#include <vector>

namespace lucid
{

    struct CompileOptions
    {
        bool include_debug_lines = true;
        bool naming_warnings = true;
        bool strip_locals = false;
        bool cache_enabled = false;
        std::string cache_directory;
        std::string base_directory;
        std::string previous_manifest;
        std::unordered_map<std::string, std::string> bundled_sources;
    };

    struct CompileResult
    {
        bool ok = false;
        bool cache_hit = false;
        Module module;
        Diagnostic diagnostic;
        std::vector<Diagnostic> diagnostics;
        std::vector<Diagnostic> warnings;
    };

    std::string diagnostic_json(const Diagnostic &diagnostic);
    std::string diagnostic_text(const std::string &source_name, const std::string &source,
                                const Diagnostic &diagnostic);
    int run_language_server(std::istream &input, std::ostream &output);

    CompileResult compile_source(const std::string &source,
                                 const std::string &module_name,
                                 const std::string &source_name,
                                 const CompileOptions &options = CompileOptions{});

} // namespace lucid
