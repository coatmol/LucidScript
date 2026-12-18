---
title: Modules and runtime
---

# Modules and runtime

A compiled module is a `.lux` file, format 1.0. The header names the module, a source hash, and either 9 or 10 sections. Sections cover strings, constants, code, lines, functions, state, imports, and exports. Section 10 is the type table. It is written only when the module has types beyond the five primitives, so a primitive module is unchanged from the original encoding.

Constants of enums, structs, optionals, results, tuples, arrays, and maps are tagged payloads in the constant section. Primitive constants keep their original encoding.

## Instances

`lucid_runtime_create` owns modules, instances, snapshots, and type tokens. `lucid_module_load` verifies a module before it becomes a handle. `lucid_instance_create` copies state defaults and binds every extern. A missing import is an error. Limits are a memory cap and a maximum number of live call frames. Fuel is supplied per call. Zero means zero, not unlimited.

`lucid_call` runs an export until it returns or executes `wait`. Arguments and results use the C value ABI: none, bool, int, float, string, struct, and handle. Strings returned to the host stay valid until the next mutating call on that instance. A struct result carries the module's struct type token and its words. A handle carries its bits and the nominal type token.

A call that executes `wait` returns `LUCID_RUN_SUSPENDED`, a task token, and a `None` result. Frames, locals, and the operand stack stay on the instance. `lucid_task_run` resumes that token with a new fuel budget and continues after `wait`. The same token stays live when the task waits again. When the task finishes, the outcome is `LUCID_RUN_DONE`, the result is the return value, and the token stays live until `lucid_task_release`. Releasing a suspended task drops its frames. Destroying the instance invalidates its tasks. Another export may run on the same instance while a task is suspended. A trap while resuming poisons the instance and invalidates that task token.

A breakpoint is a source path and a 1-based line, or a function name and an instruction offset within that function. A line breakpoint binds to the first instruction generated for that line. An instruction breakpoint pauses at that exact instruction. Either kind can be set before a call or while a task is paused between resumes. Hitting one returns `LUCID_RUN_PAUSED` and a task that can be inspected. Frame 0 is the innermost frame. Locals are the named parameters and variables live at that instruction. A module built with `--strip-locals` still reports the frame and source location, and local queries return `LUCID_ERR_DEBUG_UNAVAILABLE`. Step into, step over, and step out are accepted only while the task is paused. Continue from `wait` or from a pause runs until the next breakpoint, the next `wait`, or the return. Fuel and memory limits still apply while stepping. A class value, array, or map read from a paused local is a borrowed view; it cannot be passed back into a call, and it dies when the task resumes.

`lucid_refhost` exposes the same operations with `debug`. The source string is the exact source path stored in the module (`inspect` lists those paths). Each `--break <source> <line>` is set before the call. Each `--step into|over|out|continue` resumes the paused or suspended task once. While paused, the command prints every frame from the inside out, each live local, and the fields of a class value, struct, array, tuple, or map.

```
lucid_refhost module.lux debug --break main.luc 3 --step over add 1 2
```

Fuel is per call or resume. Zero fuel runs no instruction, so a resume with zero fuel faults before the statement after `wait`. `LUCID_FUEL_UNLIMITED` disables the fuel check for that slice.

`lucid_instance_get_state` and `lucid_instance_set_state` accept a bare or qualified field name. The field must be boundary-compatible, so an enum, optional, tuple, result, array, or map state returns `LUCID_ERR_UNSUPPORTED_TYPE`. Struct state can be read and written. A struct with the wrong word count is rejected.

`lucid_module_find_type` resolves a qualified name such as `main.Point` or `app.Resource`. `lucid_module_get_info` reports struct and enum counts. A bundled module lists every source file. State and host-import metadata use the declaring module's qualified name, so an imported field is `util.hits` and an imported extern is `util.hostWrite`.

## Manifest

`lucid emit-manifest` and `lucid_module_manifest_json` project the module to JSON with schema `lucid.manifest/1`. `lucid build --manifest out.json` writes that same document while compiling. `lucid_refhost old.lux reload new.lux` snapshots the old instance and restores it into a new instance of another module, matching fields by name and `@formerly`. Primitive constants stay JSON null, booleans, numbers, and strings. Struct and enum constants, and the `structs` and `enums` arrays, use tagged records: a struct has `name`, `word_count`, and `fields` with `name`, `type`, and `word`; an enum has `name` and `members` with `name` and `ordinal`. Classes list their own fields and methods. Type descriptors include `optional`, `tuple`, `result`, `array`, `map`, `struct`, `enum`, `class`, and `handle`. Attribute declarations are `attribute_types`. Each use is an `attributes` entry with `type` and `args` keyed by parameter name. `@formerly` is also copied into that declaration's `formerly` array, in source order. A function or method parameter is a record with `name`, `type`, `attributes`, and `default` when a default was written.

## Snapshots

`lucid_snapshot_take` records every state field, including while tasks are suspended. The snapshot is the state at the wait point. Tasks themselves are not serialized. Non-serializable fields, including every `Result`, are skipped and reported. The encoded form is `LUXS` 1.0. Primitive fields use the original type tags 0 through 4, so an older primitive snapshot still decodes. Composite fields are self-describing: optional, tuple, struct (qualified name and named fields), enum (type name and member name), array, and map. Restore matches qualified field names, then `@formerly` names on state fields, checks the shape, and retags values to the destination module's type ids. A former name matches the snapshot field as written or as `module.old_name`. A possibly inconsistent snapshot restores only when the host passes `LUCID_RESTORE_ALLOW_INCONSISTENT`.
