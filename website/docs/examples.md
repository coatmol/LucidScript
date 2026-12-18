---
title: Examples
---

# Examples

Save each example under the filename shown and invoke it with `lucid` from the [quickstart](./quickstart.md).

## Struct state and an export

```text title="point.luc"
struct Point
    Int x
    Int y
end

Point origin = Point(1, 2)

export Int Sum()
    return origin.x + origin.y
end
```

`lucid run point.luc Sum` prints `3`. `origin` is a [state field](./modules.md#module-state); each instance starts with its own copy.

## Safe map lookup

```text title="scores.luc"
export Int Score(String name)
    Map<String, Int> scores = Map()
    scores["ada"] = 10
    Int? found = scores.get(name)
    if found is not None then
        return found
    end
    return 0
end
```

`lucid run scores.luc Score ada` prints `10`; `lucid run scores.luc Score grace` prints `0`. `get` returns an [optional](./values.md#optionals), which the `if` narrows to `Int`. Directly indexing `scores[name]` would trap on a missing key. For this fallback, `return scores.get(name) ?? 0` also works.

## Result propagation

```text title="tickets.luc"
Result<Int, String> ticketPrice(String category)
    if category == "adult" then
        return Ok(12)
    elif category == "child" then
        return Ok(6)
    end
    return Err("unknown category")
end

Result<Int, String> totalPrice(String category, Int count)
    Int unitPrice = ticketPrice(category)?
    return Ok(unitPrice * count)
end

export Int Total(String category, Int count)
    Result<Int, String> total = totalPrice(category, count)
    Result<Int, String> unknown = Err("unknown category")
    if total == unknown then
        return 0
    end
    return total!
end
```

`lucid run tickets.luc Total adult 3` prints `36`; `lucid run tickets.luc Total other 3` prints `0`. `?` returns the error early from `totalPrice`, skipping multiplication. `Total` maps the only possible error to `0` before it unwraps the success with `!`. Its signature returns `Int` because a `Result` cannot cross the [host boundary](./runtime.md#what-crosses-the-host-boundary).

## Iterate over an array

```text title="weighted.luc"
export Int WeightedTotal()
    Array<Int> numbers = [1, 2, 3]
    numbers.push(4)
    Int total = 0
    for i, value in enumerate(numbers) do
        total = total + (i + 1) * value
    end
    return total
end
```

`lucid run weighted.luc WeightedTotal` prints `30`. `enumerate` starts at index zero. An assignment such as `Array<Int> alias = numbers` would share the same array; it would not copy its elements.
