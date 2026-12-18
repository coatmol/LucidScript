---
title: Examples
---

# Examples

These programs compile with the current compiler.

## Struct state and an export

```
struct Point
    Int x
    Int y
end

state origin: Point = Point(1, 2)

export Int Sum()
    return origin.x + origin.y
end
```

`lucid run program.luc Sum` prints `3`. A function that returns `Point` prints `struct(...)` with the raw words.

## Optional narrowing

```
export Int Present(Int? slot)
    if slot is not None
        return slot
    end
    return 0
end
```

`slot!` is the explicit unwrap. It traps on `None` and poisons the instance.

## Result propagation

```
Result<Int, String> parse(String text)
    if text == ""
        return Err("empty")
    end
    return Ok(1)
end

Result<String, String> propagated()
    Int value = parse("")?
    return Ok("ran")
end
```

`propagated` returns `Err("empty")` and does not evaluate the `Ok`. Postfix `?` is allowed only inside a function whose return type is `Result<_, E>` with the same error type.

## Arrays and maps

```
export Int Total()
    Array<Int> numbers = [1, 2, 3]
    Int sum = 0
    for value in numbers
        sum = sum + value
    end
    numbers.push(4)
    for i in range(#numbers)
        sum = sum + i
    end
    return sum + #numbers
end

export Int Lookup()
    Map<String, Int> scores = Map()
    scores["ada"] = 10
    Int? found = scores.get("ada")
    if found is not None
        return found
    end
    return 0
end
```

`numbers` and any other name assigned from it share one array. `scores["missing"]` traps. `scores.get("missing")` is `None`.

An exported function cannot return `Array<Int>`, `Map<String, Int>`, `Int?`, a tuple, an enum, or a `Result`. Return a primitive or a struct instead.
