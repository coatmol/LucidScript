---
title: Embedding and runtime
---

# Embedding and runtime

The host is the application that loads a compiled `.lux`, supplies capabilities, and calls exports. Within the script, an `import` brings in LucidScript source at compile time. An `extern` is different: it declares a function the host supplies at runtime. Scripts have no built-in access to the filesystem or network.

## Load and call a module

Install the runtime with `cmake --install`, point `CMAKE_PREFIX_PATH` at the install prefix, then use `find_package(LucidScript CONFIG REQUIRED)` and link `LucidScript::runtime`. Include `<lucid/lucid.h>` from C or C++. A C-only host should still enable the CXX language in CMake and link with its C++ driver because the runtime is implemented in C++. You do not need to link the compiler to run compiled modules.

The [standalone C11 game host](https://github.com/coatmol/LucidScript/tree/master/examples/game_host) has step-by-step build and install commands. It binds a game capability, keeps state across frames, and resumes a suspended task. For the full API contracts, see the [public header](https://github.com/coatmol/LucidScript/blob/master/include/lucid/lucid.h).

1. Create a runtime with `lucid_runtime_create` and load module bytes with `lucid_module_load`. Loading validates the compiled format before the host can use the module.
2. Call `lucid_instance_create` with the module and its host bindings. Each instance has its own state initialized from the module defaults. Instance limits govern memory and call-stack depth.
3. Use `lucid_call` to invoke an export with typed arguments and a fuel budget. The same instance can be reused for several calls. Handle both normal return and suspension.
4. Release tasks and destroy the instance when done, then release the module and destroy the runtime.

## What crosses the host boundary

Exports and externs can take and return `None` (`Void` for a no-result signature), booleans, integers, floats, strings, structs, and handles. The host cannot pass arrays, maps, tuples, optionals, results, classes, function values, or standalone enums as arguments or results. Keep those types inside the script and expose an API in boundary types.

`lucid_instance_get_state` and `lucid_instance_set_state` also require a boundary-compatible field type. This is separate from snapshot support: a snapshot can save some state types the host cannot pass to a function.

The C ABI represents a struct as a type token and up to eight 64-bit words. Use the manifest or `lucid_type_get_struct_layout` and `lucid_type_get_struct_field` to look up offsets. A host should copy returned string data if it needs it beyond the next mutating operation on that instance.

## Host functions and handles

```text title="announce.luc"
extern def print(message: String) -> None

export def Announce() -> None:
    print("ready")
```

`lucid run announce.luc Announce` prints `ready` from the host callback, followed by `None` as the export's return value. The generic CLI host recognizes `print` and `echo`; neither is built into the language. A custom application can bind its own implementation. If any declared host import is unbound, instance creation fails.

Declare `extern handle Resource` when a host needs to pass an opaque resource token to script code. `Handle<Resource>` denotes the same type. Script code can pass, store, and test equality on handles of the same type; it cannot create a token, inspect its bits, or order handles. The host manages the resource itself. Handles are not saved in snapshots.

## Suspend and resume

`wait` cooperatively suspends the whole call, even if it runs inside a helper. `lucid_call` returns `LUCID_RUN_SUSPENDED` with a task token. Call `lucid_task_run` with a new fuel budget to continue after `wait`; the task can suspend again or return `LUCID_RUN_DONE`. Call `lucid_task_release` when you no longer need the task. Releasing a suspended task abandons it; destroying the instance invalidates its tasks.

Fuel is a VM work budget per call or resume, not a wall-clock budget or a limit on native callback work. Zero fuel allows no instructions; `LUCID_FUEL_UNLIMITED` explicitly disables the fuel limit for that slice. Fuel exhaustion is a [runtime trap](./errors.md#runtime-failures) that poisons the instance, not a suspension. `lucid run` does not resume a suspended call; use a host that drives tasks, or step through one with the [reference host debugger](./cli.md#inspect-and-debug-with-the-reference-host).

## Save state and reload

`lucid_snapshot_take` captures instance state, not suspended tasks, local variables, or host resources. Primitives and serializable structs, enums, tuples, optionals, arrays, and maps can be saved. Fields containing nonserializable values, such as results, function values, or handles, are skipped and reported.

To reload, load the replacement module, create a new instance, and restore the old snapshot to it. Restore matches qualified field names or [`@formerly`](./modules.md#attributes-and-renames) names and checks type compatibility. Review the restore report for fields that were skipped or could not be matched. Snapshots from poisoned instances are marked possibly inconsistent and require explicit opt-in to restore.
