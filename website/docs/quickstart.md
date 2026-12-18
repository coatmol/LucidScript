---
title: Quickstart
---

# Quickstart

## Build the CLI

Get the [LucidScript repository](https://github.com/coatmol/LucidScript) and open a terminal at its root. You need CMake 3.20 or newer, a C/C++ toolchain with C++20 support, and a build tool that CMake can use. The CLI has no third-party library dependencies.

```sh
cmake -S . -B build
cmake --build build --config Debug --target lucid
```

With Visual Studio's multi-configuration generator, run `.\build\Debug\lucid.exe --version` in PowerShell. With a single-configuration generator such as Ninja or Make on Unix-like systems, run `./build/lucid --version`. Other generators may put the binary in a different configuration directory.

The commands below use `lucid` as shorthand. If it isn't on your `PATH`, use the executable path that worked for `--version`. To build the optional reference host, use the same build command with `--target lucid_refhost`.

## Write and run a program

Save this UTF-8 file as `hello.luc` in your working directory:

```text title="hello.luc"
export String Greet(String name)
    return "Hello, " + name + "!"
end
```

```sh
lucid check hello.luc
lucid run hello.luc Greet Ada
```

`check` succeeds silently for this file. `run` prints:

```text
Hello, Ada!
```

`export` makes `Greet` callable by the CLI and an embedding application. `String` before `Greet` is the return type; `String name` is its parameter. `end` closes the function.

## Compile a module

```sh
lucid build hello.luc -o hello.lux
lucid run hello.lux Greet Ada
```

The second command prints the same greeting. `run` compiles source in memory when given a `.luc` file; the separate `build` command saves the compiled `.lux` for reuse or embedding.

Next, follow the [tutorial](./tutorial.md) or look up other [CLI commands](./cli.md).
