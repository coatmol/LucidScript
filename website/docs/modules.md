---
title: Modules and state
---

# Modules and state

## Import a source file

Put these files in the same directory:

```text title="numbers.luc"
export Int Twice(Int value)
    return value * 2
end
```

```text title="double.luc"
import numbers

export Int DoubleIt()
    return numbers.Twice(21)
end
```

`lucid run ./double.luc DoubleIt` prints `42`. You can also write `from numbers import Twice` and call `Twice(21)` directly.

Use `import numbers as n` to call `n.Twice(21)`, or `from numbers import Twice as Double` to call `Double(21)`. Each name in a comma-separated `from` import can have its own alias. An alias replaces the local name, not the source file or export name, and must not collide with another top-level binding.

An import names a `.luc` file without its extension. Use an entry file path with a directory component (`./double.luc` instead of `double.luc`); the compiler uses that directory to find imports and bundles them into a single `.lux`. `lucid build --source-root DIR` changes where it looks. Imports must be acyclic; they don't load `.lux` files at runtime.

Use `export` to make functions and types available to other source files. Only exported functions in the root file become host-callable entry points: `Twice` is available to `double.luc` but is not a host entry point when you build `double.luc`. Host functions declared with `extern` must still be bound when they come from a bundled file.

## Module state

```text title="visits.luc"
Int visits = 0

export Int Visit()
    visits = visits + 1
    return state.visits
end
```

Top-level `Type name = value` declares mutable state. The initializer is a compile-time constant; there is no code that runs automatically when the module loads. Within the declaring file, assign to `visits` and read it as `visits` or `state.visits`. An importer can read a field through `module.state.fieldName`. In metadata, the field is qualified as `module.fieldName`.

A second `Visit` call on the same instance returns `2`. Two separate `lucid run visits.luc Visit` processes each return `1`, because each run creates a fresh instance. Keeping state across invocations is the responsibility of the [embedding host](./runtime.md).

Use `const Type NAME = value` when you need an immutable value. The legacy `state name: Type = value` declaration is also supported; `state.name` works with either form.

## Attributes and renames

Attributes are metadata, not executable checks. An `attribute range(Int min, Int max)` declaration defines a custom attribute. `@range(0, 100)` and `@range(min: 0, max: 100)` attach it with constant arguments. Attributes go on the line before a supported declaration (such as a state field or a struct field), or inline before a parameter's type. Use `export attribute` to make the attribute available to importers.

The built-in `@formerly("old_name")` records an earlier name. For example, when renaming a state field from `count` to `visits`, put `@formerly("count")` directly above `Int visits = 0`. A snapshot restore can then match the old field to its new name. The old name must be a non-empty string different from the current name.

Use [the manifest](./cli.md#inspect-a-manifest) to read exported signatures, state defaults, and attributes without running the script.
