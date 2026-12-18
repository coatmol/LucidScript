---
title: Syntax
---

# Syntax

Source is UTF-8. `#` starts a comment that runs to the end of the line. Indentation is cosmetic. A block ends at `end`.

Declarations sit at the top of the file. A function body is a sequence of statements.

## Functions, state, and externs

```
state attempts: Int = 0

extern Int tick()

export Int Main()
    attempts = attempts + 1
    return attempts + tick()
end
```

A function is `ReturnType name(parameters)`. `export` makes a function callable by the host. `extern` declares a host function the instance must bind before it can be created. `Void` is the source spelling of a `None` return.

Parameters are `Type name`. Locals are `Type name = expression`, or `name = expression` when the type is inferred from the initializer. State is `state name: Type = expression`. The initializer of state is a compile-time constant.

`const` names a constant and is written in `SCREAMING_SNAKE_CASE`. Exported functions are warned toward `PascalCase`. Other functions are warned toward `camelCase`. These are warnings, not errors.

## Imports and handles

```
import util

export Int Main()
    return util.Twice(3)
end
```

`import util` compiles the sibling file `util.luc` into the same module. `from util import Twice` binds an exported name directly. Imports are acyclic. Only names marked `export` are visible to another file. A bundled module keeps its own state: inside that file the field is `hits` or `state.hits`, and from the importer it is `util.state.hits`. Metadata reports that field as `util.hits`. Only the root file's exported functions are host entry points. An `extern` in an imported file is still a host function and must be bound.

```
extern handle Resource

export Resource echo(Resource value)
    return value
end
```

`extern handle Resource` declares a nominal handle type. `Handle<Resource>` is the same type. Language code can store, pass, return, and compare handles of one type with `==` and `!=`. It cannot create a handle, order one, or read its bits. The host passes the bits and the type token. Two loaded modules with the same module name and handle name accept each other's tokens. A forged token is `LUCID_ERR_BAD_HANDLE`. A different handle type or a non-handle value is `LUCID_ERR_TYPE_MISMATCH`. Handles are not serializable. An uninitialized handle state field is zero bits.

## Statements

```
if attempts > 3
    return 0
elif attempts == 3
    return 1
else
    return attempts
end

while attempts < 3
    attempts = attempts + 1
end

for value in numbers
    total = total + value
end

pass
return value
```

Conditions are `Bool`. `and`, `or`, and `not` operate only on `Bool`, and `and` / `or` short-circuit. `break` and `continue` apply to the innermost `while` or `for`.

`for name in collection` walks an array's elements, a map's keys, or the code points of a string. `for index, value in array` also binds the index. `for key, value in map` binds both sides of each entry. `for i in range(n)` counts from 0 up to but not including `n`. `for i in range(start, end)` uses the same exclusive end. `for i, value in enumerate(array)` binds the index and the element. The loop variables exist only in the loop body.

`assert condition` traps when the condition is false. An optional message is a string: `assert ready, "not ready"`. The condition must be `Bool`.

`wait` suspends the running call. It is a statement, not an expression. Any function may call a function that waits. The host resumes that task with a fresh fuel budget, and execution continues at the next statement. One `wait` costs one instruction of fuel.

A function type is `(T1, T2) -> R`, or `() -> R` when there are no parameters. `lambda x, y: x + y` is a function value. Its parameter and return types come from the expected function type. A lambda with no expected function type is rejected. `lambda: expr` has no parameters. A lambda captures local bindings. An assigned captured local is shared by the closure and the function that created it. A loop variable is a fresh binding on every iteration.

`class Name` and `class Name(Base)` declare a class. The body is fields (`Type name = constant`) and methods (`Type name(...)` ... `end`). `self` is the receiver. `super().init(...)` and `super().method(...)` are the base initializer and a base method. A trailing parameter default is a constant: `Int start = 0`.

## Attributes

`attribute range(Int min, Int max)` declares an attribute type. `export attribute` publishes it to other files compiled into the same module. Arguments are compile-time constants, written positionally or by name: `@range(0, 100)` and `@range(min: 0, max: 100)`. The attribute is attached to the next declaration: a class, field, method, enum, enum member, state field, struct, or struct field. A parameter carries its attributes inline, before the type: `@range(0, 10) Int value`.

`@formerly("old_name")` is built in. The argument is a non-empty string constant, different from the current name. It is allowed on state fields, class fields, classes, methods, enums, enum members, structs, and struct fields. Repeated `@formerly` attributes stay in source order. A program cannot declare an attribute named `formerly`.

No module code runs to evaluate an attribute. An argument that is not a constant is a compile error.

## Expressions

Integer, float, string, and `true` / `false` / `None` literals. `//` and `%` are integer division and remainder with floor semantics. `/` requires floats. Arithmetic on `Int` traps on overflow, division by zero, and `INT64_MIN // -1`.

`==` and `!=` compare values. Ordering (`<`, `<=`, `>`, `>=`) is only for `Int` and `Float`. Composite values support `==` and `!=` only.

`#collection` is the length of an array, map, or string. String length and `text[index]` count Unicode code points, not bytes. `text[index]` returns a one-code-point string and traps when the index is out of range. `items[index]` reads an array or map. `items[index] = value` writes one. `items.push(value)` appends to an array and yields `None`. `table.get(key)` yields `V?` and does not trap when the key is absent. `value.len()` is the same count as `#value` for arrays, maps, and strings.

Tuple literals keep a trailing comma: `(1, "two",)`. `(1)` is a grouped expression, not a tuple. `a, b = pair` writes an existing pair of locals.

Struct construction is `Point(1, 2)` in field order. An enum member is `Mode.Idle`.

Some names are reserved constructors: `Some`, `Ok`, and `Err`. They are not types and cannot be used as function or state names.
