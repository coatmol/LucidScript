# LucidScript

LucidScript is a small, embeddable compiled language with Python-like syntax.
Source files use `.luc` and compile to validated, versioned `.lux` modules that
run on the LucidScript virtual machine.

The runtime is written in C++20 with no third-party dependencies and exposes a
stable C11-compatible embedding API in [`include/lucid/lucid.h`](include/lucid/lucid.h).
See [`DESIGN.md`](DESIGN.md) for the language, module format, sandbox limits,
snapshot rules, and roadmap, and [`AUDIT.md`](AUDIT.md) for the initial audit.

## Building

CMake 3.20 or newer and a C++20 compiler are required.

```powershell
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

Targets:

- `lucid` — compiler and command-line tool.
- `lucid_refhost` — generic reference host that uses only the public C API.
- `lucid_format`, `lucid_runtime`, `lucid_compiler` — static libraries.

## Command line

```powershell
lucid --version
lucid check program.luc
lucid build program.luc -o program.lux
lucid run program.luc [export] [args...]
lucid run program.lux [export] [args...]
lucid emit-manifest program.luc
```

`build` accepts `.luc` sources and writes a `.lux` module. `run` accepts either
source or a compiled module and invokes an exported function, printing the
result. Arguments are parsed according to the export's declared parameter
types.

## Reference host

`lucid_refhost` loads compiled `.lux` modules and is intentionally
application-agnostic. It supports the simple host imports `print` and `echo`
through the public C API and provides inspection, invocation, state, and
snapshot commands:

```powershell
lucid_refhost program.lux inspect
lucid_refhost program.lux manifest
lucid_refhost program.lux call [--fuel N] [--memory N] [--stack N] export [args...]
lucid_refhost program.lux get-state field
lucid_refhost program.lux set-state field value
lucid_refhost program.lux snapshot state.luxs
lucid_refhost program.lux restore state.luxs
```
