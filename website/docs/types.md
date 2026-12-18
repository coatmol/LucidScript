---
title: Types
---

# Types

Primitive types are `None`, `Bool`, `Int`, `Float`, and `String`. `Int` is a 64-bit integer. `Float` is IEEE-754 binary64. `String` is immutable UTF-8. `Void` in source means `None`.

Further types are declared in the module and stored in an optional type section. A module has at most 256 types. A module that uses only primitives omits that section and stays compatible with the original module format.

## Structs and enums

```
struct Point
    Int x
    Int y
end

enum Mode
    Idle
    Running
end
```

A struct field is `Int`, `Float`, `Bool`, an enum, or another struct. The layout is a flat list of 64-bit words: one word for a scalar or enum, and the nested struct's own words inline. The total is at most 8 words. An empty struct is allowed. A cycle of struct fields is rejected.

Enum members are fieldless names with ordinals in declaration order, starting at 0. An enum needs at least one member. Duplicate field names, member names, and type names are errors.

## Tuples, optionals, and results

```
(Int, String,)
Int?
Result<Int, String>
```

A tuple has at least one element. `(Int)` is just `Int`. `()` is not a tuple type.

`Int?` is an optional of `Int`. It is not an `Int`. `Int??` is an optional of an optional. `None` is an empty optional only when the expected type is optional. `Some(value)` builds an optional. There is no implicit wrap of `T` into `T?`.

`Result<T, E>` is `Ok(value)` or `Err(error)`. `Ok` and `Err` require an expected result type.

## Collections

```
Array<Int>
Map<String, Int>
```

`Array<T>` is a growable sequence. `Map<K, V>` is a hash map. Keys are `Int`, `Bool`, `String`, or an enum. An empty array or `Array()` / `Map()` needs an expected collection type. A non-empty array literal `[1, 2]` infers `Array<Int>` when every element has that type.

## What can cross the host boundary

Primitives and structs can be export or extern parameter and return types. Enums, optionals, tuples, results, arrays, and maps cannot. An internal function may still return them; the host calls only exports.

Structs, enums, optionals, tuples, arrays, and maps are serializable when every element they contain is serializable. `Result` state is not serializable.
