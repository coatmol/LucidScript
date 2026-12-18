# LucidScript embeddable language: design

Status: **approved in review with changes**. The public C API header is the
first Milestone 1 deliverable and is under review before implementation is
built against it. This document is deliberately normative about observable
behaviour and the C boundary; data structure and file-format details that do
not affect users or hosts are left to implementation.

Review changes applied to this revision: the project and tooling are named
LucidScript (`lucid`); source files are `.luc` and compiled modules are `.lux`;
a read-only snapshot may be taken from a poisoned instance and is flagged as
possibly inconsistent; `Handle<T>` values support `==` and `!=`; Milestone 2 is
split into separately committed and tested sub-milestones with `wait` last; the
C API header is delivered for review before implementation; and module-loader
fuzzing is part of Milestone 1.

The design is general purpose. "Host" means any program embedding LucidScript through
the C API. Nothing here depends on a particular application, domain, engine, or
editor.

## 1. Decisions at a glance

| Topic | Decision |
| --- | --- |
| Execution target | A LucidScript-specific, verified, stack-based bytecode VM. No LLVM and no Wasm in the core. |
| Module artifact | A versioned, self-contained binary file (`.lux`), validated completely before use. Loading needs no compiler. |
| Runtime | C++20 library with no third-party runtime dependencies. Public boundary is one C11-compatible header. |
| Language typing | Static, nominal, with local inference and no implicit `Any`. Conditions are `Bool`; there is no truthiness. |
| Errors | Explicit `Result<T, E>` and optionals for expected failures. Runtime faults are uncatchable traps reported to the host. A trapped instance is poisoned. |
| Suspension | A `wait` statement and stackful, heap-resident VM frames. The host owns and resumes tasks. |
| Memory | One non-moving, precise, mark-sweep tracing GC per instance. Memory is pre-checked against a per-instance limit. |
| Limits | Per-instance memory and stack depth; fuel per call or resume. All are enforced by VM checks, not by native mechanisms. |
| Hot reload | Load the new module beside the old one, snapshot the old instance, create a new instance, restore by name then `@formerly`, and report every field not restored. |
| Metadata | Compiled once into the module; `emit-manifest` serializes the same metadata as JSON. It never executes module code. |
| Host handles | Validated tokens in runtime-owned tables, not raw pointers. The runtime pointer and host input buffers remain ordinary C pointer contracts. |
| Deferred | User-defined generics, interfaces, enum payloads/pattern matching, object-graph snapshots, native JIT, formatter. |

## 2. Scope and compatibility

The standalone language and the embedded engine are the same language and the
same VM. Embedding adds explicit host imports, exports, instance state, limits,
inspection, and lifecycle APIs; it does not add a separate dialect or a global
"application mode".

Initial accepted source files use the extension `.luc`; compiled modules use
`.lux`. Source text is UTF-8. `#` starts a comment. Indentation defines blocks
as it does today. Semicolons remain accepted statement separators, although
one statement per line is the normal style.

The only syntax that the current repository accepts is arithmetic and
assignment at top level. LucidScript modules do not have executable top-level
statements; the same expressions remain valid inside functions. There are no
real existing programs to migrate. Section 13 lists every syntax addition and
the two meaningful rule changes.

## 3. Execution target

### 3.1 Requirements that decide the choice

A target must provide all of the following with the same semantics on every
supported host platform:

- deterministic per-instruction fuel accounting, including inside collection
  operations and without relying on wall-clock signals;
- a hard per-instance memory accounting boundary and a clean allocation-failure
  path;
- a language stack that cannot overflow the host's native stack;
- precise source-located traps and a stack trace, including after a suspend and
  resume;
- by-value structs and opaque host handles without allocating on the host heap;
- cheap, reliable suspension and resumption under host control;
- inspection of locals, fields, and call frames for the debugging API;
- a small C embedding surface that does not expose a large third-party engine
  API or force a particular engine version on hosts.

### 3.2 Option A: WebAssembly

Wasm could be produced either through LLVM's `wasm32` target or by a new, lighter
Wasm emitter, and executed by an embeddable Wasm engine.

Strengths:

- Mature engines already implement validation, linear-memory isolation, and
  efficient execution. A memory-safety bug in generated Wasm is unlikely to
  escape the engine's sandbox.
- Wasm is portable, and engines exist for many host platforms.
- Debug information and host-call mechanisms are established in that ecosystem.

Costs for this project:

- **Not an existing capability.** The current LLVM backend emits only a few
  arithmetic instructions. Using LLVM for Wasm would add a large build-time
  dependency and still require the entire LucidScript type system, runtime object model,
  metadata, and trap mapping. A direct Wasm emitter gives up LLVM but is still
  a second full backend.
- **Engine dependency.** The host would either link a Wasm engine or LucidScript would
  ship and wrap one. That is a major dependency with its own release cadence.
  The engine's C API would sit underneath the small LucidScript API, so LucidScript would have
  to own versioning, handle validation, and error translation anyway.
- **Fuel is not uniform.** Fuel metering is engine-specific, and host calls,
  bulk-memory operations, and GC or runtime helpers do not automatically map to
  LucidScript fuel. Collection operations with internal loops would need explicit
  accounting regardless of target. Fuel must remain deterministic and complete.
- **Suspension is the largest mismatch.** WebAssembly stack switching is not a
  uniformly available, mature facility across engines. The portable fallback is
  to transform LucidScript functions into state machines at compile time. That interacts
  with closures, loops, nested calls, debugger stepping, and preserving locals
  for inspection; it is substantial complexity in the compiler.
- **Host values.** Structs passed by value become multiple Wasm parameters or
  linear-memory copies; handles become indices into host tables. This is
  workable, but the mapping is ours and must be specified and tested. It saves
  little over defining the same ABI directly on the VM.
- **Debugging and errors.** Source-level single-step, stack traces through
  indirect calls, and inspection of typed locals require a LucidScript-specific layer
  over engine debugging interfaces. Traps from the engine must be classified
  and augmented with LucidScript source locations.
- **Hot reload is not provided.** Snapshot encoding, matching, and type
  compatibility are LucidScript work in either design.

Wasm is the better choice when a host mandates Wasm, when near-native
throughput is required immediately, or when an engine is already a fixed part
of the product. None is a requirement here.

### 3.3 Option B: a LucidScript bytecode VM (recommended)

The compiler emits a typed bytecode for a LucidScript-specific stack machine. A
verifier checks the complete module before any instruction runs. The VM owns
its value stack, call frames, object heap, tasks, breakpoint machinery, and
resource accounting.

Why this fits the requirements:

- Fuel is decremented at one well-defined point in the instruction dispatch
  loop. Instructions with internal repetition additionally consume fuel in
  proportion to the work they do.
- Memory allocation goes through one instance allocator that checks the limit
  before committing. There is no hidden allocation in an engine runtime.
- Language calls use VM frames, not native recursion. Stack exhaustion is an
  explicit frame-count check.
- `wait` simply leaves the current frame chain on the heap and returns control
  to the host. Resuming continues the same frames. No state-machine transform
  is needed.
- Traps and debugging operate on the same representation. A source map from
  instruction index to file/line/column serves both error traces and
  breakpoints. Locals are already in named frame slots.
- The C API is the primary API. There is no engine API underneath it to wrap or
  version.
- The module format can carry LucidScript types, metadata, attributes, initial values,
  and debug information directly rather than encoding them in custom Wasm
  sections.

Costs:

- LucidScript owns the security boundary: module validation, bytecode verification,
  bounds and overflow checks, object layout, and fuzzing. This is real risk,
  mitigated by keeping the instruction set small and checked.
- Interpreted performance will be below optimized Wasm or native code. This
  language prioritizes embeddability and predictable limits; a future optimized
  interpreter or optional JIT tier can be added behind the same module format
  and API without changing semantics.

### 3.4 Native code generation rejected

Native code can be sandboxed with guard pages, explicit checks, signal handlers,
and instrumentation inserted by the compiler. It is still unsuitable as the
required target: a code-generation or runtime bug becomes a host-process crash;
fuel and stack limits depend on platform-specific instrumentation; precise
resume and inspection are difficult; and a native artifact is not a portable
module. It may only be considered later as an optional acceleration tier whose
observable semantics are proven identical by the conformance suite.

### 3.5 VM shape

- **Stack machine with fixed-width instructions.** Instructions are 32 bits:
  an 8-bit opcode, a flags byte, and a 16-bit operand, with a wide prefix for
  32-bit indexes. Branch targets are instruction indexes. There is no computed
  jump.
- **Typed verification.** Verification performs abstract interpretation of
  types and stack heights over the control-flow graph. Every reachable
  instruction boundary has one known stack shape. Locals have fixed declared
  types (a local's type may be a supertype, with checked downcasts only through
  explicit language operations). Merge points must agree.
- **Runtime checks remain.** Verification makes malformed modules unable to
  corrupt memory, but generated code is still checked at the points where
  language faults are possible: bounds, optional presence, integer overflow,
  divisor zero, reference casts, GC allocation size, frame depth, and resource
  limits. The VM never forms a pointer from an unchecked module integer.
- **Values.** A `Value` is a tagged slot. Scalar or reference values fit in a
  small header and payload; value structs are stored inline up to the
  documented limit of eight 64-bit words. Copies are copies of the whole slot,
  so structs never require a heap allocation. Reference values are managed
  pointers into the instance heap. The GC traces values using static type
  information in frame maps, not by guessing from integer-looking bits.
- **No native recursion.** Calls, closures, and suspension share the same
  explicit frame representation. Host callbacks are the only native calls made
  by the VM.
- **Threading.** A VM and its heap belong to one instance. An instance rejects
  concurrent or reentrant mutation with `LUCID_ERR_BUSY`. Separate instances have
  separate VM state and may execute on separate threads. Immutable loaded
  modules and the runtime handle table are the only shared structures.

## 4. Compiler pipeline and module format

### 4.1 Pipeline

1. **Source manager** assigns file IDs and maps byte offsets to line, column,
   and UTF-8/UTF-16 positions when needed.
2. **Lexer** produces tokens with spans. Canonical LucidScript blocks are
   delimited by `end`; indentation is cosmetic. Legacy colon/indentation blocks
   are still tokenized for the transition period. No exceptions are used for
   user errors.
3. **Parser** builds a lossless-enough syntax tree with a span on every node.
   It performs error recovery at statement and declaration boundaries so one
   run can report several errors. Syntax is parsed without knowing types.
4. **Import resolver** loads source modules relative to the importing file. The
   result is a static module graph. Imports are bundled into one artifact; there
   is no runtime module linking or dynamic import.
5. **Declaration and type checking** resolves names, types, inheritance,
   overrides, closures, definite initialization, constant expressions, ABI
   compatibility of exports and externs, and attributes. It produces a typed
   high-level representation with every type explicit.
6. **Lowering** produces bytecode, class layouts and vtables, closure
   environments, state-machine-free suspension points, constant pools, and
   debug tables. The compiler emits no native code.
7. **Verification** runs the same verifier the loader runs. A successful build
   therefore proves the artifact passes load-time checks.
8. **Module writer** lays out sections deterministically, computes the
   checksum, and writes the file.

Deterministic output for identical inputs and flags is a requirement: it makes
golden tests, content hashes, and incremental caching reliable. Paths are
stored as given or relative to an explicit source root; they are not absolutized
unless the user asks.

### 4.2 Module file v1.0

All integers are little-endian. There is no native pointer or host structure
layout in the file.

- **Header:** magic `LUXM`, format major/minor (`1.0`), flags, section count,
  total file size, and a CRC-32 of the file with the checksum field zeroed.
- **Section directory:** each entry has an ID, flags, 64-bit offset, and 64-bit
  length. Sections are aligned, non-overlapping, entirely inside the file, and
  referenced only through bounds-checked slices.
- **Sections:** source file table; type descriptors; imports; exports; instance
  state fields; constants; functions; bytecode; attributes and other metadata;
  line/column tables; and optional local-variable debug tables.
- **Strings and indexes:** length-prefixed UTF-8 with validity checked on load.
  Every index is range-checked before use. Counts and sizes are checked against
  remaining input before allocation, so a small malformed file cannot request
  an enormous allocation during loading.
- **Versioning:** the major version changes incompatibly. A loader accepts the
  same major version and rejects unknown required sections or flags. A minor
  version may only add optional, ignorable sections. The compiler records its
  own version in metadata, but that does not affect load compatibility.
- **Validation:** loading parses no code and runs no module function. It
  verifies the structure, all type and reference tables, attribute payloads,
  static resource declarations, every function's control flow, operand types
  and stack heights, local indices, and debug table ranges. Failure returns
  `LUCID_ERR_BAD_MODULE` with a structural location such as a section and offset.

A module is immutable after loading. Instances pin the module they use. The
runtime permits several loaded modules with the same name and different
contents; a "new version" is simply another loaded module, so the old and new
versions can coexist during reload.

### 4.3 What is in a module

A module contains all code and metadata needed to run without source files or
the compiler. It does not contain absolute host addresses, host callbacks, heap
objects, initial mutable state, or machine code. Instance state fields have
constant initial values in the module; each instance gets its own copy on
creation. Extern functions and extern handle types are declarations only; they
are bound at instance creation.

## 5. C API and value ABI

### 5.1 Shape and ownership

There is one public header, `lucid/lucid.h`, usable from C11 and C++. Functions
have `extern "C"` linkage under C++, use only fixed-width integers and opaque
types, and return a `lucid_status`. They never throw or let a C++ exception cross
the boundary. There is no global runtime, global error buffer, or thread-local
state.

The public API covers:

- runtime create/destroy and per-runtime live counters for leak diagnostics;
- module load from a caller-supplied byte range and explicit module release;
- instance create from a module plus a host import table, snapshot and restore,
  and destroy;
- exported function lookup and task start/run/resume;
- instance state field get/set by name, plus metadata lookup and manifest JSON;
- limit configuration at instance and call scope;
- error retrieval;
- snapshot inspection through read-only data values and views;
- debug sessions: breakpoints, stepping, frames, locals, and fields.

The exact reviewed header is `include/lucid/lucid.h`.

Only the runtime pointer is a raw pointer that the host must keep valid. Module,
instance, task, snapshot, report, view, and type references are small value
tokens containing a slot index and generation. The runtime validates every
token against its own table before doing anything. Stale, forged, destroyed, or
cross-runtime tokens return `LUCID_ERR_BAD_HANDLE`; they are never dereferenced.
This also allows a runtime to diagnose a token that outlived its instance.
Instance operations
check ownership and a busy flag, so concurrent use of one instance returns an
error rather than racing.

Input buffers are copied before the call returns. Runtime-returned variable-size
data uses a runtime-owned buffer released by a LucidScript function, never by the host's
allocator. Strings returned as call results are borrowed views valid until the
next call on that instance or its destruction; the host copies them to retain
them. Host callback arguments are borrowed only for the duration of the
callback; return values are copied into the instance before the callback
returns.

Errors are written into a caller-provided `lucid_error` containing fixed-capacity
message, source file, line, column, and stack-trace storage, with truncation
explicitly flagged. Fixed storage makes errors thread-local-free and
independent of later API calls. Error codes are append-only; the names and
numeric values of existing codes do not change.

### 5.2 Values crossing the boundary

ABI-compatible types are:

- `Int`: signed 64-bit, two's complement;
- `Float`: IEEE-754 binary64;
- `Bool`: separate from integers;
- `String`: valid UTF-8, given as pointer and byte length; embedded NUL is
  allowed; invalid UTF-8 is rejected;
- `None` as a unit return kind;
- a value struct declared in the module and composed only of primitives, enums,
  and nested value structs; and
- `Handle<T>` for a declared extern handle type.

Exported and extern function signatures must use only these types. A richer
value has to be exposed through a function that projects it into ABI types. The
module still uses arrays, maps, classes, closures, and so on internally.

A public `lucid_value` is a tagged union containing the scalar, a string view, a
handle, or a struct value. A struct value consists of a type reference, a word
count, and at most eight 64-bit words passed by value. Field order is
declaration order; nested structs are flattened; every scalar field occupies
one word (`Bool` as 0 or 1, `Int` as its bit pattern, `Float` as its IEEE-754
bits, an enum as its ordinal). The manifest publishes the layout, and API
helpers read and write fields by name or word index. No pointer, string, or
managed reference may appear in a value struct.

`Handle<T>` is an opaque 64-bit host token plus its handle type. The VM never
dereferences, hashes, or inspects the bits. The host alone decides which tokens
are valid. Language code cannot create a handle, convert it to an integer, or
read its bits; it can store it, pass it, return it, pass it to host functions,
and compare two handles of the same type with `==` or `!=` (equality only, with
no ordering or hashing). Equality compares handle type and bits and exposes no
other information. Handle types are declared with `extern handle Name` and
interned by qualified name in a runtime, so a handle can be handed to a newer
module version that declares the same handle type. Whether the token still
means anything is the host's decision. Handles are not serializable.

An instance's host import table maps each declared extern function name to a C
callback and an opaque host context pointer. Every declared import must be
present at instantiation; extra table entries are ignored. An import is
callable only if declared and bound. A callback returns success or an error
status with a message. It must not throw, longjmp, or call back into the same
instance; a reentrant call is detected as `LUCID_ERR_BUSY`. A callback failure is
reported at the call site with the callback's message plus the language stack
trace.

## 6. Language design

This section defines the semantic surface needed by the requirements. It is not
a complete grammar; the rules below are what implementations and tests must
agree on.

### 6.1 Types, inference, and values

Primitive types are `Int`, `Float`, `Bool`, `String`, and `None`. Built-in
generic types are `Array<T>`, `Map<K, V>`, `Result<T, E>`, tuples
`(T1, T2, ...)`, function types `(T1, ...) -> R`, and `Handle<T>`. User-defined
types are classes, structs, enums, and extern handle types. `T?` is optional.

- Function parameters, return types, fields, state fields, struct fields,
  generic arguments, and non-defaulted locals in public signatures are
  annotated. Local variable types are inferred from their initializer. An
  empty array or map literal needs an expected type; there is no global
  inference and no "unknown" type that survives checking.
- Integer literals are `Int` unless the expected type is `Float`, in which case
  an exactly representable literal is accepted as `Float`. There are no other
  implicit numeric conversions and no implicit conversion to `Bool`. `Int` and
  `Float` can be converted only by explicit built-ins such as `to_float(x)` and
  checked `to_int(f)`.
- Conditions in `if`, `while`, and `assert` must be `Bool`. `and`, `or`, and
  `not` operate only on `Bool` and short-circuit. There is no truthiness of
  numbers, strings, collections, optionals, or objects.
- `Int` arithmetic is 64-bit. Overflow, division by zero, and `INT64_MIN // -1`
  are traps. `//` and `%` use floor semantics. `/` requires `Float` operands.
  Float arithmetic follows IEEE-754, including infinities and NaN; float
  division by zero is not a trap. NaN is not equal to itself.
- `String` is immutable, valid UTF-8, and compares by code-point sequence.
  Strings have length in bytes for the ABI and code-point-aware operations in
  the language. Indexing is range-checked.
- `Array<T>` is a growable, mutable, reference-semantic sequence with
  non-negative indexing. `Map<K, V>` is a mutable hash map. Keys are `Int`,
  `Bool`, `String`, or enums; insertion order is unspecified. `m[k]` traps if
  the key is absent; `m.get(k)` returns `V?`. Assignment of arrays, maps,
  objects, and closures copies the reference, not the contents. Structs and
  tuples have value semantics; tuples are immutable and may contain references.
- There is no null. An optional is either `Some(value)` or `None`, written
  `T?`. A `T?` is not a `T`: it must be checked with `is None` / `is not None`
  or `??`, narrowed by a control-flow check, or explicitly unwrapped with
  postfix `!`. The `!` operator traps on `None`. `a ?? b` evaluates `b` only
  when `a` is `None` and has type `T` when `a` has type `T?` and `b` has type
  `T`.
- `Result<T, E>` is `Ok(value)` or `Err(error)`. Postfix `?` on a
  `Result<T, E>` expression returns the `Err` value from the enclosing function
  when it is an error, otherwise produces `T`. The enclosing function must
  return `Result<_, E>` with the same error type. `?` never catches traps.

### 6.2 Declarations and control flow

LucidScript uses a C-like declaration syntax with Lua-style `end`-terminated
blocks. Indentation is cosmetic: a block ends at `end`, not at a change in
indentation. Source is a sequence of declarations: imports, externs,
attributes, constants, state fields, structs, enums, classes, and functions.
`export` makes a declaration visible to importers and, for root-module
functions, to the host. There is no executable module body. A module-level
typed declaration is per-instance mutable state; `const` declares an immutable
constant.

```
extern handle Resource

extern Bool hostWrite(Resource id, String message)

Int attempts = 0
const Int MAX_ATTEMPTS = 3

export Bool Record(Resource id, String message)
    attempts = attempts + 1
    if attempts > MAX_ATTEMPTS then
        return False
    end
    return hostWrite(id, message)
end
```

Top-level state fields are per-instance and accessed by name inside functions;
every field is host-visible in metadata. Imports are static and bundled at
compile time. A module's exported functions can be called by the host;
non-exported functions cannot.

Function declarations are `Type name(Type param, ...)` followed by statements
and `end`; `Void` is the source spelling of the `None` return type. Explicit
local declarations use the same `Type name = expression` form as module state;
locals without a type are inferred from the initializer.

Control flow is `if condition then` / `elif condition then` / `else` / `end`,
`while condition do` / `end`, `for name in expression do` / `end` (including
the destructuring form `for i, n in expression do`), `break`, `continue`,
`return`, and `pass`. `for` iterates arrays, strings (code points), maps
(keys), and ranges. Loop variables are fresh bindings on every iteration, so
closures created in a loop do not all capture the last value. `assert` is
available for development checks and is an ordinary trap when it fails. There
is no `try`, `except`, `raise`, `with`, `async`, `await`, or `global` statement
in the language.

Naming conventions are encouraged by compiler warnings rather than hard
errors: `PascalCase` for types/classes and exported functions, `camelCase` for
private and local functions, and `SCREAMING_SNAKE_CASE` for constants. The
legacy `def`/colon/indentation syntax is accepted during the transition but is
not the canonical style.

### 6.3 Classes, inheritance, and methods

```
class Counter
    Int value = 0
    Int step = 1

    Void init(Int start = 0)
        self.value = start
    end

    Int bump()
        self.value = self.value + self.step
        return self.value
    end
end

class NamedCounter(Counter)
    String name = ""

    Void init(String name, Int start = 0)
        super().init(start)
        self.name = name
    end

    Int bump()
        return super().bump()
    end
end
```

- Single inheritance only. Fields are declared in the class body with a type
  and a constant default. Every field always has a value; allocation installs
  all defaults before `init` runs. If a class declares `init`, it returns no
  value and is run by construction `ClassName(...)`. A subclass `init` must
  call `super().init(...)` before using `self`. If it declares no `init`, it
  inherits the base initializer. `super().method(...)` calls the base
  implementation. Field access and assignment are statically resolved; method
  calls dispatch dynamically through the class vtable.
- Overrides must have the same parameter types and return type. Constructors
  are not values and cannot be overridden except by declaring `init`.
- All instance fields are private to methods of the class and its subclasses in
  source code; the host reads and writes them through the explicit debugging
  and state APIs, which are not constrained by source visibility. There are no
  properties, operator overloads, metaclasses, or multiple inheritance.
- Classes are heap objects owned by an instance. They cannot cross the ABI as
  values. A class can hold references to any language value, including
  closures and handles.

Interfaces are not in v1. Single inheritance plus dynamic dispatch covers the
required object model; adding interfaces later adds a type and vtable shape, not
a change to existing class semantics.

### 6.4 Structs, enums, and tuples

```
struct Vec3
    Float x
    Float y
    Float z
end

enum Mode
    Idle
    Running
    Paused
end
```

- Structs are immutable value types with named fields. They are constructed
  with positional arguments in declaration order. They may contain only `Int`,
  `Float`, `Bool`, enums, and other structs, recursively, up to eight 64-bit
  words in total. They contain no strings, collections, optionals, handles, or
  references. Assignment, argument passing, and return copy the value inline.
  Mutating a field is not allowed; construct a new struct. Struct values can be
  stored in arrays, maps, class fields, and state fields without per-element
  heap allocation. A struct's constructor with constant arguments is a constant
  expression.
- Enums in v1 are fieldless nominal types with a fixed list of members. Each
  member has a stable name and an ordinal. `Mode.Idle` is a value; only `==` and
  `!=` are defined, and there is no cast to or from `Int` in the language.
  Payload-carrying variants and pattern matching are deferred; optionals and
  `Result` cover the common sum-type uses.
- Tuples are immutable, fixed-length, heterogeneous product types. `(a, b)` and
  the one-element form `(a,)` construct them; `a, b = pair` destructures.
  Tuples containing only serializable values are serializable.

### 6.5 Closures and functions

Named functions are first-class values. Lambda syntax is
`lambda x, y: x + y`; parameter and return types come from the expected
function type, and a lambda without an expected function type is a diagnostic.
Lambdas capture local bindings, not copies. Captured variables that are assigned
are stored in GC-managed cells shared by the closures and the enclosing
function. Loop variables have per-iteration cells. A closure can be stored in a
field, collection, or state, returned, and called after its creating function
has returned. Closures and function values are not ABI-compatible and are not
serializable. There are no default arguments for lambdas and no variadic user
functions.

### 6.6 Generics

Generics are minimal and built in: `Array<T>`, `Map<K, V>`, `Result<T, E>`,
tuples, function types, optional, and `Handle<T>`. There are no user-defined
generic classes, functions, structs, or traits in v1. Collection operations are
compiler-known built-ins, not generic user code. Runtime type descriptors for
generic arguments are present in the module so the GC knows which slots are
references; there is no `Any` or unchecked cast that can confuse it.

### 6.7 Modules and imports

`import util` binds the module name `util`; `from util import Counter` imports
an exported declaration directly. Imports resolve to sibling `.luc` files and
must be acyclic. All reachable source modules are compiled into one `.lux`
file; importing another compiled module at run time is not a feature. A module
can export classes, structs, enums, functions, constants, and attribute types.
Its exports are available to importers; only root-module exported functions are
host entry points. Each bundled module keeps its own `state` namespace; the
root uses `state.x`, and another module's fields are `util.state.x` from the
root and are reported with qualified names in metadata. Imports grant code
visibility only, never authority.

### 6.8 Cooperative suspension

```
export def work() -> Int:
    state.phase = 1
    wait
    state.phase = 2
    return state.phase
```

`wait` is a statement. Calling `work` runs until `wait`, then returns the
suspended task to the host. The complete frame chain, locals, operand stacks,
and program counters are instance heap data, not native stack. The host may run
other tasks or calls on the same instance, then resume this task with a fresh
fuel budget. Resuming continues after `wait`. When the function finally
returns, the host receives its result. A task that is never resumed is simply
destroyed with the instance or released explicitly.

Suspension is stackful and does not require callers to be marked `async`;
any function may contain or call a function containing `wait`. Each `wait` is
an ordinary bytecode instruction and costs one fuel unit. A host callback
cannot suspend; it either returns or returns an error.

### 6.9 Error model

Two mechanisms, deliberately separate:

- **Expected failure** is a value: `Option` for "may be absent" and
  `Result<T, E>` for "may fail with a typed reason". The type system requires
  handling or explicit propagation with `?` or `!`. These are not host errors
  unless the caller lets them become one.
- **Faults** are traps: bad index, missing map key, failed optional unwrap,
  integer overflow, division by zero, failed cast, failed assertion, stack
  exhaustion, memory exhaustion, fuel exhaustion, and a host callback reporting
  an error. A trap aborts the active task, cannot be caught by language code,
  and is returned to the host with a code, message, source location, and trace.

After a trap the instance is **poisoned**: metadata queries, token release, and
a read-only snapshot still work, but state reads/writes and starting or
resuming code return `LUCID_ERR_POISONED`. The snapshot is allowed because the
host may need to recover diagnostics or salvage state, and it is flagged
**possibly inconsistent**: an allocation or budget failure may have occurred
after a mutation and before control returned. It is still memory-safe to read
and encode; restoring it into another instance requires the host's explicit
opt-in and is reported as such. This avoids continuing with half-applied
mutations after a trap. The host most commonly discards the poisoned instance
and creates a fresh one. Compile-time errors are never traps; they prevent
module creation.

## 7. Memory management

### 7.1 Chosen scheme

Each instance has one **precise, non-moving, mark-sweep tracing GC** over a
dedicated heap and its VM stacks and task frames.

- Roots are instance state slots, all live task frames and operand stacks
  (using per-instruction type maps), closure environment cells, and explicitly
  rooted host-visible data while a host call is active. Host stack scanning is
  never used.
- Objects never move. This keeps references held by an active host callback,
  task token, or debugger view valid while the instance is not destroyed, and
  avoids write barriers in the first version.
- There are no finalizers in v1, so collection timing is not observable to
  language code. Resource release belongs to the host that owns a resource and
  is tied to handle lifetime, not to GC.
- Collections are requested by allocation pressure. An allocation first checks
  the space it would need against the memory limit. If the limit permits it
  after collection, a collection runs and the allocation is retried once. If it
  still does not fit, the allocation traps with the memory-limit error before
  any object header or slot is committed.
- Memory accounting covers instance-owned heap objects, their payloads, VM
  stacks, task frames, and VM-side bookkeeping. Immutable loaded module code,
  runtime handle tables, and host allocations are not instance memory. The
  limit is a hard cap on accounted bytes, not a reservation of physical memory.
- Struct values are inline and contain no references, so the tracer skips
  their words. Handles are opaque bits and are not traced as host resources.
- Value stacks and object fields are statically laid out. Where a slot has a
  supertype, its descriptor marks whether it can hold a reference, so a
  reference is never inferred from a scalar bit pattern.

Collection work is bounded by the instance's memory limit. It is not charged to
fuel in v1 because fuel is a per-call computation budget; GC work is instead
bounded by the memory limit and does not depend on host state. A future
incremental collector can charge work without changing the API.

### 7.2 Why not the alternatives

- **Reference counting with cycle handling.** Reclamation is prompt and local,
  but cycles require a separate cycle collector anyway, the collector must
  solve the same root and type-map problems, and refcount traffic and missed
  decrements create leak risk. Handle/task ownership also adds tricky external
  counts. Mark-sweep has one correctness mechanism.
- **Pure reference counting without cycles.** Unsuitable: object graphs with
  parent/child links and shared closure cells naturally form cycles, and leaks
  would occur under a hard memory limit.
- **Arena or region scoping.** Regions work for request-scoped temporary data
  but not for long-lived mutable objects, suspended tasks that outlive calls,
  or independent destruction of objects. They would force either unbounded
  growth until instance destruction or manual escape rules.
- **A moving/compacting collector.** It fixes fragmentation but requires
  updating every reference, pinned host-visible value, and debugger view. It is
  not needed for correctness and makes the C boundary harder. It can be added
  later behind the non-moving object handle rules.
- **Generational or concurrent collection.** Useful for throughput, but adds
  barriers, root re-scanning, and scheduling complexity. The first version
  optimizes for a small trusted core.

Trade-off accepted: a collection may pause execution in proportion to live
memory, bounded by the instance's limit. For strict latency hosts, the memory
limit is the control.

## 8. Attributes, metadata, and the manifest

### 8.1 Attribute syntax and declarations

Attributes use Python-style `@` lines on classes, fields, methods, enum types,
enum members, state fields, structs, and struct fields. Parameters use the same
syntax inline before the parameter name:

```
attribute range(min: Int, max: Int)
attribute tooltip(text: String)

@tooltip("A counter")
class Counter:
    @range(0, 100)
    health: Int = 50

    def set_health(
        self,
        @range(0, 100) value: Int,
    ):
        self.health = value
```

An attribute declaration introduces a nominal attribute type in the module and
binds its argument fields with types. `@name(args)` constructs a compile-time
attribute value; arguments may be positional or named and are type-checked
against the declaration. Imported attribute types may be used after import.
Attributes can be repeated. Their order is preserved. Attribute values can
contain only compile-time constants: literals, constant operators, other
attribute-safe constant values, enum members, struct values, arrays, tuples,
and constant declarations. No module code runs to evaluate them.

The compiler owns only the built-in `@formerly(old_name: String)` attribute.
It is allowed on state fields, class fields, classes, methods, enum types,
enum members, structs, and struct fields. It is repeatable and its argument
must be a non-empty string constant different from the current name. Its
metadata drives rename matching and tooling. Every other attribute is opaque,
typed metadata: the compiler records it but attaches no language semantics to
`@range`, `@tooltip`, or any user type. Target restrictions for user attributes
are not enforced in v1 beyond syntactic placement.

### 8.2 Constant defaults

Every class field and state field requires an initializer that is a compile-time
constant. Optional fields may rely on an implicit `None` default. Struct
constructors with constant arguments are constants. Constant evaluation uses
checked arithmetic, rejects division by zero and non-finite float results, and
records a canonical typed value. A non-constant initializer is a compile-time
error with a suggestion to move the computation into `init`. This guarantees
that a tool reading metadata alone can show every field's default without
running code.

### 8.3 Metadata in the module

The metadata section stores the same typed records the runtime uses for
inspection: attribute type declarations and attribute values, qualified type
names, bases, field names and types, field defaults, method signatures and
defaults, state fields, exports, imports, struct layouts, enum ordinals, source
files, and `formerly` names. It is not JSON inside the binary and contains no
needles or formatting. JSON is a projection of it.

### 8.4 Manifest JSON schema

`lucid emit-manifest` compiles a source module or accepts an already compiled
module, validates it, and prints manifest JSON. It never instantiates a module
or invokes a function. The schema identifier is `lucid.manifest/1`, published as
`docs/manifest.schema.json` with a prose guide in `docs/manifest.md`. The
schema is closed: unknown fields are errors for tools claiming to validate
version 1.

Top-level shape:

```json
{
  "schema": "lucid.manifest/1",
  "generator": {"name": "lucid", "version": "0.1.0"},
  "module": {
    "name": "main",
    "format": "1.0",
    "source_hash": "sha256:...",
    "has_full_debug_info": true
  },
  "sources": [{"path": "main.luc"}],
  "attribute_types": [
    {"name": "main.range", "params": [
      {"name": "min", "type": {"kind": "int"}},
      {"name": "max", "type": {"kind": "int"}}
    ]}
  ],
  "states": [],
  "structs": [],
  "enums": [],
  "classes": [],
  "externs": [],
  "functions": [],
  "exports": [],
  "imports": []
}
```

The sections contain:

- `states`: `name` (qualified), `type`, `default` (a constant value),
  `serializable`, `abi_compatible`, `attributes`, and optional `formerly`.
- `structs`: `name`, `word_count`, `fields` with `name`, `type`, and zero-based
  `word`, plus `attributes` and optional `formerly`.
- `enums`: `name`, `members` with `name`, `ordinal`, `attributes`, optional
  `formerly`, plus enum attributes.
- `classes`: `name`, `exported`, nullable `base`, `attributes`, optional
  `formerly`, `fields`, and `methods`. A field has `name`, `type`, constant
  `default`, `serializable`, `abi_compatible`, `attributes`, and optional
  `formerly`. A method has `name`, `signature` (`params` and `returns`),
  `attributes`, optional `formerly`, and an `override` flag. `init` is listed
  like any method, with return type `None`. Inherited members are not repeated;
  tools follow `base`.
- Parameter records have `name`, `type`, optional `default`, and `attributes`.
  A `signature` is `{"params": [...], "returns": <type>}`.
- `externs` lists declared extern functions and handle types; `imports` lists
  the runtime imports a host must bind for an instance; `exports` lists
  root-module functions callable by the host. Import and export records name
  the qualified function and its signature, so no signature lookup is needed.
- `functions` lists all module functions with `name`, `exported`, `signature`,
  `attributes`, optional `formerly`, and `may_suspend`.

Type descriptors are tagged objects. Primitives are `{"kind":"int"}` and
similarly `float`, `bool`, `string`, and `none`. The remaining forms are:

```json
{"kind": "optional", "of": {"kind": "int"}}
{"kind": "array", "of": {"kind": "string"}}
{"kind": "map", "key": {"kind": "string"}, "value": {"kind": "array", "of": {"kind": "int"}}}
{"kind": "tuple", "items": [{"kind": "int"}, {"kind": "bool"}]}
{"kind": "result", "ok": {"kind": "int"}, "error": {"kind": "string"}}
{"kind": "function", "params": [{"kind": "int"}], "returns": {"kind": "bool"}}
{"kind": "class", "name": "main.Counter"}
{"kind": "struct", "name": "main.Vec3"}
{"kind": "enum", "name": "main.Mode"}
{"kind": "handle", "name": "main.Resource"}
```

Constant values are tagged too. Integers are decimal strings so every 64-bit
value is exact in JSON; floats are finite JSON numbers accompanied by their
16-digit hexadecimal IEEE-754 bit pattern so `-0.0` is preserved:

```json
{"kind": "int", "value": "-42"}
{"kind": "float", "value": 1.5, "bits": "3ff8000000000000"}
{"kind": "bool", "value": true}
{"kind": "string", "value": "text"}
{"kind": "none"}
{"kind": "enum", "type": "main.Mode", "member": "Idle"}
{"kind": "struct", "type": "main.Vec3", "fields": [
  {"name": "x", "value": {"kind": "float", "value": 0.0, "bits": "0000000000000000"}}
]}
{"kind": "array", "items": []}
{"kind": "tuple", "items": []}
{"kind": "map", "entries": [{"key": {"kind": "int", "value": "1"},
                              "value": {"kind": "string", "value": "one"}}]}
```

Attribute values are `{"type": "main.range", "args": {"min": <const>, "max":
<const>}}`. `args` is keyed by the attribute parameter names in declaration
order. `formerly` is emitted on any declaration carrying `@formerly`, as an
array in source order, and appears in addition to the attribute record.

Ordering is deterministic: source modules in dependency order, declarations in
source order, and map constants sorted by their canonical encoded key. Output
is UTF-8 with two-space indentation and a final newline. Diagnostics go to
stderr; stdout contains only JSON on success.

Alternatives rejected: storing only a JSON blob in the module would make the
runtime parse a text format for type and layout data and would couple the file
format to the public schema. The module keeps typed tables; JSON is generated
only at the boundary. Free-form untyped attributes were also rejected because
argument types, constant evaluation, and schema validation would be impossible
to check before a tool consumed the value.

## 9. Sandboxing, limits, and errors

### 9.1 No ambient authority

The VM has no syscall or foreign-function facility other than declared,
host-bound externs. It does not read files, open sockets, consult clocks or
environment variables, start processes, or generate random numbers for language
code. Built-ins are pure computations over values in the instance. Module
loading reads bytes from the host-supplied range, never from a path. Error
messages and metadata cannot cause a host to open a file. The CLI and reference
host are hosts: they may read source and module files and may offer explicit
imports, but nothing in the core runtime does so on a module's behalf.

Host callbacks are trusted code. The sandbox limits what a module can ask the
host to do and bounds the module's own consumption; it cannot bound what a host
callback does after it is called.

### 9.2 Limits

Limits are set per instance, with an optional fuel override per task run or
resume. A module cannot read or change them.

- **Fuel:** one unit per bytecode instruction, charged before execution, plus
  explicit charges for loops inside built-ins (hash probes, growth copies,
  string scans, bounds-sized bulk work). A host call costs one unit and then
  runs host code not measured by LucidScript fuel. Exhaustion returns
  `LUCID_ERR_LIMIT_FUEL`, aborts and poisons the task and instance, and reports
  the current source location. There is no partial instruction execution left
  resumable.
- **Memory:** checked before every allocation against the instance's limit as
  described in Section 7. Exhaustion returns `LUCID_ERR_LIMIT_MEMORY` with
  location and trace. The failed allocation commits nothing.
- **Stack depth:** VM call frames have a configurable maximum. Exceeding it
  returns `LUCID_ERR_LIMIT_STACK`. Operand-stack growth is bounded by verified
  maximums and accounted as memory, so it cannot overflow the host stack or
  allocate past the heap limit. Deep language recursion never becomes native
  recursion.
- Defaults apply when no explicit limit is set; a limit of zero for fuel or
  stack means zero allowed, not unlimited. Unlimited execution is possible only
  when the host explicitly selects an unlimited value for its own instance,
  and memory always has a finite configured cap.

Built-ins that iterate check fuel or debit an amount derived from input sizes
before doing the work, so a single `array + array`-style operation cannot run
unbounded work for one unit. No language operation loops without eventually
charging fuel or trapping.

### 9.3 Validation of host inputs

All object-like handles are runtime tokens validated as described in Section
5.1. The runtime also validates: null pointers for required outputs, value
kinds and type compatibility, UTF-8 in strings, string and buffer lengths
against configured maxima and the remaining instance budget, structure field
counts and word counts, enum ordinals, alignment of typed buffers, source
locations in debug requests, and all indexes and ranges supplied in requests.
Outputs and lengths are written only after all checks pass.

There is one limitation that no portable in-process C API can remove. The
runtime pointer, the bytes of a module passed to load, and input string or
argument arrays are raw C pointers; a non-null but unreadable address cannot be
reliably detected in portable C before it is read. LucidScript's contract is that those
buffers are readable for their stated length, as with any C API. It checks null,
sizes, and semantics, copies inputs immediately, and can use a platform guarded
copy where the platform provides a safe one, but it does not claim to turn an
arbitrary forged address into an error. Host callback function pointers and
context pointers are likewise host-owned contracts. This is called out as a
decision to review because "validate bad pointers" cannot be made absolute for
raw pointer arguments.

### 9.4 Faults, traces, and isolation

Every language-level fault is raised by an explicit VM check that builds an
error value. Traps unwind VM frames to the nearest host boundary, collecting a
trace as they go; the host's native stack is not unwound. The error contains the
stable status code, message, source file, line, and column of the fault and
each trace frame's function, file, and line. Host callback errors retain the
callback's message and are located at the extern call.

Malformed modules, bad bytecode, invalid metadata, and invalid debug requests
are rejected before or during API validation. They must not reach unchecked
accesses. Arithmetic is defined to avoid C++ undefined behaviour (checked
signed operations, defined shifts, explicit float handling). The reference host
and test harness treat any host-process crash or timeout as a failing test.

Alternatives rejected: wall-clock timeouts and OS resource limits are not
substitutes for fuel, because results would depend on machine load and a host
timeout cannot identify "budget exhausted" at a source location. Process
isolation would contain crashes but violates the in-process embedding model and
cannot offer cheap calls or shared host handles. Instrumenting native code or
relying on guard pages and signal handlers gives weaker portability and makes
recovery after a fault much less predictable.

## 10. Hot reload, snapshots, and unload

### 10.1 Model

The runtime does not patch code in place. Reload is an explicit host operation:

1. Load the new module bytes, obtaining a second module handle. Validation
   happens here; failure leaves the old instance untouched.
2. Take a snapshot of the old instance's serializable state fields.
3. Destroy the old instance and release the old module when no longer needed.
4. Create a new instance from the new module and bind its host imports.
5. Restore the snapshot into the new instance and inspect the restore report.

Multiple versions can be loaded indefinitely, and different instances can use
different versions in the same runtime. No process or runtime restart is
required.

### 10.2 What is snapshotted

The snapshot root is the instance's `state` fields, using the metadata names.
A field is serializable when its type is built from `Int`, `Float`, `Bool`,
`String`, `None`, enums, structs, optionals, arrays, maps, and tuples whose
elements are serializable. Class references, closures, tasks, and handles are
not serializable. Non-serializable fields are listed in the snapshot report
with a reason and are skipped, not approximated.

The snapshot is an opaque, versioned value object owned by the runtime. It can
be inspected by field name and type using the new module's metadata, encoded to
a portable tagged byte buffer, and decoded later in another runtime instance.
Decoding validates the format and all lengths and types before use. The encoded
form never contains host pointers, object addresses, or module bytecode.

Taking a snapshot is read-only and is permitted on a poisoned instance. In
that case the snapshot carries a `possibly inconsistent` flag in memory, in its
encoded form, and after decoding. The flag survives encode/decode and is
visible to the host before restore. A snapshot from a healthy instance never
carries it. A host that does not want to reason about a partial mutation can
simply reject flagged snapshots.

### 10.3 Matching and restore

For each serializable field in the new instance:

1. Look for the same qualified field name in the snapshot.
2. If absent, try each old name listed by that new field's `@formerly`
   attributes in order. The exact name always wins. More than one matching
   snapshot field through rename tracking is reported as ambiguous and not
   restored.
3. Type-check the snapshot value against the new field's type after resolving
   `formerly` names on structs, enums, and enum members. Primitive and generic
   shapes must match exactly. A struct must have the same field names and
   compatible field types; an enum must resolve every referenced member name;
   an array or map must have compatible element types. There is no numeric
   widening or narrowing during restore.
4. Copy the value into the new instance through the same allocation checks as
   normal execution.

Fields are classified in the report as restored, missing in snapshot (left at
the new default), missing in new module (reported, old value discarded), type
incompatible, ambiguous, or non-serializable. Restoring a valid snapshot is
not blocked by unmatched or non-serializable fields; those are reported.
Malformed snapshots and allocation failures are errors. Validation of all
matched fields happens before any field is written; writes themselves cannot
type-fail, so a normal restore either applies all matched fields or reports
only deterministic per-field skips. Restoring a snapshot flagged possibly
inconsistent requires an explicit host option; without it the restore is
refused before any field is written. A memory-limit failure during restore
poisons the instance like any other allocation trap.

Class instances are not part of an instance snapshot in v1. A host that keeps
long-lived language objects across a reload can only recreate them through
exported functions after restoring the serializable state. Object-graph
snapshots would need stable object identities, cycle encoding, and rules for
closures and handles, and are deferred.

### 10.4 Unload and leak verification

Ownership is explicit. Destroying an instance releases its tasks, heap, VM
stacks, breakpoint state, and references to its module. Releasing a module
removes it once no instance pins it. Destroying a runtime releases everything
still owned by that runtime. Host-visible tokens become invalid when their
objects are released and are rejected by generation checks.

The runtime exposes per-runtime live-object and live-byte counters for tests and
diagnostics. Leak tests combine those counters with platform sanitizers where
available. They cover repeated load/create/call/snapshot/destroy cycles, trapped
instances, suspended-then-destroyed tasks, module-version churn, and failed
loads, checking that counters return to their baseline and that no allocation
escapes instance or module destruction.

Alternatives rejected: patching a module in place would leave old function
pointers, object layouts, and vtables in suspended tasks and live objects while
code changes underneath them. It requires compatibility rules at the machine
representation level and makes rollback unsafe. Versioned modules with explicit
snapshot/restore keep every intermediate state valid. Raw memory dumps of the
heap were rejected because they contain addresses, closures, and host handles
that cannot be validated in a new module.

## 11. Tooling

### 11.1 Command-line program

The compiler and tools are one executable built without LLVM:

- `lucid check PATH...` parses and type-checks source and imported modules.
  Nothing is executed and no output artifact is required.
- `lucid build PATH -o OUT.lux [--manifest OUT.json] [--source-root DIR]
  [--strip-locals]` compiles, verifies, and writes a module. Line tables are
  always retained. Stripping local-variable debug tables does not remove source
  locations from runtime errors.
- `lucid emit-manifest PATH [-o OUT.json]` accepts source or `.lux`, validates
  without executing, and emits manifest JSON.
- `lucid run PATH [-- ...]` is the convenience path for running an example: it
  compiles if needed and invokes the reference host on the resulting module.
  It grants no imports that the module did not declare and the reference host
  did not offer.
- `lucid lsp` runs the language server over stdio.

Exit codes distinguish success, compile errors, and usage errors. Human
diagnostics go to stderr; machine-readable JSON diagnostics are available for
tool integration.

### 11.2 Incremental compilation

All caching is content-addressed and correctness-first. A cache key includes
the compiler/tool version, cache-format version, and all semantic inputs for a
step: source file bytes, resolved import identities, imported public interfaces
and attribute metadata, and relevant flags. Timestamps are never inputs.

Parsing, type checking, and lowering results for unchanged source modules can
be reused; the final bundled module has its own key over the whole input graph.
Any hit is checked structurally on load; a corrupt cache entry is discarded and
recomputed. The cache is never required for correctness and can be disabled or
pointed at a writable directory. Cache writes are atomic so an interrupted build
does not leave a partial entry. Tests verify reuse and invalidation by counters,
not wall-clock timing. The LSP uses the same modules in memory with overlays
for unsaved edits.

### 11.3 Diagnostics

Diagnostics are a first-class data type, not formatted strings produced deep in
the compiler. Each has a stable code, severity, primary span, zero or more
secondary labeled spans, a short message, an explanation, and optional
suggestions expressed as source edits. Every syntax and semantic diagnostic
carries precise byte spans that the renderer converts to line and column. The
parser recovers at declaration, statement, and block boundaries to report
multiple independent errors without cascades.

Human rendering shows the source line, underlines the relevant range, and puts
notes and fixes below it. Suggestions are produced for common cases: a missing
colon, a misspelled name with a close match, `Int` mixed with `Float`, an
unchecked optional, a condition that is not `Bool`, a missing return, an
override signature mismatch, an invalid `wait` placement, a missing or
non-constant field default, a missing `@formerly` when a public state field was
renamed compared with a known previous manifest (only when the tool is given
one), and an unbound or wrongly typed host import at build time where a
declaration makes that knowable.

Diagnostics support golden tests in both human and JSON form. A diagnostic
without a valid span pointing into the reported source is itself a test failure
for compiler-produced errors.

### 11.4 Language server

`lucid lsp` speaks LSP over stdio. It analyzes source and never loads bytecode
or runs a module. It uses incremental, versioned text synchronization and
caches analysis of dependencies. Open buffers take precedence over disk
copies, including when a watched source file changes.

Capabilities:

- **Diagnostics** pushed on open/change, using the same diagnostics as `check`.
- **Hover** showing the inferred or declared type, signature, qualified name,
  and applicable attributes for expressions, declarations, and parameters.
- **Go to definition** for locals, parameters, fields, methods, types, imports,
  enum members, and attribute names, including across bundled source modules.
- **Completion** for names visible at the cursor, members after `.`, keyword
  contexts, and type positions, with detail strings and replacement ranges.
  Completion can also add imports for exported names in sibling source files.
- **Semantic highlighting** using LSP token types for declarations, references,
  types, functions, methods, parameters, properties, enum members, decorators,
  strings, numbers, and keywords. Offsets are converted correctly between
  UTF-8 byte spans and LSP UTF-16 positions.

- **Navigation** includes document and workspace symbols, references, and
  same-document highlights. Workspace symbol discovery includes unopened
  source files within bounded scans of the workspace roots.
- **Editing assistance** includes rename preparation, collision-checked rename,
  quick fixes from compiler diagnostics, signature help, and inlay hints.

Formatting is not implemented. Protocol tests send JSON-RPC messages over
pipes and verify responses against fixtures.

### 11.5 Debug information and debugging API

Modules contain file tables, a line/column mapping for every instruction, and
(unless stripped) local names, types, and live ranges for each function. Class
layouts and field names are already in metadata.

A debug session is host-controlled and adds no ambient access:

- breakpoints are set by source path and line (or by function and instruction
  for hosts that need exact placement) before or during execution; a line
  breakpoint binds to the first instruction generated for that line;
- a task run returns a paused outcome at a breakpoint or completed step, and
  the task remains resumable with fuel;
- step into, step over, and step out use instruction-level state plus temporary
  breakpoints on return/next-line positions; there is no inlining in debug
  builds, so stepping has ordinary source semantics;
- frames can be enumerated from innermost to outermost with function name,
  source location, and locals; locals are read by name from the paused frame,
  with their static types and values; `self` and object references can be
  inspected field by field through debug-only views valid while paused.

Debug values distinguish scalars, strings, structs, handles, object references,
arrays, and maps. Debug-only object references are borrowed, non-owning views;
they cannot be passed back into language calls. Breaking and stepping never
bypass fuel, memory, or stack limits: if the budget runs out while debugging,
the task traps normally. Instances without full debug info still run and report
traps with line information but return `LUCID_ERR_DEBUG_UNAVAILABLE` for local
inspection.

Alternatives rejected for tooling: timestamp-based incremental builds are not
reliable across checkouts, branch switches, or copied files; content keys with
structural revalidation are used instead. The language server analyzes source
only and never loads a module into an execution engine, so editing cannot run
untrusted code. Compiler integration with one editor is avoided: the protocol
server and formatter, if added later, are ordinary CLI processes over stdio with
no editor-specific code in the core.

## 12. Reference host and build

### 12.1 Reference host

A separate small executable, the reference host, links only the public C API.
It contains no compiler, language-specific knowledge, or application logic. It
is the test bed for every milestone and supports generic operations driven by
the module's metadata:

- load a module, list imports/exports/types and metadata;
- bind the small set of generic host functions it implements (for example,
  writing text or numeric values to its stdout) only when the module declares
  them;
- create an instance with limits, call an export with typed arguments, resume a
  suspended task, and print the result;
- get and set state fields, take and restore snapshots, and run a reload cycle
  between two module files using only the public API;
- set breakpoints, step, and print frames, locals, and fields.

Its command-line interface is intentionally generic. It does not embed policy
such as which functions a module should have; `lucid run` uses it for examples and
tests. Because it is a client of the same header as any host, it catches API
gaps and accidental use of internal interfaces.

### 12.2 Build and dependencies

- The project keeps CMake and C++20 for the compiler, VM, tools, and reference
  host. The core runtime is a library with a C API and no compiler dependency.
- The `lucid` command-line tool and `lucid_core` compiler library are separate from
  the runtime library so a host can ship only the engine and header.
- LLVM is removed from the required build. Nothing in the new architecture uses
  it. This also removes the automatic LLVM download and lets a clean checkout
  build with only a C++20 toolchain.
- No third-party runtime dependency is introduced. The small amount of JSON
  needed by the manifest CLI, LSP, and test tools is handled by an internal
  reader/writer with fuzz tests, not a network-fetched library.
- The C header is also compiled as C11 in tests. The module file is
  endian-independent, and platform differences are confined to build flags and
  optional guarded-copy helpers.

### 12.3 Test strategy

All suites run through CTest from a clean build; no test needs network access.
Tests are grouped by the guarantees they protect.

- **Conformance:** source fixtures with expected values, traps, or compile
  diagnostics cover every type, operator, control-flow construct, class and
  inheritance rule, struct layout and copying, enum, optional narrowing,
  collection, closure capture, import, generic collection, suspension, and
  error-handling rule. Negative fixtures assert that the checker rejects the
  program at the intended span, not merely that it fails somewhere.
- **Golden tests:** module metadata and manifest JSON, human and JSON
  diagnostics, suggested fixes, and debug traces are compared with reviewed
  golden files. Every manifest fixture is also validated against the published
  JSON schema. Updating goldens is an explicit operation, so output drift is
  visible in review.
- **Fuzzing and malformed input:** the lexer and parser take arbitrary bytes and
  must terminate with a diagnostic or a tree, never a crash or hang. A separate
  module fuzzer mutates valid modules and feeds header, section, type, bytecode,
  metadata, and debug tables to the verifier and loader; every result must be a
  clean load or `LUCID_ERR_BAD_MODULE`. Deterministic mutation smoke tests run in
  ordinary CTest, and a coverage-guided harness is provided for toolchains that
  support one.
- **Sandbox and limits:** tests attempt infinite loops, nested and mutual
  recursion beyond the frame limit, large string/array/map allocations,
  allocation growth immediately below and above the memory cap, oversized
  operands, deep expression stacks, huge collection operations with tiny fuel,
  invalid handles and tokens, stale tokens after destroy, invalid UTF-8, wrong
  value kinds, bad structure layouts, invalid indices, and truncated modules.
  Each test asserts the documented status and that the host process remains
  responsive; the harness kills and fails any hung case.
- **Lifecycle and reload:** round trips cover exact names, `@formerly` chains,
  enum/struct member renames, missing and extra fields, type incompatibilities,
  ambiguous matching, non-serializable fields, encoded snapshots crossing
  runtime boundaries, poisoned instances, and repeated module-version churn.
  Allocation counters and sanitizers verify that destruction returns to
  baseline.
- **Embedding and threading:** C11 compile tests, host import argument/result
  marshalling for every ABI type, callback errors, reentrancy rejection,
  concurrent use of one instance returning `LUCID_ERR_BUSY`, and separate
  instances running concurrently on separate threads under a stress workload.
- **Tooling and debugger:** `check`, `build`, `run`, and `emit-manifest` are
  driven as processes; cache tests assert hits and invalidations by counters;
  LSP sessions exercise every capability and position conversion; debugger
  sessions set breakpoints, step into/over/out, inspect locals and fields, pause
  and resume around `wait`, and hit fuel or memory limits while stepping.

## 13. Syntax additions and compatibility

The canonical syntax is C-like declarations with Lua-style `end` blocks:

- declarations: `Type name = expression` (module state or typed local),
  `const Type NAME = expression`, `Type name(Type param, ...)` functions
  (body terminated by `end`), `class`, `struct`, `enum`, `attribute`;
- `export`, `extern Type name(...)`, `extern handle`;
- type expressions: `Int`, `Float`, `Bool`, `String`, `Void`/`None`, `T?`,
  `Array<T>` or `T[]`, `Map<K, V>`, `Result<T, E>`, `Handle<T>`, tuples,
  function types;
- blocks and control flow: `if ... then` / `elif ... then` / `else` / `end`,
  `while ... do` / `end`, `for x[, y] in ... do` / `end`, `break`,
  `continue`, `return`, `pass`, `assert`;
- expressions: calls, field access, indexing, array/map/tuple literals,
  lambdas, `is None` / `is not None`, `!`, `??`, `?`, `#` length,
  `and`/`or`/`not`, compound assignment;
- standard methods and utilities are class/type methods where practical, for
  example `array.len()`, `string.len()`, and `map.len()`, alongside `#value`;
- `@attribute` lines and inline parameter attributes;
- `wait` and `import` / `from ... import ...`.

Canonical examples:

```
Int counter = 0
String label = "ready"
Float ratio = 1.5
Bool flag = True
Int[] numbers = [1, 2, 3, 4, 5, 6, 7, 8]

Int bump()
    counter = counter + 1
    return counter
end

export Int Add(Int a, Int b)
    return a + b
end

export String Greet(String name)
    return "hello " + name
end

Void loop()
    while True do
        print("loop")
    end
    for x in numbers do
        print(x * x)
    end
    for i in range(#numbers) do
        print(i)
    end
    for i, n in enumerate(numbers) do
        print(i, n)
    end
end
```

Indentation does not matter; blocks are closed by `end`. The legacy
`def`/colon/indentation and `state name: Type = value` forms remain accepted
during the transition so existing sources and tests keep working, but new code
should use the canonical syntax. Naming conventions produce compiler warnings
(not errors): `PascalCase` for types/classes and exported functions, `camelCase`
for private and local functions, and `SCREAMING_SNAKE_CASE` for constants.

Truthiness and implicit numeric conversions are not available. Conditions must
be `Bool`; mixed `Int`/`Float` arithmetic requires an explicit conversion or
float literals. Comments may be written with `#` when followed by whitespace or
at the start of a line, or with `--`; `#value` with no space is the length
operator. There is no automatic migration tool in v1 because there are no
external declaration-level programs to migrate.

## 14. Effort and risk

Estimates are for one experienced compiler/runtime engineer and are planning
ranges, not commitments. "Risk" is risk to correctness or scope, not just
schedule.

| Area | Effort | Main risk and mitigation |
| --- | --- | --- |
| Module format, verifier, loader, VM core, bytecode lowering | 5-8 weeks | High: malformed input or verifier gaps break the sandbox. Small instruction set, shared verifier, loader and parser fuzzing, explicit checks. |
| C API, token/handle tables, value ABI, reference host | 2-4 weeks | Medium-high: lifetime and ownership mistakes. One header, C11 compile tests, generation-checked tokens, lifecycle and thread tests. |
| Type system and front end for Section 6 | 7-11 weeks | High: many interacting features, inference, narrowing, closures. Layered milestones, negative conformance tests, no user generics or pattern matching. |
| Runtime features: objects, closures, built-ins, tasks, snapshot values | 5-8 weeks | High: GC roots and suspension. One frame/root representation, type maps, stress tests. |
| Attributes, metadata, manifest and schema | 2-3 weeks | Low-medium: schema drift. Generate manifest from the same tables, schema validation and golden tests. |
| Limits, sandbox, faults, diagnostics and traces | 3-5 weeks | High: adversarial inputs and accounting gaps. Charge all loops, test every limit and every trap, fuzz modules and parser. |
| Snapshot, restore, hot reload, unload, leak checks | 2-4 weeks | Medium: type compatibility and ownership. Deterministic reporting, byte round-trip tests, live counters and sanitizers. |
| Incremental compilation and diagnostic polish | 2-3 weeks | Medium: stale cache bugs. Content keys only, structural revalidation, reuse/invalidation tests. |
| LSP | 3-5 weeks | Medium: protocol details and incremental text positions. Reuse analysis, golden JSON-RPC sessions, UTF-16 conversion tests. |
| Debug info and debugging API | 3-5 weeks | Medium-high: stepping with suspensions, closures, and limits. No inlining, explicit pause state, tests for each step mode and limit interaction. |
| Memory management within the runtime | included above; about 3-5 weeks of it | High: missed roots or limit leaks. Precise maps, stress mode, no moving objects, leak tests. |

Total planning range: roughly 30-48 engineer-weeks for a solid v1, with the
language and verifier/VM work dominating. The order below is designed so that
each slice is demonstrable and testable instead of leaving integration to the
end.

## 15. Milestones and acceptance gates

Each milestone builds, passes the whole existing suite plus its new tests, and
leaves the reference host usable for everything implemented so far.

1. **Module format, C API, reference host.** First deliver the complete public
   header `include/lucid/lucid.h` for review; do not build implementation on it
   until it is accepted. Then remove LLVM from the build path. Implement the
   lexer/parser/type-checking/lowering slice for typed functions, primitives,
   locals, control flow, calls, and state defaults; the verifier, loader, VM,
   value ABI, host imports, exports, token handles, and error delivery. The
   reference host loads, lists, calls, and reports results. Gate: reviewed
   header, C and C++ API smoke tests, separate instances, host imports, clean
   rejection of malformed modules, **module-loader fuzzing** of header, section,
   type, bytecode, metadata, and debug tables, and a clean build without LLVM.
   The loader fuzzer is in place before the loader is considered complete.
2. **Language features, in separately committed and tested sub-milestones.**
   Each sub-milestone is its own commit, builds, passes the whole suite plus its
   new conformance tests, and leaves the reference host working.
   - **2a. Value types and explicit failure.** Structs and value layout, enums,
     tuples, optionals and narrowing, `Result<T, E>` and `?`/`!`. Gate: value
     copy semantics, layout/ABI tests, optional and result conformance, trap
     cases.
   - **2b. Collections.** `Array<T>`, `Map<K, V>`, indexing, iteration, built-in
     operations, and fuel/memory behaviour of bulk operations. Gate: collection
     conformance, bounds and missing-key traps, map key rules, growth under
     limits.
   - **2c. Classes and single inheritance.** Fields, methods, constructors,
     overriding, `super`, dynamic dispatch, and GC cycles through objects.
     Gate: class/inheritance conformance, initialization rules, vtable dispatch,
     cycle collection.
   - **2d. Closures and function values.** Lambdas, named function values,
     capture cells, per-iteration loop bindings, and the function type. Gate:
     capture and escaping-closure tests, loop-binding regression, GC stress.
   - **2e. Modules, imports, and host handles.** Static bundling and imports,
     extern handle types, `Handle<T>`, handle equality, and host handle ABI
     round trips. Gate: import/export and bundling tests, handle type identity
     across module versions, no-forging tests, ABI round trips.
   - **2f. Cooperative suspension (last).** `wait`, heap-resident frames, task
     resume, interleaved tasks, and snapshots of suspended instances. Gate:
     suspend/resume conformance, multiple interleaved tasks, fuel per resume,
     destruction of suspended tasks, and the full ABI matrix re-run.
3. **Attributes, metadata, manifest.** Attribute declarations and values,
   constant defaults, `@formerly`, metadata section, schema and docs,
   `emit-manifest`, and golden JSON tests. Gate: manifest validates against the
   schema for all fixtures; metadata is identical whether read from module or
   emitted; no module code runs during manifest generation.
4. **Limits, sandboxing, error reporting.** Fuel, memory and stack enforcement,
   trapping and poisoning, source-located traces, host input validation, and
   the adversarial suite. Module-loader fuzzing continues to run here alongside
   parser fuzzing. Gate: infinite loops, deep recursion, every allocation
   growth path above the memory cap, malformed bytecode and metadata, invalid
   strings/handles/requests, and both fuzzers all fail cleanly or return the
   documented error; no test crashes or hangs the host.
5. **Snapshot, restore, reload, unload.** Snapshot inspection and byte encoding,
   read-only snapshots from poisoned instances with the possibly-inconsistent
   flag, matching by name and `@formerly`, type-compatibility checks, restore
   report and explicit inconsistent-restore opt-in,
   instance/module/module-version lifecycle, and leak counters. Gate: round
   trips across renames, incompatible changes, missing fields, non-serializable
   fields, snapshots moved between runtimes, poisoned snapshots and the restore
   opt-in, and repeated load/unload cycles with live counters back at baseline.
6. **Incremental compilation, LSP, debugging API.** Content-keyed cache,
   diagnostic data model with human/JSON renderers and fixes, language server
   capabilities, line/local debug tables, breakpoints, stepping, frame/locals/
   fields inspection, and host examples. Gate: cache reuse and invalidation,
   diagnostic goldens, LSP protocol sessions, debugger sessions including a
   paused task near `wait`, and all earlier tests still passing.

Completion for the whole project also includes: clean-checkout build and test
instructions in the readme, reference host runs the example programs,
`emit-manifest` output validates against the published schema, and the
sandbox/limit suite completes without crashing or hanging.

## 16. Review decisions

The following decisions were reviewed and approved, with the listed adjustments.

1. **Bytecode VM over WebAssembly.** Approved because fuel, suspension, typed
   debugging, memory limits, and the C API are first-class here. If Wasm support
   is later required, it is a separate target with its own engine dependency and
   state-machine compiler, not the core design.
2. **Raw-pointer boundary.** Object handles are fully validated tokens, but the
   runtime pointer and host-supplied buffers cannot be checked for arbitrary
   unreadable addresses in portable C. LucidScript validates every semantic
   field and documents readable-buffer ownership as part of the C ABI.
3. **Snapshot scope.** Instance snapshots cover serializable `state` fields,
   not live class-object graphs, closures, or handles. Object snapshots remain
   a larger follow-up.
4. **Poisoning with a read-only exception.** Any trap, including fuel or memory
   exhaustion, poisons the instance for execution and state mutation. A
   read-only snapshot may still be taken from it and is flagged possibly
   inconsistent; restoring such a snapshot requires explicit host opt-in.
5. **Minimal type features.** No interfaces, user-defined generics, enum
   payloads, pattern matching, exception handling, formatting, or object-graph
   snapshots in v1. These are additive later.
6. **Module and state model.** Modules are statically bundled, have no
   executable top-level body, and keep mutable per-instance data in explicit
   `state` fields. This makes instantiation deterministic and snapshots
   meaningful without a lifecycle script.
7. **Names and file extensions.** The project, compiler, and CLI are named
   LucidScript / `lucid`. Source files are `.luc`; compiled modules are `.lux`.
   These do not collide with Python or Cython extensions.
8. **Milestone 2 and API review.** Milestone 2 is split into the 2a-2f commits
   above, with `wait` last. The complete C API header is delivered for review
   before any implementation is built against it.
