---
title: Types
---

# Types

LucidScript is statically typed. Function signatures and state declarations name their types explicitly. Locals can be inferred from their initializer.

## Primitive types

- `Int`: signed 64-bit integer, such as `42`.
- `Float`: IEEE-754 binary64, such as `1.5`.
- `Bool`: `True` or `False`.
- `String`: immutable UTF-8 text, such as `"ready"`.
- `None`: the absence of a value. Use `Void` in a function signature when the function does not return a result.

## Structs and enums

```text title="model.luc"
struct Point
    Int x
    Int y
end

enum Mode
    Idle
    Running
end
```

A struct groups a fixed set of fields. Create a `Point` with `Point(1, 2)` and read a field with `point.x`. Fields can be `Int`, `Float`, `Bool`, an enum, or another struct, but not `String`. The layout can contain at most eight 64-bit words, with nested structs flattened. Recursive struct definitions are not allowed.

An enum is a closed set of named values: `Mode.Idle` and `Mode.Running` above. An enum needs at least one member; its members are numbered from zero in declaration order.

An enum member can carry one payload: a scalar (`Int`, `Float`, `Bool`, or `String`), a tag-only enum, or a fixed-layout struct. Construct a payload member with an argument. An exhaustive `match` handles every member by name, or uses a final `case _:` to handle the remaining members:

```text
enum Reading
    Missing
    Value(Int)
end

Int readingOrZero(Reading reading)
    match reading:
        case Reading.Missing:
            return 0
        case Reading.Value(value):
            return value
    end
end
```

`Reading.Value(42)` constructs a value. `case Reading.Value(_):` matches that member without binding its payload. Bindings and new locals in an arm are scoped to that arm. The compiler rejects duplicate cases, cases for a different enum, and incomplete matches. Tag-only enums also support `match`. Payload enums cannot be C ABI values, module state, fixed-layout struct fields, or map keys.

## User-defined generics

Functions and structs can declare type parameters. The compiler creates and type-checks a concrete specialization at each distinct set of type arguments:

```text
T identity<T>(T value)
    return value
end

struct Box<T>
    T value
end

export Int ReadBox()
    Box<Int> box = Box::<Int>(identity(42))
    return box.value
end
```

Call a generic function with explicit type arguments (`identity::<Int>(42)`) or let the compiler infer them from parameters typed directly as a type parameter. Use explicit arguments if a type parameter only appears in a nested type such as `Box<T>`, or in the return type. Struct constructors use explicit arguments; their fields must still fit the normal eight-word struct layout, so `Box<String>` is invalid.

Generic declarations are private to a source module and cannot be `export` or `extern`. Their specialized structs, including structs that contain them, cannot appear in host signatures. Expose a non-generic wrapper using host-compatible types when needed. Generic declarations do not support defaults or attributes.

## Tuples, optionals, and results

- `(Int, String,)` is a tuple type. A tuple has at least one element: `(Int,)` is a one-element tuple, whereas `(Int)` is only a grouped type.
- `Int?` represents an integer that may be absent. Initialize it with `Some(1)` or `None`. LucidScript does not automatically wrap a plain `Int` as `Int?`.
- `Result<T, E>` represents either success (`Ok(value)`) or failure (`Err(error)`). The constructors need an expected result type, such as the return type of the function.

See [Values and collections](./values.md) for narrowing, fallbacks, and error propagation.

## Collections

`Array<T>` (also written `T[]`) is a growable sequence of values of one type. `[1, 2]` can infer `Array<Int>`. `Map<K, V>` maps keys to values; keys must be `Int`, `Bool`, `String`, or a tag-only enum. Empty `[]`, `Array()`, and `Map()` need an expected type, such as `Map<String, Int> scores = Map()`.

## Classes

```text title="counters.luc"
class Counter
    Int value = 0
    Int step = 1

    Void init(Int start = 0)
        self.value = start
    end

    Int bump()
        self.value = self.value + self.step
        return self.value
    end
end

class NamedCounter(Counter)
    String name = ""

    Void init(String name, Int start = 0)
        super().init(start)
        self.name = name
    end

    Int bump()
        return super().bump()
    end
end

export Int Count()
    NamedCounter counter = NamedCounter("visits", 4)
    return counter.bump()
end
```

`lucid run counters.luc Count` prints `5`. A class can have one base class. Fields have constant defaults and can be accessed by methods of their class and subclasses, not by outside callers. `init` returns `Void`; construct the object by calling its class, not by calling `init` on an object. A subclass initializer must call `super().init(...)` before using `self`. If it declares no initializer, it uses the base initializer. An override keeps the same parameter and return types. An ordinary call dispatches through the object's actual class; `super().method(...)` explicitly calls the base implementation.

Class instances are references. They cannot be stored as module state or passed directly across the [host boundary](./runtime.md#what-crosses-the-host-boundary).

## Function values

A function type is `(T1, T2) -> R`, or `() -> R` for no parameters. A lambda takes its parameter and return types from an expected function type, as in `(Int) -> Int twice = lambda x: x * 2`. The form for no parameters is `lambda: expression`.

Lambdas capture local bindings. If a captured binding is reassigned, the enclosing function and closure share the change. Loop variables get a fresh binding each iteration. A function value can outlive the call that created it, but it cannot cross the host boundary or be saved in a snapshot.
