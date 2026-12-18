# LucidScript

LucidScript is a small, embeddable compiled language with Python-like syntax.
Source files use `.luc` and compile to validated, versioned `.lux` modules that
run on the LucidScript virtual machine.

Start with the [quickstart](https://coatmol.github.io/LucidScript/quickstart),
follow the [tutorial](https://coatmol.github.io/LucidScript/tutorial), or browse
the [full documentation](https://coatmol.github.io/LucidScript/).
The site's source is in [`website/docs/`](website/docs).

The C++20 runtime has no third-party dependencies. For embedding, see the
C11-compatible API in [`include/lucid/lucid.h`](include/lucid/lucid.h).
[`DESIGN.md`](DESIGN.md) describes the implementation and roadmap.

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

## Embed the runtime

The [standalone C11 game host](examples/game_host/README.md) shows how to
build and stage the runtime, compile a script asset with the CLI, and run it
from a separate CMake project. Set `CMAKE_PREFIX_PATH` to the install prefix,
then use `find_package(LucidScript CONFIG REQUIRED)` and link
`LucidScript::runtime`. The installed package does not include the compiler;
enable C++ in the consuming project for linking even if the host source is C.

## Try it

Save as `hello.luc`:

```text
export def Greet(name: String) -> String:
    return "Hello, " + name + "!"
```

```powershell
.\build\Debug\lucid.exe run hello.luc Greet Ada
```

This prints `Hello, Ada!`. On a Unix-like system with a single-configuration
CMake generator, the executable is typically `./build/lucid`.

See the [command line guide](https://coatmol.github.io/LucidScript/cli) for
`check`, `build`, `run`, `emit-manifest`, and the `lucid_refhost` reference
executable. See [editor setup](https://coatmol.github.io/LucidScript/editor)
for `lucid lsp`.
