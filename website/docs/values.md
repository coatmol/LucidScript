---
title: Values
---

# Values

Structs, enums, tuples, optionals, and results are copied by value. Assigning a struct or tuple to another local does not change the original, and a function parameter is a copy.

Arrays and maps are references. Assigning one to another local shares the collection, so `push` or an index write is visible through both names.

## Optionals

```
Int? slot = Some(1)

if slot is not None
    return slot
end
return slot ?? 0
```

`is not None` narrows the then-branch, and the body of a `while` with that test, from `T?` to `T`. `is None` narrows the else-branch, including a following `elif`, to `T`. The condition must be exactly `name is None` or `name is not None` on a local. A later assignment to that local ends the narrow. State fields and call results are not narrowed.

`value!` unwraps an optional and traps when it is `None`. `left ?? right` evaluates `right` only when `left` is `None`. Both sides produce `T`.

## Results

```
Result<Int, String> fail()
    return Err("nope")
end

Result<String, String> propagated()
    Int value = fail()?
    return Ok("ran")
end
```

Postfix `?` on a `Result<T, E>` returns the error from the enclosing function when the value is `Err`, and otherwise produces `T`. The enclosing function must return `Result<_, E>` with the same error type. `?` does not catch traps: `1 // 0` is still division by zero.

`value!` on a result unwraps `Ok` and traps on `Err`.

## Collections

Array indexes are non-negative `Int`s. An index outside `0 .. #array - 1` traps. `map[key]` traps when the key is absent. `map.get(key)` returns `None` in that case and `Some(value)` otherwise.

A string is a sequence of Unicode code points. `#text`, `text.len()`, and `for ch in text` use that count. `text[i]` is the code point at that index. The host ABI length of a string stays the byte length.

Serializable state may hold arrays and maps of serializable values. A snapshot records those elements and restores them onto a new instance. `Result` state is still not serializable.

`[1, 2] == [1, 2]` compares elements, not identity. The same is true of maps, structs, enums, tuples, optionals, and results. Float fields use IEEE equality, so NaN is not equal to NaN and `-0.0` equals `0.0`.

## Struct layout

A struct value the host receives is `LUCID_VALUE_STRUCT`: a type token, a word count, and up to eight `uint64_t` words. `Bool` is 0 or 1, `Int` is two's-complement bits, `Float` is IEEE-754 bits, and an enum is its ordinal. Nested structs are flattened in declaration order. The host reads offsets from `lucid_type_get_struct_layout` and `lucid_type_get_struct_field`, or from the manifest.

`lucid run` prints a returned struct as `struct(word, word, ...)`, with each word in decimal.
