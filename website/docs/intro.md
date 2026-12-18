---
title: LucidScript
slug: /
---

# LucidScript

LucidScript is the language compiled by the `lucid` tool in this repository. A source file is a sequence of declarations. There is no executable module body: the host calls an exported function, and each instance has its own state.

Build the compiler and runtime from the repository root:

```
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Debug
```

Then:

```
build\Debug\lucid.exe run program.luc Main
build\Debug\lucid.exe emit-manifest program.luc
```

`lucid run` compiles `.luc` source or loads a `.lux` module, calls the named export (the first export when the name is omitted), and prints the result. `lucid check` accepts several files and `--json` writes machine-readable diagnostics. `lucid build --manifest` writes the manifest beside the module, and `--source-root` selects the directory searched for imports. `emit-manifest` prints manifest JSON, or writes it with `-o`, and does not run the module.

The pages here match the language that currently compiles and runs. `lucid lsp` answers diagnostics, hover, completion, and semantic tokens over stdio. Hover shows the declared type, qualified name, and attributes of the declaration, local, parameter, or expression under the cursor, and a function signature when the name is a function. Go to definition resolves functions, locals, parameters, fields, methods, types, imports, enum members, and attributes, including a name imported from another open file or from a sibling module on disk. `lucid build --cache DIR` reuses a content-addressed module cache, and `--strip-locals` omits local names from the debug tables. Breakpoints and step into, over, and out pause a task without giving up fuel or memory limits.
