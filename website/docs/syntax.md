---
title: Syntax
---

# Syntax

Source is UTF-8 and names are case-sensitive. Put one statement on each line. Canonical blocks close with `end`; indentation makes them easier to read but does not close them. Use `# ` or `--` for a line comment. `#items` without a space in an expression means the length of `items`.

## Declarations and functions

```text title="attempts.luc"
const Int MAX_ATTEMPTS = 3
Int attempts = 0

Bool recordAttempt()
    attempts = attempts + 1
    return attempts <= MAX_ATTEMPTS
end

export Bool Record()
    Bool accepted = recordAttempt()
    return accepted
end
```

`lucid run attempts.luc Record` prints `true`. A file contains declarations only; execution starts when the host calls an export. `Type name = value` at file scope declares [per-instance state](./modules.md#module-state); inside a function it declares a typed local. `name = expression` assigns an existing binding, or introduces an inferred local if the name isn't bound. A local's type does not change after it is introduced. Use `const Type NAME = value` for a file-level constant.

A function declaration starts with its return type, name, and typed parameters. Use `Void` for a function with no result. Trailing parameters can have constant defaults, as in `Int start = 0`. CLI calls still require every argument. An `extern` declaration has no body: it names a function the [host must bind](./runtime.md#host-functions-and-handles).

Use `PascalCase` for types and exported functions, `camelCase` for private functions, and `SCREAMING_SNAKE_CASE` for constants. The compiler warns about these conventions. Names such as `Some`, `Ok`, and `Err` are reserved constructors.

## Control flow

- `if condition then` starts a branch, followed by any number of `elif condition then` branches and an optional `else`, then `end`.
- `while condition do` repeats its body while the condition holds. `while` and `if` require `Bool`; there is no truthiness.
- `for value in items do` walks an array's elements, a map's keys, or a string's Unicode code points. Use two names for an array index and element (`for i, value in items do`) or a map key and value (`for key, value in table do`).
- `for i in range(n) do` starts at zero; `range(start, stop)` starts at `start`. Both exclude the upper bound. `for i, value in enumerate(items) do` is another way to get an array index and element. Loop variables are scoped to the body and are fresh bindings on each iteration.
- `break` exits the innermost loop; `continue` skips to its next iteration. `return` exits the function, and `pass` does nothing.
- `assert condition, "message"` traps if its `Bool` condition is false. The message is optional. `wait` [suspends the call](./runtime.md#suspend-and-resume) and cannot be used as an expression.

## Expressions and operators

Literal examples: `42`, `1.5`, `"text"`, `True`, `False`, `None`, `[1, 2]`, `(1, "two",)`. `(1)` groups an expression; `(1,)` is a one-element tuple. `a, b = pair` assigns to two existing locals. `Point(1, 2)` constructs a struct in field order; `Mode.Idle` names an enum member.

From tighter to looser binding:

1. Calls, member access, indexing, postfix `!` and `?`.
2. Unary `-` and `#` (length).
3. `*`, `/`, `//`, `%`.
4. `+`, `-`.
5. `==`, `!=`, `<`, `<=`, `>`, `>=`, `is None`, `is not None`.
6. `not`, then `and`, then `or`.
7. `??` (use a fallback for an absent optional).

Use parentheses to make grouping explicit. `and` and `or` short-circuit. `/` requires floats; `//` and `%` are integer division and remainder with floor semantics (`-7 // 2` is `-4`). `+` also concatenates strings. There are no implicit conversions between `Int` and `Float`. Ordering is numeric; see [value equality and collection operations](./values.md) for nonnumeric types.

For imported declarations and attributes, see [Modules and state](./modules.md). For classes, function values, and other type forms, see [Types](./types.md).
