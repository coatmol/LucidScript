---
title: Tutorial
---

# Tutorial: Pricing an order

This program adds a list of prices and applies a discount. You can paste it into one file and run it using the CLI built in the [quickstart](./quickstart.md).

```text title="order.luc"
const Int DISCOUNT_THRESHOLD = 100

Int subtotal(Array<Int> prices)
    Int total = 0
    for price in prices do
        total = total + price
    end
    return total
end

export Int Price(Bool member)
    Array<Int> prices = [35, 40, 50]
    Int total = subtotal(prices)
    if member and total >= DISCOUNT_THRESHOLD then
        return total - 10
    end
    return total
end
```

```sh
lucid check order.luc
lucid run order.luc Price true
lucid run order.luc Price false
```

The calls print `115` and `125`, respectively. In CLI arguments, use lowercase `true` and `false`; in source examples, the literals are written `True` and `False`.

## What this program does

1. `const Int DISCOUNT_THRESHOLD = 100` defines a named constant. `Int` stores whole numbers, so the example does not need floating-point arithmetic.
2. `subtotal` takes an `Array<Int>` and returns an `Int`. It's private to this source file. Each `for` iteration binds a new `price` to the next element.
3. `Price` is the exported entry point. Its API uses `Bool` and `Int`, while its implementation can use types such as arrays that cannot cross the host boundary.
4. The `if` condition must be `Bool`. `and` short-circuits, so the threshold comparison only runs for a member. The function returns early for a discount and otherwise returns the full total.

Try changing `DISCOUNT_THRESHOLD` to `150`. Check the file and run `Price` again: both calls should now print `125`.

`total` and `prices` are locals: the next call starts with new locals. For data that should survive from one call to the next **on the same instance**, use [module state](./modules.md#module-state).

See [examples](./examples.md) for safe lookups and recoverable errors, or use the [language reference](./syntax.md) to look up other statements and operators.
