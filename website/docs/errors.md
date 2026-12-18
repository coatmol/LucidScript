---
title: Errors
---

# Errors

Expected absence and expected failure are values. Faults are traps. A trap poisons the instance: later calls return `LUCID_ERR_POISONED` until the instance is destroyed. A snapshot can still be taken from a poisoned instance; it is marked possibly inconsistent.

| Situation | Status |
| --- | --- |
| Array or string index out of range, or a negative index | `LUCID_ERR_TRAP_INDEX` |
| `map[key]` when the key is absent | `LUCID_ERR_TRAP_MISSING_KEY` |
| `!` on `None` or on `Err` | `LUCID_ERR_TRAP_OPTIONAL` |
| Integer overflow, or `INT64_MIN // -1` | `LUCID_ERR_TRAP_OVERFLOW` |
| Integer division or remainder by zero | `LUCID_ERR_TRAP_DIV_ZERO` |
| Instruction fuel exhausted | `LUCID_ERR_LIMIT_FUEL` |
| Instance memory limit exceeded | `LUCID_ERR_LIMIT_MEMORY` |
| Call stack deeper than the limit | `LUCID_ERR_LIMIT_STACK` |
| `assert` condition is false | `LUCID_ERR_TRAP_ASSERT` |

Float division by zero is not a trap. It follows IEEE-754.

A compile diagnostic has a stable code, a source span, and, when the fix is mechanical, a suggestion. The parser keeps going after a bad declaration, statement, or block, so one function can report every independent syntax error in that check. Semantic type errors still stop at the first one. The compiler underlines the line and prints the replacement. `lucid check --previous-manifest old.json` reports `missing-formerly` when a state field was renamed and the new field has no `@formerly` for the old name. Close names, an `Int` used where a `Float` is required, an optional used as its inner type, a non-`Bool` condition, a missing return, a missing colon, a missing field default, and `wait` used as a value each carry that kind of suggestion.

Compile-time diagnostics name the construct that is wrong: an unknown type, a struct over 8 words, a struct cycle, a non-boundary export or extern, a reserved constructor name, a map key type that is not `Int`, `Bool`, `String`, or an enum, a `?` whose enclosing function does not return a result with the same error type, a private field read, an override that changes a signature, a subclass `init` that uses `self` before `super().init`, a lambda with no expected function type, a missing or cyclic import, a use of a name another module did not export, and ordering of handle values.

`assert False` is an ordinary trap and poisons the instance. There is no `try`. Traps are reported to the host with the source line of the faulting instruction when debug info is present. Running out of fuel while resuming a task is the same fuel trap: the instance is poisoned and the task token becomes invalid.
