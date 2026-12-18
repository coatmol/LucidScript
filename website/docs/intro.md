---
title: LucidScript
slug: /
---

# LucidScript

LucidScript is a small, statically typed language for embedding scripts in an application. Write `.luc` source, compile it to a `.lux` module, and call its exported functions from the command line or an application that embeds the virtual machine.

```text title="hello.luc"
export String Greet(String name)
    return "Hello, " + name + "!"
end
```

`lucid run hello.luc Greet Ada` prints `Hello, Ada!`. The CLI calls `Greet` and prints its return value; the script doesn't need a printing function.

## Find your starting point

- [Quickstart](./quickstart.md): build `lucid` from source and run the program above.
- [Tutorial](./tutorial.md): write a small program with functions, a loop, and a choice.
- [Examples](./examples.md): look up a key, handle a recoverable error, or work with structured state.
- [Language reference](./syntax.md): look up declarations, operators, and control flow.
- [Tooling](./cli.md): check and compile scripts, inspect modules, or [connect an editor](./editor.md).
- [Embedding](./runtime.md): call scripts from an application, bind host functions, and manage state.

There is no executable top-level body or required `Main` function. The host chooses which export to call. It also supplies capabilities such as logging and owns the lifetime of each script instance.
