#pragma once

#include "module.hpp"

#include <functional>
#include <iosfwd>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace lucid
{
    struct AstModule;
    struct Expr;
    struct ParseResult;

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
        std::size_t reused_modules = 0;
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

    // Keep a session alive across builds to reuse analysis and generated code for
    // unchanged modules. Results own their data; the session is not thread-safe.
    class IncrementalCompiler
    {
    public:
        IncrementalCompiler();
        ~IncrementalCompiler();
        IncrementalCompiler(const IncrementalCompiler &) = delete;
        IncrementalCompiler &operator=(const IncrementalCompiler &) = delete;

        CompileResult compile(const std::string &source, const std::string &module_name,
                              const std::string &source_name,
                              const CompileOptions &options = CompileOptions{});

    private:
        explicit IncrementalCompiler(bool retain_checkpoints);
        friend CompileResult compile_source(const std::string &, const std::string &,
                                            const std::string &, const CompileOptions &);
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    // Editor-only front end: inputs are already parsed and supplied by the
    // workspace. No serialized module cache or runtime is involved.
    struct ParsedSource
    {
        std::string file_name;
        ParseResult *parsed = nullptr;
        const Diagnostic *lex_error = nullptr;
    };

    struct SourceAnalysis
    {
        CompileResult compilation;
        std::unordered_map<const Expr *, TypeId> expression_types;
    };

    SourceAnalysis analyze_source(
        const std::string &module_name,
        const std::function<ParsedSource(const std::string &)> &lookup);

} // namespace lucid
