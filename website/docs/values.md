---
title: Values and collections
---

# Values and collections

Structs, enums, tuples, optionals, and results are copied by value. Copying a composite that contains a reference does not clone the object behind that reference. Arrays, maps, and class instances are references: when two locals refer to one array, a write through one local is visible through the other.

## Optionals

`is not None` narrows the then-branch, and the body of a `while` with that test, from `T?` to `T`. `is None` narrows the else-branch, including a following `elif`, to `T`. The condition must be exactly `name is None` or `name is not None` on a local. A later assignment to that local ends the narrow. State fields and call results are not narrowed.

`value!` unwraps an optional and traps when it is `None`. Use `value ?? fallback` to get a `T` without a trap; the fallback is evaluated only when the optional is empty. See [Safe map lookup](./examples.md#safe-map-lookup) for both a narrowing test and a fallback.

## Results

Postfix `?` on a `Result<T, E>` returns the error from the enclosing function when the value is `Err`, and otherwise produces `T`. The enclosing function must return `Result<_, E>` with the same error type. `?` does not catch traps: `1 // 0` is still division by zero.

`value!` on a result unwraps `Ok` and traps on `Err`. Use it only when you know the result is successful. See [Result propagation](./examples.md#result-propagation) for a runnable example.

## Collections

Array indexes are zero-based, non-negative `Int`s. Reading or writing outside the array traps. Use `array.push(value)` to append. `map[key] = value` inserts or updates an entry. Reading `map[key]` traps if the key is absent; `map.get(key)` returns `None` in that case and `Some(value)` otherwise.

`#value` and `value.len()` count elements of an array, entries of a map, or Unicode code points of a string. `text[i]` produces a one-code-point string, not a byte. A code point isn't necessarily a whole visible character. The string length passed over the C API is still measured in bytes.

## Equality

`[1, 2] == [1, 2]` compares elements, not identity. Maps, structs, enums, tuples, optionals, and results also compare by value. Float fields use IEEE equality: NaN is not equal to NaN, and `-0.0` equals `0.0`.
