---
title: Command line
---

# Command line

Build the executables in the [quickstart](./quickstart.md). Running `lucid` without arguments lists its commands. Running `check`, `build`, `run`, or `emit-manifest` without the required file prints that command's usage.

## Check source

```sh
lucid check hello.luc
lucid check hello.luc order.luc --json
```

`check` compiles the source without writing `.lux` files or running exports. It accepts multiple files. Use `--json` for a diagnostic array on stdout; use the exit status to tell success from failure. Diagnostics about unreadable files still go to stderr. See [Troubleshooting](./errors.md) for what to do with the output.

## Build and run

```sh
lucid build hello.luc -o hello.lux
lucid run hello.lux Greet Ada
```

Without `-o`, `build` replaces the source extension with `.lux`. Additional build options:

- `--manifest FILE` also writes the module's JSON manifest.
- `--source-root DIR` changes the directory used to resolve [source imports](./modules.md#import-a-source-file).
- `--cache DIR` reuses warning-free build artifacts by content. The key includes the entry file, its reachable imports, and compiler options. An unrelated file change does not invalidate it.
- `--incremental` builds once immediately, then rebuilds for every line received on stdin until EOF. This is useful with an editor or file watcher that sends a newline after saving. The process reports how many modules it reused and returns the status of the last build. A compilation failure keeps the last artifact in place and the session available for the next edit.

An incremental process rereads the reachable source files and reuses their parse trees when unchanged. It caches analysis and generated code for the unchanged prefix of the dependency order. A changed dependency invalidates all its callers and any later modules whose linked indices may change. The C++ compiler front end exposes the same workflow through `IncrementalCompiler`.
- `--strip-locals` omits debug names for locals. Source locations are still available.

`run` accepts `.luc` or `.lux`. Supply an export name explicitly when passing arguments; otherwise `run` calls the first export. Pass all arguments positionally in declaration order. The CLI parses primitive arguments: for booleans use `true`/`false` (or `1`/`0`); for strings, use your shell's quoting rules to preserve spaces. Struct and handle arguments require a custom host. The CLI prints the returned value; a struct result is displayed as `struct(...)` with its raw words.

## Inspect a manifest

```sh
lucid emit-manifest hello.lux
lucid emit-manifest hello.luc -o hello.json
```

A manifest (`lucid.manifest/1`) describes a module's exports, host imports, state, types, and attributes. You can produce one from either source or bytecode without running the script. `lucid check new.luc --previous-manifest old.json` reports a `missing-formerly` error for a detected state-field rename that lacks [`@formerly`](./modules.md#attributes-and-renames).

## Inspect and debug with the reference host

`lucid_refhost` is a sample embedding executable that accepts compiled `.lux` files. For the [quickstart](./quickstart.md) module:

```sh
lucid_refhost hello.lux inspect
lucid_refhost hello.lux call Greet Ada
lucid_refhost hello.lux debug --break hello.luc 2 --step continue Greet Ada
```

`inspect` lists module details, including exact source paths used for breakpoints. `call` accepts `--fuel`, `--memory`, and `--stack` before the export name. `debug` uses the same limit options, plus repeatable `--break SOURCE LINE` and `--step into|over|out|continue`. When paused it prints frames and available locals. Fuel and memory limits still apply during debugging.

`manifest`, `get-state`, `set-state`, `snapshot`, `restore`, and `reload` exercise the [runtime API](./runtime.md). Each reference host invocation starts a new process; a `set-state` command does not change the `.lux` or affect a subsequent `get-state`.

For `lucid lsp`, see [Editor setup](./editor.md).
