---
title: Troubleshooting
---

# Troubleshooting

Start with `lucid check ./file.luc`. It checks source without running it. Text diagnostics point to a source location and can include a suggested edit. `--json` adds machine-readable spans and diagnostic codes for tools. Syntax recovery may report more than one problem; fix the first syntax error and recheck before working through the rest.

## Source does not compile

- **Cannot find a module:** check the spelling and filename (`import util` expects `util.luc`). Run `lucid check ./file.luc` with the directory component, or set `--source-root DIR` when building. An import cycle needs to be broken in the source files.
- **Type mismatch:** conditions need `Bool`; `if count then` should test something such as `if count > 0 then`. Use a float literal like `2.0` in float arithmetic. For a `T?`, use a narrowing check or fallback to get a `T`.
- **Type not allowed on an export or extern:** keep the value inside the script, and change the signature to use a [host-compatible type](./runtime.md#what-crosses-the-host-boundary).
- **Missing return:** ensure all paths in a non-`Void` function return a value of its declared type.
- **`non-exhaustive-match` / `duplicate-pattern`:** add cases for the listed enum members or a final wildcard, and remove cases that repeat a member or follow a wildcard.

## Compiler warnings

Warnings do not prevent a build. `unused-import` flags an imported binding that is never referenced; `unused-local` flags a local that is written but never read. Start an intentionally unused local or import alias with `_` to suppress the corresponding warning. `shadowing` flags parameters, loop bindings, pattern bindings, and locals that hide an existing name. `unreachable-code` marks the first statement after control has already left a block, for example after `return`, `break`, or `continue`.

## The CLI cannot call an export

- **Unknown export or no exports:** choose an `export` function in the root file; a function exported by an imported file is not itself a host entry point. Inspect the [manifest](./cli.md#inspect-a-manifest) to see the callable exports.
- **Wrong argument count or type:** use the named export followed by all arguments in order. CLI arguments use shell syntax, not source literals. For example, `true` works on the CLI, while the source examples use `True`.
- **Unbound import:** the script declares an `extern` the generic CLI host cannot supply. Bind it in your [embedding application](./runtime.md#host-functions-and-handles) or use a script that doesn't depend on it.

## Runtime failures

A trap is a fault, not a recoverable `Err` or `None`. LucidScript has no `try` or catch for traps. Look for a source line and stack frames in the host or CLI error, when debug information is available.

- `LUCID_ERR_TRAP_INDEX`: ensure an array or string index is at least zero and less than the length.
- `LUCID_ERR_TRAP_MISSING_KEY`: use `map.get(key)` if a key may be absent.
- `LUCID_ERR_TRAP_OPTIONAL`: `!` encountered `None` or `Err`. Use an optional fallback, propagate the result with `?`, or check before unwrapping.
- `LUCID_ERR_TRAP_OVERFLOW` or `LUCID_ERR_TRAP_DIV_ZERO`: check integer operands. Integer arithmetic traps on overflow and division or remainder by zero. Floating-point division follows IEEE-754 instead.
- `LUCID_ERR_TRAP_ASSERT`: a script assertion failed. Its message, if provided, can explain which invariant failed.
- `LUCID_ERR_LIMIT_FUEL`, `LUCID_ERR_LIMIT_MEMORY`, or `LUCID_ERR_LIMIT_STACK`: review the script's work, allocation, or recursion; an embedding host can also adjust the relevant budget.

Traps poison the instance: later calls return `LUCID_ERR_POISONED`. A host must create a new instance before continuing. Use [optionals and results](./values.md) to represent expected absence or failure instead.
