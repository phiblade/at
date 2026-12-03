# the at (@) programming language

*writing C doesn't have to be painful*

At is a small systems language for people who like the readability of Python and want to write native programs. You keep data in structures and write ordinary functions to work on it. At checks the types at compile time and translates your code directly to C11. You can open the generated C, call a C library, and let your C compiler optimize the result.

**Compiler development build ([main](https://github.com/phiblade/at/commits/main/))** · [Build your first program](#installing-at) · [Try a movement rule for a tile game](#python-like-expressions-native-arithmetic)

## Why?

Programmers make mistakes. We’ve spent decades designing languages around that fact, and I think we’ve gotten stuck arguing about which decisions a programmer can be trusted to make. Garbage collection is a good example. Forgetting to free a buffer is an easy mistake. I still want to decide how long that buffer lives.

These days I can ask an agent to write a file reader and tests for its edge cases. Then I sit down with the diff. If a read fails halfway through, can I follow that path and see who frees the buffer? Would I make the same call? I created At because I want C’s control over the machine, and I want those decisions to be easy to spot and question when I read the code.

[At and Python](#at-and-python) · [At and C](#at-and-c) · [Feature inventory](#at-feature-inventory) · [at, at a glance](#at-at-a-glance) · [More examples](#more-at) · [Compiler](#compiler) · [Language manual](manual.md) · [Editor setup](editors/vscode/README.md)

## installing at

On macOS or Linux, install Git, a C11 compiler, Python 3, Meson, and Ninja. Build the compiler and put it on your path.

```sh
git clone https://github.com/phiblade/at.git
meson setup at/build at
meson compile -C at/build
export PATH="$PWD/at/build:$PATH"
```

Create a directory with a `main.at` entry point, compile it, and run it.

```sh
mkdir hello && cd hello
printf 'import stdio\nstdio.puts("Hello from At!")\n0\n' > main.at
at
./main
```

For a project with dependencies, `ap init hello` scaffolds an `ap.yml` and `src/main.at`. Inside the project, `ap build` writes `bin/main`. [Package workflow](manual.md#build-a-local-package)

## At and Python

If you know Python, `x if ready else y` reads exactly as you’d expect in At. The differences show up when you choose how to store a value, pass it to another function, or keep it alive.

| When you want to… | Python 3 | At |
| --- | --- | --- |
| Run a program | A Python interpreter loads the code. Type annotations support optional static checking. | The compiler checks types, emits C11, and invokes the system C compiler to build a native executable. |
| Model game state | Classes, dataclasses, lists, tuples, dictionaries, and sets are available out of the box. | Structures hold fields inline. Free functions operate on them. Fixed arrays store repeated values contiguously. Growing a buffer is explicit. |
| Work with numbers and text | Integers grow as needed. Strings contain Unicode code points, and `bytes` stores binary data. | Choose an integer width or a native type. String literals supply NUL-terminated UTF-8 bytes. A `Rune` holds one Unicode scalar. |
| Call a function in several ways | Keyword and default arguments cover many call shapes. `typing.overload` describes signatures for type checkers. One implementation handles the calls. | Calls are positional. One name can have several implementations, selected at compile time by argument count. Pass a structure when you want field names at the call site. |
| Choose among cases | A `match` statement can unpack sequences, mappings, and class instances. A subject may match no case. | A `match` expression produces a value. Its arms must cover the subject, so adding a range member can reveal a missing case at compile time. |
| Handle failure and cleanup | `try`, `except`, `finally`, and `with` can cover a block of operations. Python manages object lifetimes. | Mark a fallible call where it happens. Recover or propagate there, and use `*:` for cleanup. The caller can see where a buffer or file gets released. |
| Index an array | A list accepts negative indices and raises `IndexError` outside its bounds. | Fixed arrays start at zero. The compiler rejects known invalid indices. Runtime indexing is unchecked. |
| Pass or suspend work | Closures can capture locals. Generators and coroutines can suspend and resume. | Named functions and noncapturing lambdas fit typed function pointers, including C callbacks. State that must survive a callback can live in a structure. |

## At and C

An At structure and a C `struct` both let you put two coordinates inline and pass their address to a function. What changes is how you spell the permissions on that address, what the compiler checks, and how you bring the function into scope.

| When you want to… | C11 | At |
| --- | --- | --- |
| Share or modify storage | Pointers, arrays, and `malloc`/`realloc`/`free` give direct control. `const` marks read-only access. | Arrays store elements inline, and pointers can refer directly to them. Bindings start read-only. Each `~` grants a write to a particular value or pointer level. `alloc(T, n)` counts elements. |
| Represent alternatives | An `enum` gives names to integers. A tagged union pairs a `union` with a separately maintained discriminator. | A range pairs named ordinals with optional values. A variant carries its active type, which `is` and exhaustive `match` can inspect. |
| Share a function name | Functions have distinct names. A macro can use `_Generic` to dispatch by type. | Declare multiple functions with one name. Today the argument count selects the overload, including when a structure supplies the arguments. |
| Report a failure | APIs choose a convention, such as a null pointer, a status code, or a sentinel plus `errno`. | C bindings preserve those conventions. An At wrapper can translate one into a typed exception and let the compiler check its callers. |
| Reuse code at compile time | Headers, macros, conditional compilation, and `_Generic` can share declarations, select builds, or generate expressions. | Modules share declarations. `Type` and `Structure` specialize functions, and `fieldsof` expands a loop for each field. At source has no preprocessor. |
| Organize a build | Source files compile separately. Headers supply shared declarations, and the linker combines the objects. | `main.at` is the entry point. The compiler follows imports and emits one C11 translation unit for the At sources. It can link that with separately compiled C objects. |
| Use a native library or hardware interface | Include its headers directly. C also provides raw unions, bit-fields, variadic functions, `volatile`, and atomic operations. | Import an At binding. It can expose C functions, values, opaque handles, and selected record fields. A C shim can own interfaces that need those lower-level C features. |

## At feature inventory

- **Source and bindings.** Indentation defines blocks. Short bodies can share a line, and comma-separated parameter and argument lists can wrap across lines. `#` starts a comment. `:=` introduces a scoped name with an inferred or explicit type. `~` marks writable storage on locals, parameters, fields, and individual pointer levels.
- **Scalars and operators.** At has signed and unsigned 8-, 16-, 32-, and 64-bit integers, `F32` and `F64`, native and C ABI numeric types, `Bool`, `Rune`, and `Void`. It supports numeric casts, arithmetic, comparisons, bit masks, shifts, compound assignments, logical `not`, and short-circuit `and` and `or`. Integer literals accept decimal, hex, binary, and octal spellings. Byte, rune, and UTF-8 string literals cover binary data and text.
- **Structures and arrays.** Named structures and inferred anonymous structures accept positional or labeled literals. A typed `{}` zero-initializes its fields when zero is valid. Structures pass and return by value. `f(..point)` supplies the entire argument list from the fields in declaration order. Fixed arrays have explicit or inferred lengths and support indexing, inline structure fields, and multiple dimensions in row-major order.
- **Pointers and allocation.** Take an address with `&`, follow it with prefix or postfix `@`, and use typed pointer arithmetic, indexing, null checks, and pointers to pointers. `alloc`, `realloc`, and `free` manage heap storage. `sizeof` and `alignof` report target layout.
- **Functions and overloading.** Named functions support forward calls, recursion, inferred or explicit results, a final result expression, and early `return`. Typed function pointers accept named functions and expression or block lambdas. `squaredLength(delta)` and `squaredLength(x, y)` select distinct overloads today. Selecting among same-count overloads by parameter type is planned. [Runnable overload example](examples/point-demo/src/geometry/distance.at)
- **Branches and loops.** Block and inline `if` and `unless` can produce values. Zero and null pointers are false in conditions. A block condition can bind a name for both branches. Loops include `while`, `do`/`while`, exclusive `for … from … to … by …`, and array iteration by value or by pointer.
- **Ranges, variants, and matching.** A `range` declares named ordinals, optional associated values (`$Name`), lookup by ordinal, and iteration over keys, values, or both. A variant such as `I64 | U8@` holds one of its alternatives. Branches with different result types can infer a variant. An `is` test narrows a read-only binding on the matching path. Exhaustive `match` supports value and type arms, grouped cases, guards, a wildcard, and a final cleanup arm.
- **Exceptions and panics.** `throw` and `panic` carry structure payloads. Named functions can declare or infer their `throws` contract. Callable types carry that contract too. `?` propagates checked failures and `!` propagates either kind. `?:` and `!:` handle selected failures and can supply a recovery value. `*:` runs on success, recovery, and propagation. The build can set the static exception pool size with `--exception-slots`.
- **Compile-time types and fields.** `type` names an alias. `Type` parameters accept a type argument, and `Structure` parameters specialize on the concrete structure passed. `typeof` inspects an expression without running it, `nameof` supplies a type’s declared name, and `fieldsof` visits direct fields in declaration order with each field’s own type.
- **Modules and packages.** Top-level code in `main.at` supplies the process exit status. Import a file or directory by name, select individual exports, or rename them with `as`. A directory’s `index.at` can re-export names. Imported module initializers run once, dependencies first. The companion `ap` tool manages local and GitHub dependencies, lockfiles, and native libraries through pkg-config.
- **C interop and libraries.** Bodyless function declarations bind linker symbols. Header-backed modules expose C values, typedefs, opaque pointers, and record fields checked against the native header. Bundled bindings cover parts of `stdio`, `stdlib`, `string`, `ctype`, `errno`, and `math`. The `text` module adds byte-string comparison and formatted output.
- **Compiler and tools.** Debug and release profiles use the system C toolchain. `--emit-c` keeps the translation, and builds can link native objects and archives. Source diagnostics flag cases such as a known out-of-range array index or a write through a read-only pointer. The compiler also evaluates integer constants used in fixed array bounds. [Compiler examples](#compiler) · [Compile-time benchmarks](benchmarks.md) · [Editor support](editors/vscode/README.md)

## at, at a glance

### Python-like expressions, native arithmetic

> **Can the player reach the treasure this turn?** On an open grid, each move takes you one tile horizontally or vertically. The treasure is three tiles east and four south. With six moves left, you’ll end up one tile short.
>
> ```julia
> function magnitude(n: I64) => I64:
>     -n if n < 0 else n
>
> function manhattan(dx: I64, dy: I64) => I64:
>     magnitude(dx) + magnitude(dy)
>
> movesLeft := 6
> blocks := manhattan(3, -4)       # 7
> canReach := blocks <= movesLeft  # false
> ```
>
> The last expression in each function gives its result. The `I64` in the signature tells At to use 64-bit integers. It infers the types of `blocks` and `canReach` from their values. On x86-64, GCC 14 at `-O2` compiled `manhattan` to the same eight instructions as the equivalent handwritten C.

### Mutability you can see

> **Each `~` grants a specific write.** At takes its name from `@`, the operator that follows a pointer. `first` can only read. In `~I64~@`, the first `~` lets you change the integer, and the second lets you move the pointer. Drop either mark and the compiler rejects the corresponding write.
>
> ```julia
> samples: ~I64[] := [25, 52, 65]
> first: I64@ := samples
> cursor: ~I64~@ := samples
> cursor += 1      # Move to the second sample.
> cursor@ = 53     # Update that sample. first still points to 25.
> ```

### Structures and free functions

> **Move a point.** At leaves out classes, inheritance, and virtual methods. A structure holds the coordinates and a free function describes the move. At the call site, `&p` shows exactly whose coordinates can change.
>
> ```julia
> structure Point:
>     x: ~I64
>     y: ~I64
>
> function translate(p: ~Point@, dx: I64, dy: I64) => Void:
>     @p.x += dx
>     @p.y += dy
>
> p: ~Point := {3, 4}
> translate(&p, 1, 2)  # p now holds {4, 6}.
> ```

### Named functions, lambdas, and structure expansion

> **Choose a distance function.** `function` introduces a named declaration. A JavaScript-style arrow builds a lambda inline. Either can fill the same statically checked function pointer. At leaves tuples out of the type system. To unpack a structure into arguments, write `..step` and its fields fill the parameters in declaration order.
>
> ```julia
> structure Offset:
>     dx: I64
>     dy: I64
>
> type Metric = (I64, I64) => I64
> function measure(step: Offset, metric: Metric) => I64:
>     metric(..step)
>
> step := Offset{3, 4}
> distance := measure(step, manhattan)              # 7
> climb := measure(step, (_: I64, dy: I64) => dy)   # 4
> ```

### A predictable place for imports

> **Open `main.at` to find the entry point and `index.at` to see what a directory exports.** The point demo’s geometry module gathers names from its files in one place. A caller can use the module name, give it a short alias, or import a single function directly.
>
> ```julia
> # geometry/index.at
> import point: Point
> import distance: measure
>
> # main.at
> import geometry as geo
> import geometry: measure
> origin: geo.Point := {}
> ```

### Ranges that double as enumerations

> **Use the same bounds for a loop or a set of names.** Like Python’s `range(0, 6, 2)`, `from 0 to 6 by 2` visits 0, 2, and 4. In a `range` declaration those numbers become ordinal keys. Here `Bridge` is 2 and `$Bridge` is the reading 52.
>
> ```julia
> range Checkpoint from 0 to 6 by 2:
>     Depot = 25
>     Bridge = 52
>     Hill = 65
>
> total: ~I64 := 0
> for k from 0 to 6 by 2:
>     total += Checkpoint[k]
> ```

> **Match every checkpoint.** A Rust-like `match` is an expression. Each arm supplies the function’s result. Add a checkpoint and the compiler points out that this match needs another arm.
>
> ```julia
> function label(stop: Checkpoint) => U8@:
>     match stop:
>         Depot: "loading bay"
>         Bridge: "river crossing"
>         Hill: "hilltop"
> ```

### Exceptions at the call site

> **Propagate with `?`, recover with `?:`.** Rust’s propagation operator will look familiar. In At it carries a thrown structure up the call chain. Putting the handler on a call takes the place of a `try`/`catch` block. Here one small function checks both ports, and the caller can recover from either failure in one place.
>
> ```julia
> structure InvalidPort: number: I64
>
> function port(n: I64) => I64 throws InvalidPort:
>     if n < 1 or n > 65535: throw InvalidPort{n}
>     n
>
> function nextPort(n: I64) => I64:
>     current := port(n)?
>     port(current + 1)?
>
> chosen := nextPort(65535) ?:
>     InvalidPort: 8080
> ```

> **A panic can be caught.** A bad port in a trusted configuration can signal a broken invariant. Like a Java runtime exception, an At panic can travel up to a handler. The `!` in the contract makes that path visible. Callers use `!` to propagate it or `!:` to recover.
>
> ```julia
> function configuredPort(n: I64) => I64 throws InvalidPort!:
>     port(n) ?:
>         InvalidPort: (err: InvalidPort) => panic err
>
> fallback := configuredPort(0) !:
>     InvalidPort: 8080
> ```

### A small compiler and a short build

> **Build the whole point demo.** The timing baseline shows how long At takes to emit C and how long GCC takes to compile that C into a debug or release object. [Compiler benchmarks](benchmarks.md)
>
> ```sh
> ./build/at examples/point-demo/src/main.at --emit-c -o build/route
> ./build/at --release examples/point-demo/src/main.at -o build/route-opt
> ```
>
> At emits one C11 translation unit. The driver defaults to a debug build (`-O0`). In the optimized build above, GCC folds the point demo’s `shift` helper into its caller. You can give a small operation a name and let the C optimizer eliminate the call when it pays off.

## more at

The point demo walks from `(3, 4)` to `(4, 7)` and back. On the way out it records three squared distances from the origin, packs them into one integer, then decodes them in reverse. [Run the point demo](examples/point-demo/README.md#run-it)

<details open>
<summary>Points, modules, and functions</summary>

> **Imports.** `geo` names the geometry module. `import geometry: measure` also brings the function into scope as `measure(...)`. Each module gets its own import. [main.at](examples/point-demo/src/main.at#L1-L6)
>
> ```julia
> import geometry as geo
> import geometry: measure
> import trace
> import math
> import stdlib
> import text
> ```

> **Module exports.** A directory’s `index.at` lists the names it exposes. These two lines let callers find points and distance functions together under `geometry`. [geometry/index.at](examples/point-demo/src/geometry/index.at#L1-L2)
>
> ```julia
> import point: Point, Offset, translate
> import distance: milesPerBlock, Metric, measure, squaredLength, distanceSquared
> ```

> **Structures.** `Point` has two signed 64-bit coordinates. The `~` on each field permits writes when the point itself is writable. `Offset` shows the same field syntax on one line. [geometry/point.at](examples/point-demo/src/geometry/point.at#L2-L6)
>
> ```julia
> structure Point:
>     x: ~I64
>     y: ~I64
>
> structure Offset: dx: ~I64; dy: ~I64
> ```

> **Bindings and copies.** `{}` starts the origin at `(0, 0)`. Named fields can appear in either order. `:=` declares a binding, and `~geo.Point` makes `position` writable. `start` keeps a copy at `(3, 4)` as `position` moves. [main.at](examples/point-demo/src/main.at#L29-L33)
>
> ```julia
> origin: geo.Point := {}
> east: Int := 3
> north: Int := 4
> position: ~geo.Point := {y = north, x = east}
> start := position
> ```

> **Callbacks and overloads.** `measure` spreads the displacement into a two-argument callback. `squaredLength` accepts either one offset or two coordinates. The `Metric` signature selects its two-coordinate form when you pass it as the callback. [geometry/distance.at](examples/point-demo/src/geometry/distance.at)
>
> ```julia
> type Metric = (I64, I64) => I64
>
> function measure(a: point.Point@, b: point.Point@, metric: Metric) => I64:
>     delta := displacement(@a, @b)
>     metric(..delta)
>
> function squaredLength(x: I64, y: I64): x * x + y * y
>
> function squaredLength(delta: point.Offset) => I64:
>     squaredLength(..delta)
> ```

> **Lambdas and Unicode.** The lambda takes a `Rune` and returns a `geo.Offset`. `match` translates arrows into steps, and `_` catches any other character. `c"↑"` and `c"\u{2191}"` spell the same rune. `[]` infers the array length from its two elements. [main.at](examples/point-demo/src/main.at#L34-L39)
>
> ```julia
> offset := (mark: Rune): geo.Offset =>
>     match mark:
>         c"↗": {+1, +2}
>         c"↑": {dy = 1}
>         _: {}
> steps: ~geo.Offset[] := [offset(c"↗"), offset(c"\u{2191}")]
> ```

> **Conditional expressions.** Each `if … else` selects a coordinate’s absolute value. The lambda returns their sum, so it fits the same `Metric` type as `squaredLength`. [main.at](examples/point-demo/src/main.at#L41-L44)
>
> ```julia
> manhattan: geo.Metric := (dx: I64, dy: I64) =>
>     x := -dx if dx < 0 else dx
>     y := -dy if dy < 0 else dy
>     x + y
> ```

</details>

<details>
<summary>Arrays, pointers, and loops</summary>

> **Fixed arrays.** Each route has two legs, and each leg stores two read-only point addresses. Both dimensions live inside the structure. [main.at](examples/point-demo/src/main.at#L18-L19)
>
> ```julia
> structure Route:
>     legs: geo.Point@[2][2]
> ```

> **Addresses and indexing.** `&` takes each point’s address. `route.legs[1]` selects the homeward row, and indexing that row selects its departure or arrival. [main.at](examples/point-demo/src/main.at#L46-L48)
>
> ```julia
> route := Route{[[&origin, &start], [&start, &origin]]}
> homeward := route.legs[1]
> blocksToOrigin := measure(homeward[0], homeward[1], manhattan)
> ```

> **Walking an array by pointer.** `samples` has a fixed length computed from the checkpoint ordinals. In `~I64~@`, the first `~` allows writes to a sample and the second lets the pointer move. `sample += 1` advances one element, `sample@ =` fills it, and `first` keeps a read-only address at the start. [main.at](examples/point-demo/src/main.at#L56-L66)
>
> ```julia
> stepCount := LastTurn - Departure
> sampleCount := stepCount + 1
> samples: ~I64[sampleCount] := [0, 0, 0]
> sample: ~I64~@ := samples
> first: I64@ := sample
> metric: geo.Metric := geo.squaredLength
> sample@ = measure(route.legs[0][0], route.legs[0][1], metric)
> for step in steps:
>     geo.translate(&position, step)
>     sample += 1
>     sample@ = measure(&origin, &position, metric)
> ```

> **Writing through a pointer.** `&@point.x` takes the address of the caller’s `x` field so `shift` can update it. `@point.y` reaches the other field directly. `step` is passed by value. [geometry/point.at](examples/point-demo/src/geometry/point.at#L8-L12)
>
> ```julia
> function translate(point: ~Point@, step: Offset) => Void:
>     shift(&@point.x, step.dx)
>     @point.y += step.dy
>
> function shift(axis: ~I64@, amount: I64) => Void: @axis += amount
> ```

> **Iteration by reference and by index.** The first loop binds `step` to each element’s address and reverses the offsets in place. The second counts backward by one. Its exclusive `to -1` bound includes index zero. [main.at](examples/point-demo/src/main.at#L108-L112)
>
> ```julia
> for step: ~geo.Offset@ in steps:
>     @step.dx = -@step.dx
>     @step.dy = -@step.dy
> for j from stepCount - 1 to -1 by -1:
>     geo.translate(&position, steps[j])
> ```

> **Pre-test loops and inferred results.** `while` checks each reading before packing it. The `and` test stops at `i < count` if the buffer is exhausted. With no declared result type, At infers `I64 | EncodeError` from the packed number and the two error ordinals. [trace.at](examples/point-demo/src/trace.at#L34-L46)
>
> ```julia
> function encode(samples: I64@, count: I64):
>     if samples == 0 or count <= 0 or count > 9:
>         InvalidInput
>     else:
>         code: ~I64 := 0
>         i: ~I64 := 0
>         while i < count and samples[i] >= 0 and samples[i] <= 99:
>             code *= 100
>             code += samples[i]
>             i += 1
>         match count - i:
>             0: code
>             _: InvalidReading
> ```

> **Post-test loops.** Once the guard succeeds, `do` decodes a reading before testing `while`. The `~I64` parameter gives the function a writable local copy of `code`, while `~I64@` lets it write into the caller’s array. [trace.at](examples/point-demo/src/trace.at#L52-L59)
>
> ```julia
> function decodeNewestFirst(code: ~I64, newest: ~I64@, count: I64) => I64:
>     written: ~I64 := 0
>     if code >= 0 and count > 0:
>         do:
>             newest[written] = takeNewest(&code)
>             written += 1
>         while written < count
>     written
> ```

> **Recursion and an omitted `else`.** `checkDigit` sums decimal digits recursively. For a single digit, `unless` skips the recursive call and `higher` takes the integer default of zero. [trace.at](examples/point-demo/src/trace.at#L77-L80)
>
> ```julia
> # Last digit of the sum of the decimal digits.
> function checkDigit(code: I64) => I64:
>     higher := checkDigit(code / 10) unless code < 10
>     (code % 10 + higher) % 10
> ```

</details>

<details>
<summary>Ranges, variants, and matching</summary>

> **Range tables.** `Departure`, `FirstTurn`, and `LastTurn` are ordinal keys `0`, `1`, and `2`. `$LastTurn` retrieves its associated value, `65`. The `from 1` in `Failure` makes its two keys usable as exit codes `1` and `2`. [main.at](examples/point-demo/src/main.at#L8-L16)
>
> ```julia
> range Checkpoint:
>     Departure = 25
>     FirstTurn = 52
>     LastTurn = 65
>
> # Failure ordinals double as shell exit codes, in priority order.
> range Failure from 1 to 3:
>     RouteMismatch
>     TraceMismatch
> ```

> **Iterating over values.** A range visits its entries in declaration order. `for _, distance` skips the key and packs the three distances into `255265`. Use `for k, distance` for both or `for k` for just the ordinal. [main.at](examples/point-demo/src/main.at#L77-L78)
>
> ```julia
> expectedCode: ~I64 := 0
> for _, distance in Checkpoint: expectedCode = expectedCode * 100 + distance
> ```

> **Variant types.** `|` lets the encoder return either a packed integer or an error ordinal. The active type distinguishes a successful `I64` zero from `InvalidInput`, whose ordinal is also zero. [trace.at](examples/point-demo/src/trace.at#L5-L9)
>
> ```julia
> range EncodeError:
>     InvalidInput
>     InvalidReading
>
> type EncodeResult = I64 | EncodeError
> ```

> **Testing a variant.** Subtracting pointers counts elements. `Samples` pairs the first address with the count, and `..view` passes both to `encode`. The `is I64` check makes the packed integer available on the matching branch. [main.at](examples/point-demo/src/main.at#L73-L76)
>
> ```julia
> view := trace.Samples{first, U32(sample - first + 1)}
> encoded: trace.EncodeResult := trace.encode(..view)
> code := encoded if encoded is I64 else -1
> replay := trace.replay(code, U32(sampleCount))
> ```

> **Matching by type.** The hex and octal literals test both ends of `U8`. The `I64` arm binds the packed value to a typed lambda parameter. The `EncodeError` arm covers the other alternative. [main.at](examples/point-demo/src/main.at#L117-L122)
>
> ```julia
> byteLimits: U8[] := [0x00, 0o377]
> zeroPacked := match trace.encode([byteLimits[0]], 1):
>     I64: (packed: I64) => packed == 0
>     EncodeError: false
> large := trace.encode([byteLimits[1]], 1)
> largeRejected := large is EncodeError and large == InvalidReading
> ```

> **Matching by value and running cleanup.** `0` and `_` cover every reading. After the selected arm saves its result, `*:` removes the last two digits from the caller’s number. For `255265`, the call returns `65` and leaves `2552`. [trace.at](examples/point-demo/src/trace.at#L71-L75)
>
> ```julia
> function takeNewest(code: ~I64@) => I64:
>     match @code:
>         0: () => 0
>         _: (packed: I64) => packed % 100
>         *: code[0] /= 100
> ```

> **Exhaustive ordinal matches.** `k` belongs to `Failure`, so listing its two keys covers every case. The loop keeps the first failing ordinal. [main.at](examples/point-demo/src/main.at#L125-L132)
>
> ```julia
> function firstFailure(routeOK: Bool, samplesOK: Bool) => I64:
>     status: ~I64 := 0
>     for k in Failure:
>         failed := match k:
>             RouteMismatch: not routeOK
>             TraceMismatch: not samplesOK
>         if failed and status == 0: status = k
>     status
> ```

</details>

<details>
<summary>Checked exceptions and panics</summary>

> **Checked exceptions.** A structure carries the failing index. `throw` raises it, and the trailing `?` in `last` propagates it. At infers `last`’s exception contract from that call. `SampleReader` includes the same contract in its function type. [trace.at](examples/point-demo/src/trace.at#L15-L25)
>
> ```julia
> structure MissingSample:
>     index: I64
>
> type SampleReader = (Samples) => I64@ throws MissingSample
>
> function sampleAt(view: Samples, index: I64) => I64@ throws MissingSample:
>     if view.data == 0 or index < 0 or index >= view.count: throw MissingSample{index}
>     &view.data[index]
>
> function last(view: Samples) => I64@:
>     sampleAt(view, I64(view.count) - 1)?
> ```

> **Recovering at the call site.** `readLast` holds a function with the `SampleReader` signature. Its `?:` handler turns `MissingSample` into a null pointer. On success, `last` receives the pointer the function returned. [main.at](examples/point-demo/src/main.at#L79-L81)
>
> ```julia
> readLast: trace.SampleReader := trace.last
> last := readLast(view) ?:
>     trace.MissingSample: 0
> ```

> **Panics and pointers to pointers.** `I64~@@` lets `previous` move the caller’s pointer. `cursor@@` reads the sample through both addresses. At the first sample, `panic` raises the failure marked with `!` in the contract. [trace.at](examples/point-demo/src/trace.at#L28-L31)
>
> ```julia
> function previous(cursor: I64~@@, first: I64@) => I64 throws MissingSample!:
>     if @cursor == first: panic MissingSample{-1}
>     @cursor -= 1
>     cursor@@
> ```

> **Handling a panic.** `!:` lets the caller recover with `-1` if it asks for a sample before the first one. A mismatch clears the `reverseOK` bit with `&= !reverseOK`. [main.at](examples/point-demo/src/main.at#L91-L93)
>
> ```julia
> prior := trace.previous(&reverse, newest) !:
>     trace.MissingSample: -1
> if prior != @reading: verified &= !reverseOK
> ```

</details>

<details>
<summary>Memory, text, and C libraries</summary>

> **Allocating and freeing.** `alloc(I64, count)` reserves an array. `alloc(Samples{…})` allocates and initializes the structure that describes it. If the second allocation fails, `replay` frees the first. On success the caller owns both allocations. [trace.at](examples/point-demo/src/trace.at#L62-L69)
>
> ```julia
> function replay(code: I64, count: U32) => ~Samples@:
>     data := alloc(I64, count)
>     if data == 0: 0
>     else:
>         written := decodeNewestFirst(code, data, count)
>         view := alloc(Samples{data, U32(written)})
>         if view == 0: free(data)
>         view
> ```

> **Growing a buffer.** `realloc` takes a count of elements and preserves the data already read. The line reader returns `ReadFailed` immediately if growth fails. It updates the pointer and capacity together after a successful allocation. [lines.at](examples/point-demo/src/lines.at#L19-L25)
>
> ```julia
> if @line.length == @line.capacity:
>     next: U64 := 64 if @line.capacity == 0 else U64(@line.capacity) * 2
>     grown: ~U8@ := realloc(@line.data, next) if next <= 0x7fffffffffffffff else 0
>     if grown == 0:
>         return ReadFailed
>     @line.data = grown
>     @line.capacity = I64(next)
> ```

> **Byte-sized flags.** `0b01` sets the low bit. Shifting the `U8` left by one gives the reverse check its own bit, so one byte can record both results. [main.at](examples/point-demo/src/main.at#L82-L84)
>
> ```julia
> forwardOK := U8(0b01)
> reverseOK := forwardOK << 1
> verified: ~U8 := forwardOK
> ```

> **Text and bytes.** The string initializes a writable, NUL-terminated byte array. `b"0"` supplies the ASCII digit zero. Iterating over checkpoint keys and values lets the demo check each sample and write its two decimal digits into the buffer. [main.at](examples/point-demo/src/main.at#L97-L101)
>
> ```julia
> readings: ~U8[] := "00/00/00"
> for k, distance in Checkpoint:
>     if samples[k] != distance: verified &= !forwardOK
>     readings[3 * k] = U8(b"0" + samples[k] / 10)
>     readings[3 * k + 1] = U8(b"0" + samples[k] % 10)
> ```

> **Numeric conversions and C calls.** `CInt(...)` converts coordinates to the type that libc’s `abs` expects. `math.hypot` takes two doubles. The imported `Float` scale, `geo.milesPerBlock`, is initialized once before `main.at` runs. [main.at](examples/point-demo/src/main.at#L49-L53)
>
> ```julia
> expectedBlocks := stdlib.abs(CInt(start.x)) + stdlib.abs(CInt(start.y))
> # The direct route is five blocks as the crow flies.
> directBlocks := math.hypot(Double(start.x), Double(start.y))
> # Each city block measures half a mile on this map.
> milesToOrigin := Double(blocksToOrigin) * geo.milesPerBlock
> ```

> **C callbacks.** C’s sort routine passes two `Void@` addresses. `I64@(left)` casts the first address to a read-only sample pointer, and the final `@` reads the integer. Equal values yield zero through the omitted `else`. [main.at](examples/point-demo/src/main.at#L21-L27)
>
> ```julia
> function compareReadings(left: Void@, right: Void@) => CInt:
>     a := I64@(left)@
>     b := I64@(right)@
>     if a < b: -1
>     else: 1 if a > b
> ```

> **Element sizes.** `sizeof(I64)` supplies `qsort` with the width of each element in bytes. The C library reorders the samples in place using the At comparator, so the middle element is the median. [main.at](examples/point-demo/src/main.at#L103-L104)
>
> ```julia
> stdlib.qsort(samples, CSize(sampleCount), CSize(sizeof(I64)), compareReadings)
> median := samples[sampleCount / 2]
> ```

> **File I/O.** `stdio.FILE` names C’s opaque stream type. The `x` in `"wbx"` requests exclusive creation, preserving the first failure report. The function checks both the byte count and the result of closing the stream. [trace.at](examples/point-demo/src/trace.at#L83-L88)
>
> ```julia
> function saveReadings(path: CChar@, data: U8@, count: CSize) => Bool:
>     if file := stdio.fopen(path, "wbx"):
>         written := stdio.fwrite(data, 1, count, file)
>         closed := stdio.fclose(file)
>         return written == count and closed == 0
>     false
> ```

> **Formatted output and exit status.** The reporter takes a compile-time `Type` parameter and uses its name to label the readings. `sizeof(readings) - 1` excludes the trailing NUL from the saved file. The condition binds the first failure code for reporting. A nonzero code becomes the exit status. Success yields zero through the omitted `else`. [main.at](examples/point-demo/src/main.at#L134-L143)
>
> ```julia
> function reportFailure(T: Type, readings: U8@, status: I64) => Bool:
>     text.print("%s readings %s, failure %d\n", [nameof(T), readings, status], 3)
>
> if status := firstFailure(routeOK, samplesOK):
>     reportFailure(Route, readings, status)
>     if trace.saveReadings("route-failure.txt", readings, CSize(sizeof(readings) - 1)): text.write("saved route-failure.txt\n")
>     else: trace.showSavedReadings("route-failure.txt")
>     status
> ```

</details>

## compiler

### See what broke when you change a type

Say you add `Paused` to a range that used to contain only `Ready` and `Done`. A C `switch` can legally omit the new case. When an At `match` lists the original two, the compiler names the missing case and points to the expression you need to update.

```text
main.at:7:5: error: match does not cover 'Paused'
    match state:
    ^
```

An ordinary At build also catches these mistakes. C compilers can warn about them, but C11 doesn’t require them to stop the build.

| What you wrote | What At reports |
| --- | --- |
| `volume: U8 := 256` | `integer literal outside U8 range (0 to 255)` |
| `samples[last]` for a three-element array with `last := 1 + 2` | `array index out of bounds (index 3, length 3)` |
| `&reading` as a function’s result when `reading` is a local | `cannot return the address of a local` |

The array check applies when the compiler can work out the index. Runtime indices still use C’s unchecked indexing rules.

### Make a C failure visible to every caller

`stdio.putchar` reports failure with C’s `EOF` sentinel. Check it once in an At wrapper and every caller gets a checked exception carrying the byte that failed. The Rust-style `?` shows exactly where that failure can escape.

```julia
import stdio

structure WriteFailed: byte: U8

function writeByte(byte: U8) => CInt throws WriteFailed:
    result := stdio.putchar(byte)
    if result == stdio.EOF: throw WriteFailed{byte}
    result

writeByte(b"A")?
0
```

Drop the `?` and the diagnostic points to the call. Use `?:` there if the caller can recover.

```text
main.at:10:1: error: checked call requires '?' or '?:', or use '!' to allow panics
writeByte(b"A")
^
```

### Put a memory budget on exceptions

At reserves a static pool for exception payloads. Throwing takes one slot, propagating through ten calls still uses that same slot, and handling the failure releases it. The default is 1,024 slots. For a small target, you can give the whole program four.

```sh
./build/at examples/point-demo/src/main.at --exception-slots 4 -o build/route
```

If a throw or panic exhausts the pool, the program reports its source location and stops. A program that needs no exception storage gets no pool. Set `--exception-slots 0` to make that a build requirement, including for imported code. `ap build` accepts the same flag.

### Build for debugging or release

Both `at` and `ap build` default to a debug build (`-O0 -g`) so you can step through your program. Use `--release` for an optimized executable (`-O2 -g0`). From the repository root, build the same line counter both ways.

```sh
./build/at --debug examples/count-lines/main.at --emit-c -o build/lines
./build/at --release examples/count-lines/main.at -o build/lines-fast
```

`--emit-c` works with either profile. Open `build/lines.c` to inspect the code or compile it with `cc -std=c11 -Os build/lines.c -o build/lines-small` to optimize for size. Its `#line` directives carry the original At filenames and line numbers into C compiler diagnostics. Set `CC=clang` to select Clang for the At driver, or pass `--link-object path/to/library.a` to link an existing native library. If an At build fails, the last successful executable stays in place.

## Explore At

- Build a Unix-style filter that counts lines from standard input. [count-lines source](examples/count-lines/main.at)
- Follow a route through structures, callbacks, and checked exceptions in the [point demo guide](examples/point-demo/README.md).
- Explore the decisions behind At’s pointers, ranges, and exception contracts. [Language design](DESIGN.md)
