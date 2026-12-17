# PYC repository audit

Audit date: 2026-12-17. This report describes the repository as found; no source
code was changed.

## Size and history

The repository is very small: three source files, three headers, one test file,
and a CMake build file. The current working tree also contains uncommitted work
(`CMakeLists.txt`, `readme.md`, `src/main.cpp`, `.vscode/`, and
`include/pyc/codegen.hpp`). Git history contains an earlier implementation that
was replaced by the current C++ one; only the current tree matters here.

## Implementation language and build

- C++20, built with CMake 3.20+.
- `pyc_core` is a static library containing only `src/lexer.cpp` and
  `src/parser.cpp`. It has no external dependencies.
- The `pyc` executable is built only when LLVM 16 is found. On Windows, CMake
  downloads and installs LLVM 16.0.4 automatically if it is missing.
- The `pyc` executable links LLVM and includes an LLVM IR builder.
- The repository uses four-space indentation, braces on their own lines, a
  `pyc` namespace, and MSVC `/W4` / GCC-style warning flags.

## Current pipeline

### Lexer (`src/lexer.cpp`, `include/pyc/lexer.hpp`)

The lexer is the most developed part. It handles:

- significant indentation, `Indent`/`Dedent` tokens, tabs, blank lines and comments;
- newline suppression inside parentheses, brackets and braces;
- identifiers, integer and float literals, and single- or double-quoted strings
  with a small set of escapes;
- a large Python-like keyword set (`def`, `class`, `if`, `while`, `import`,
  `extern` is not present, `yield`, `try`, etc.);
- arithmetic, comparison and compound-assignment operators.

It does not produce line/column information; spans are byte offsets. Errors are
reported as `LexError` exceptions. There are gaps even at this level (for
example, no decorator `@` token, no colon in type syntax beyond the existing
`Colon` token, no module/binary string handling, and some operators that the
parser does not use).

### Parser (`src/parser.cpp`, `include/pyc/parser.hpp`)

The parser is a small Pratt parser for expressions. It supports:

- integer, float, string, boolean, `None`, identifier, parenthesized expressions;
- unary `+`, `-`, `not`;
- binary arithmetic, comparisons, `in`, `is`, `and`, `or`;
- statements: simple assignment to a bare identifier, and expression statements.

It skips `Indent`/`Dedent` tokens rather than using them to build blocks. It
does not parse functions, classes, blocks, control flow, types, imports,
attributes, calls, indexing, field access, literals for arrays/maps/tuples,
annotations, or declarations. The rich token set from the lexer is largely
unused.

### Type system

There is no type system: no type representation, name resolution, inference,
annotation parsing, or semantic checks. Expressions are dynamically shaped
syntax nodes with no recorded source span on individual expressions and no
symbol table.

### IR and backend

- `include/pyc/codegen.hpp` is a header-only LLVM IR builder. It can emit integer
  and float constants, simple arithmetic/unary ops, and rejects strings,
  identifiers, assignments and most operators with `std::runtime_error`.
- `src/main.cpp` hardcodes the input `"10 + 20"`, emits a single LLVM function
  named `main`, verifies it, and prints textual LLVM IR to stdout.
- There is no PYC IR, optimizer, object/executable emission, linking, or
  portable module format. The output of the current compiler is diagnostic LLVM
  IR text, not a reusable artifact.
- The LLVM backend is a proof of concept and is not connected to a type checker
  or a real AST.

## Runtime

There is no runtime. There is no value representation, object model, memory
manager, VM, interpreter, or library API. Programs cannot be executed from
source or from a compiled artifact by this repository.

## Tests

`tests/parser_tests.cpp` is one executable with assertion-based checks for:

- lexing a function-shaped snippet and counting/spot-checking tokens;
- comment lexing;
- assignment and binary expression parsing;
- operator precedence;
- two statements separated by newlines;
- one parse-error case.

CMake registers one CTest test (`pyc_tests`). It passes in the existing build
(`ctest --test-dir build -C Debug`: 1/1 passed).

There are no conformance tests, golden tests, fuzzing, runtime tests, limit or
sandbox tests, reload tests, leak tests, tooling tests, or CI configuration.

## Requirement coverage today

| Area | Already present | Missing |
| --- | --- | --- |
| A. Execution model and embedding | Python-like indentation lexer and arithmetic expression parser | Module format, compiler artifact, runtime, C API, host imports/exports, value ABI, instances, threading model |
| B. Language features | Token vocabulary and operator precedence; literals | Static types and inference, functions/blocks, control flow, classes, structs, enums, optionals, collections, closures, imports, error model, generics, suspension |
| C. Attributes and metadata | Nothing | Attribute syntax and declarations, metadata section, manifest, constant defaults, rename tracking |
| D. Sandboxing and limits | Nothing | All enforcement, trap handling, resource limits, error provenance and traces, hostile-input hardening |
| E. Hot reload | Nothing | Snapshots, restore/type matching, module lifetimes, unload and leak verification |
| F. Memory management | Nothing | Heap, GC/ownership scheme, accounting, value-type layout |
| G. Tooling | One LLVM IR demo executable | `check`, `build`, `run`, `emit-manifest`, incremental compilation, diagnostics, LSP, debug info and API |

## Audit conclusion

The usable foundation is the lexer's Python-like lexical structure and the
small expression parser's precedence handling. Almost all of the requested
system is new work: a real front end and type checker, a portable executable
format, an execution engine, an embedding API, a runtime, and tooling. The
existing LLVM code generator is not a viable base for a sandboxed embeddable
engine and can be replaced without losing real functionality.
