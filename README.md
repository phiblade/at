# the at (@) programming language

*at: where it's at*

At is a small general-purpose programming language with manual memory management for people who like the readability of Python and want to write native programs. You keep data in structures and write ordinary functions to work on it. At checks the types at compile time and translates your code directly to C11. You can open the generated C, call a C library, and let your C compiler optimize the result.

`static typing` `type inference` `explicit mutability` `typed pointers` `manual memory management` `structures` `fixed arrays` `slices` `variadic functions` `lambdas` `closures` `generics` `deferred inputs` `enum tables` `tagged variants` `exhaustive match` `checked exceptions` `panics` `compile-time reflection` `built-in tests` `path imports` `separate compilation` `C interop` `C11 output`

**Compiler development build ([main](https://github.com/phiblade/at/commits/main/))** · [Build your first program](#installing-at) · [Try a movement rule for a tile game](#python-like-expressions-native-arithmetic)

## Why?

Programmers make mistakes. We’ve spent decades designing languages around that fact, and I think we’ve gotten stuck arguing about which decisions a programmer can be trusted to make. Garbage collection is a good example. Forgetting to free a buffer is an easy mistake. I still want to decide how long that buffer lives.

These days I can ask an agent to write a file reader and tests for its edge cases. Then I sit down with the diff. If a read fails halfway through, can I follow that path and see who frees the buffer? Would I make the same call? I created At because I want C’s control over the machine, and I want those decisions to be easy to spot and question when I read the code.

[Comparisons](#comparisons) · [at, at a glance](#at-at-a-glance) · [More examples](#more-at) · [Compiler](#compiler) · [Language manual](manual.md) · [Editor setup](editors/vscode/README.md) · [GitHub highlighting](https://github.com/phiblade/at-chrome)

## installing at

On macOS or Linux, install Git, a C11 compiler, Python 3, Meson, and Ninja. Build the compiler and put it on your path.

```sh
git clone https://github.com/phiblade/at.git
meson setup at/build at
meson compile -C at/build
export PATH="$PWD/at/build:$PATH"
```

The build also produces `pat`, the At source formatter. Run `pat --check` in a project to check its layout. [Formatter usage](manual.md#format-at-source-with-pat)

Create a directory with a `main.at` entry point, compile it, and run it.

```sh
mkdir hello && cd hello
printf 'import * as stdio from "stdio"\nstdio.puts("Hello from At!")\n0\n' > main.at
atc
./main
```

For a project with dependencies or tests, [`ap init hello`](https://github.com/phiblade/ap) scaffolds an `ap.yml` and `src/main.at`. Inside the project, `ap build` writes `bin/main` and `ap test` runs your [tests](#tests-beside-the-code). [Package workflow](manual.md#build-a-local-package)

<a name="comparisons"></a>

<details>
<summary>At vs Python</summary>

| When you want to… | Python 3 | At |
| --- | --- | --- |
| Run a program | A Python interpreter loads the code. Type annotations support optional static checking. | The compiler checks types, emits C11, and invokes the system C compiler to build a native executable. |
| Model game state | Classes, dataclasses, lists, tuples, dictionaries, and sets are available out of the box. | Structures hold fields inline. Free functions operate on them. Fixed arrays store repeated values contiguously. Growing a buffer is explicit. |
| Work with numbers and text | Integers grow as needed. Strings contain Unicode code points, and `bytes` stores binary data. | Choose an integer width or a native type. String literals supply NUL-terminated UTF-8 bytes. A `Rune` holds one Unicode scalar. |
| Call a function in several ways | Keyword and default arguments cover many call shapes. `typing.overload` describes signatures for type checkers. `*args` collects any number of values. One implementation handles the calls. | Calls are positional. Each function name has one signature. A last parameter such as `values: I64...` collects any number of typed arguments. Pass a structure when you want field names at the call site. |
| Choose among cases | A `match` statement can unpack sequences, mappings, and class instances. A subject may match no case. | A `match` expression produces a value. Its arms must cover the subject, so adding an enum member can reveal a missing case at compile time. |
| Handle failure and cleanup | `try`, `except`, `finally`, and `with` can cover a block of operations. Python manages object lifetimes. | Mark a fallible call where it happens. Recover or propagate there, and use `*:` for cleanup. The caller can see where a buffer or file gets released. |
| Index an array | A list accepts negative indices and raises `IndexError` outside its bounds. | Fixed arrays start at zero. The compiler rejects known invalid indices. Runtime indexing is unchecked. |
| Take part of a sequence | `values[2:5]` copies a list. A step and negative positions are allowed. | `values[2 to 5]` is a slice, an address and a count that refer to the original items. The compiler rejects bounds it knows are wrong. |
| Leave a loop early | `break` and `continue`, with an optional `else` on the loop. | `break` and `continue` work in `for`, `while` and `do` loops. Use `return` to leave nested loops. |
| Test the code | `unittest` ships with Python. Many projects use pytest. An `assert` runs unless you pass `-O`. | `test` and `assert` are part of the language, and `ap test` runs them. Ordinary builds leave every `assert` out. |
| Pass or suspend work | Closures can capture locals. Generators and coroutines can suspend and resume. | Closures capture locals by value and can be returned or passed to At functions. Named functions and noncapturing lambdas also fit C callback pointers. |

</details>

<details>
<summary>At vs C</summary>

| When you want to… | C11 | At |
| --- | --- | --- |
| Share or modify storage | Pointers, arrays, and `malloc`/`realloc`/`free` give direct control. `const` marks read-only access. | Arrays store elements inline, and pointers can refer directly to them. Bindings start read-only. Each `~` grants a write to a particular value or pointer level. Use `stdlib.alloc<T>(count)` for elements, `stdlib.malloc` for bytes and `realloc(p, count)` to resize by element count. |
| Pass an array | An array argument becomes a pointer, so its length travels separately. | A slice such as `I64[]@` carries the address and the count. The compiler fills in the count when you pass an array. |
| Accept any number of arguments | `...` drops the types and the count. The function has to learn both another way, such as from a format string. | `values: I64...` collects type-checked arguments into a slice. An alias such as `U8@ \| I64` accepts several types. |
| Represent alternatives | An `enum` gives names to integers. A tagged union pairs a `union` with a separately maintained discriminator. | An enum pairs named ordinals with optional values. A variant carries its active type, which `is` and exhaustive `match` can inspect. |
| Share a function name | Functions have distinct names. A macro can use `_Generic` to dispatch by type. | Use distinct names for distinct operations. A `Structure` parameter can accept multiple concrete structure types. |
| Report a failure | APIs choose a convention, such as a null pointer, a status code, or a sentinel plus `errno`. | C bindings preserve those conventions. An At wrapper can translate one into a typed exception and let the compiler check its callers. |
| Reuse code at compile time | Headers, macros, conditional compilation, and `_Generic` can share declarations, select builds, or generate expressions. | Generic functions specialize on type arguments. `Type` and `Structure` support compile-time inspection, and `fieldsof` expands a loop for each field. At source has no preprocessor. |
| Organize a build | Source files compile separately. Headers supply shared declarations, and the linker combines the objects. | `main.at` is the entry point. By default the compiler emits one C11 translation unit. Use `atc -c` to compile individual files and link the resulting objects with At or C code. |
| Use a native library or hardware interface | Include its headers directly. C also provides raw unions, bit-fields, `volatile`, and atomic operations. | Import an At binding. It can expose C functions, including variadic ones such as `printf`, along with values, opaque handles, and selected record fields. A C shim can own interfaces that need those lower-level C features. |

</details>

## at, at a glance

### Python-like expressions, native arithmetic

> **Can the player reach the treasure this turn?** On an open grid, each move takes you one tile horizontally or vertically. The treasure is three tiles east and four south. With six moves left, you’ll end up one tile short.
>
> ```julia
> magnitude := (n: I64): I64 =>
>     -n if n < 0 else n
>
> manhattan := (dx: I64, dy: I64): I64 =>
>     magnitude(dx) + magnitude(dy)
>
> movesLeft := 6
> blocks := manhattan(3, -4)       # 7
> canReach := blocks <= movesLeft  # false
> ```
>
> Each function here consists of one expression, so it returns that value implicitly. With multiple statements, declare the result type and use `return`. The `I64` in the signature tells At to use 64-bit integers. It infers the types of `blocks` and `canReach` from their values. On x86-64, GCC 14 at `-O2` compiled `manhattan` to the same eight instructions as the equivalent handwritten C.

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

### Slices know their length

> **Pass an array without counting it.** `I64[]@` is a slice, the address of the first item and a count. The compiler supplies the count when you pass an array. `to` selects part of one without copying it, and the end is exclusive.
>
> ```julia
> sum := (values: I64[]@): I64 =>
>     total: ~I64 := 0
>     for value in values: total += value
>     return total
>
> miles := [3, 9, 12, 21]
> sum(miles)           # 45
> sum(miles[1 to 3])   # 21
> sum(miles[2 to])     # 33
> ```
>
> A slice only borrows its items, so the array has to outlive it. Write `~I64[]@` to let the function change them. [More about slices](manual.md#pass-an-array-with-its-count)

> **Or pass the items directly.** `I64...` on the last parameter collects any number of arguments into a slice. At checks each one against the declared type. `..` passes a slice you already have.
>
> ```julia
> longest := (values: I64...): I64 =>
>     best: ~I64 := 0
>     for value in values:
>         if value > best: best = value
>     return best
>
> longest(9, 42, 21)       # 42
> longest(..miles)         # 21
> ```
>
> You can call C’s variadic functions too, as in `stdio.printf("%d tiles\n", CInt(3))`. [Variadic parameters](manual.md#accept-any-number-of-arguments)

### Loops and branches you can leave early

> **Find the first tile you can afford.** `elif` continues a chain of conditions. `continue` moves on to the next item and `break` ends the loop.
>
> ```julia
> firstStop := (costs: I64[]@, budget: I64): I64 =>
>     stop: ~I64 := -1
>     for i from 0 to costs.count:
>         if costs[i] < 0: continue       # A wall.
>         elif costs[i] <= budget:
>             stop = i
>             break
>     return stop
>
> firstStop([-1, 9, 4, 2], 5)  # 2
> ```

### Structures and free functions

> **Move a point.** At leaves out classes, inheritance, and virtual methods. A structure holds the coordinates and a free function describes the move. At the call site, `&p` shows exactly whose coordinates can change.
>
> ```julia
> struct Point:
>     x: ~I64
>     y: ~I64
>
> translate := (p: ~Point@, dx: I64, dy: I64): Void =>
>     @p.x += dx
>     @p.y += dy
>
> p: ~Point := {3, 4}
> translate(&p, 1, 2)
> p.x + p.y  # 10
> ```

### Optional settings without overloads

> **Name only what you change.** A structure member can declare a default. A function that takes the structure gets optional, named settings, and every value still has a type.
>
> ```julia
> struct Window:
>     width: I64 = 640
>     height: I64 = 480
>
> area := (window: Window): I64 => window.width * window.height
>
> area({})              # 307200
> area({width = 800})   # 384000
> ```
>
> A member without a default starts at zero. [Default values](manual.md#give-members-default-values)

### Named functions, lambdas, and structure expansion

> **Choose a distance function.** Pass `manhattan` from the first example or an inline lambda to `measure`. The callback receives the two fields of `step` in declaration order.
>
> ```julia
> struct Offset:
>     dx: I64
>     dy: I64
>
> alias Metric = (I64, I64): I64
> measure := (step: Offset, metric: Metric): I64 =>
>     metric(..step)
>
> step := Offset{3, 4}
> distance := measure(step, manhattan)              # 7
> climb := measure(step, (_: I64, dy: I64) => dy)   # 4
> ```

### Generics and closures

> **Give the type and the value different jobs.** The compiler infers `T` separately at each call to `identity`. Each call to `add` copies its own `amount` into the returned function.
>
> ```julia
> identity := <T>(value: T): T => value
> add := (amount: I64) => (n: I64) => n + amount
>
> plusTwo := add(2)
> plusTwo(identity(40))  # 42
> ```

### A predictable place for imports

> **Read the dependencies at the top of each file.** A quoted path starting with `./` or `../` is relative to that file. A bare name selects a configured dependency or a bundled module. Bring in just the types you use and keep function calls qualified.
>
> ```julia
> import * as geo, Point from "./geometry"
>
> origin: Point := {}
> target := Point{3, 4}
> geo.distanceSquared(&origin, &target)  # 25
> ```

### Enums with ordinal keys and associated values

> **Use the same bounds for a loop or a set of names.** Like Python’s `range(0, 6, 2)`, `from 0 to 6 by 2` visits 0, 2, and 4. In an `enum` declaration those numbers become ordinal keys. Here `Bridge` is 2 and `valueof(Bridge)` is the reading 52.
>
> ```julia
> enum Checkpoint from 0 to 6 by 2:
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
> label := (stop: Checkpoint): U8@ =>
>     match stop:
>         Depot: "loading bay"
>         Bridge: "river crossing"
>         Hill: "hilltop"
> ```

### Exceptions at the call site

> **Propagate with `?`, recover with `?:`.** Rust’s propagation operator will look familiar. In At it carries a thrown structure up the call chain. Putting the handler on a call takes the place of a `try`/`catch` block. Here one small function checks both ports, and the caller can recover from either failure in one place.
>
> ```julia
> struct InvalidPort: number: I64
>
> port := (n: I64): I64 throws InvalidPort =>
>     if n < 1 or n > 65535: throw InvalidPort{n}
>     return n
>
> nextPort := (n: I64): I64 throws InvalidPort =>
>     current := port(n)?
>     return port(current + 1)?
>
> chosen := nextPort(65535) ?: InvalidPort: 8080
> ```

> **A panic can be caught.** A bad port in a trusted configuration can signal a broken invariant. Like a Java runtime exception, an At panic can travel up to a handler. The `!` in the contract makes that path visible. Callers use `!` to propagate it or `!:` to recover.
>
> ```julia
> configuredPort := (n: I64): I64 throws InvalidPort! =>
>     port(n) ?: InvalidPort: InvalidPort((err) => {number = err.number})
>
> fallback := configuredPort(0) !: InvalidPort: 8080
> ```

> **One fallback or one cleanup.** `configuredPort(0) !_: 8080` recovers from every checked exception and panic at that call. `run() !*: close()` runs cleanup on either outcome and lets failures propagate. [All four shorthands](manual.md#single-arm-shorthands)

### Tests beside the code

> **Write the check where you write the function.** A `test` block can go in any file. `ap test` finds them all and runs each one in its own process.
>
> ```julia
> add := (a: I64, b: I64) => a + b
>
> test "adds two numbers":
>     assert add(2, 3) == 6
> ```
>
> A failed `assert` shows the condition and both values.
>
> ```text
> math.at:4: assertion failed: add(2, 3) == 6
>   left: 5
>   right: 6
> ```
>
> Debug and release builds leave out the tests and every `assert`, so neither costs anything in the program you ship. [Testing guide](manual.md#write-tests)

### A small compiler and a short build

> **Build the whole point demo.** The timing baseline shows how long At takes to emit C and how long GCC takes to compile that C into a debug or release object. [Compiler benchmarks](benchmarks.md)
>
> ```sh
> ./build/atc examples/point-demo/src/main.at --emit-c -o build/route
> ./build/atc --release examples/point-demo/src/main.at -o build/route-opt
> ```
>
> By default At emits one C11 translation unit. The driver defaults to a debug build (`-O0`). In the optimized build above, GCC folds the point demo’s `shift` helper into its caller. You can give a small operation a name and let the C optimizer eliminate the call when it pays off.

## more at

The point demo walks from `(3, 4)` to `(4, 7)` and back. On the way out it records three squared distances from the origin, packs them into one integer, then decodes them in reverse. [Run the point demo](examples/point-demo/README.md#run-it)

<details open>
<summary>Points, modules, and functions</summary>

> **Imports.** A namespace can share a line with selected names. The demo calls `geo.translate` and names `Point` directly. The geometry directory exposes both through explicit aliases in [root.at](examples/point-demo/src/geometry/root.at). [main.at](examples/point-demo/src/main.at#L1-L6)
>
> ```julia
> import * as math from "math"
> import * as stdlib from "stdlib"
> import * as text from "text"
>
> import * as geo, Offset, Point from "./geometry"
> import * as trace, EncodeError, InvalidReading from "./trace"
> ```

> **Structures.** `Point` has two signed 64-bit coordinates. The `~` on each field permits writes when the point itself is writable. `Offset` shows the same field syntax on one line. [geometry/point.at](examples/point-demo/src/geometry/point.at#L2-L6)
>
> ```julia
> struct Point:
>     x: ~I64
>     y: ~I64
>
> struct Offset: dx: ~I64; dy: ~I64
> ```

> **Bindings and copies.** `{}` starts the origin at `(0, 0)`. Named fields can appear in either order. `:=` declares a binding, and `~Point` makes `position` writable. `start` keeps a copy at `(3, 4)` as `position` moves. [main.at](examples/point-demo/src/main.at#L29-L33)
>
> ```julia
> origin: Point := {}
> east: Int := 3
> north: Int := 4
> position: ~Point := {y = north, x = east}
> start := position
> ```

> **Functions as arguments.** `Metric` names a function type. `distanceSquared` passes a named function to `measure`, which reads both points through `@` and spreads the displacement’s fields into the callback with `..`. The last expression supplies the result. [geometry/distance.at](examples/point-demo/src/geometry/distance.at#L5-L12)
>
> ```julia
> alias Metric = (I64, I64): I64
>
> distanceSquared := (a: Point@, b: Point@): I64 =>
>     measure(a, b, squaredLength)
>
> measure := (a: Point@, b: Point@, metric: Metric): I64 =>
>     delta := displacement(@a, @b)
>     return metric(..delta)
> ```

> **Lambdas and Unicode.** The lambda takes a `Rune` and returns an `Offset`. `match` translates arrows into steps, and `_` catches any other character. `c"↑"` and `c"\u{2191}"` spell the same rune. `[]` infers the array length from its two elements. [main.at](examples/point-demo/src/main.at#L34-L39)
>
> ```julia
> offset := (mark: Rune): Offset =>
>     match mark:
>         c"↗": {+1, +2}
>         c"↑": {dy = 1}
>         _: {}
> steps: ~Offset[] := [offset(c"↗"), offset(c"\u{2191}")]
> ```

> **Conditional expressions.** Each `if … else` selects a coordinate’s absolute value. The lambda returns their sum, so it fits the same `Metric` type as `squaredLength`. [main.at](examples/point-demo/src/main.at#L41-L44)
>
> ```julia
> manhattan: geo.Metric := (dx: I64, dy: I64): I64 =>
>     x := -dx if dx < 0 else dx
>     y := -dy if dy < 0 else dy
>     return x + y
> ```

</details>

<details>
<summary>Arrays, pointers, and loops</summary>

> **Fixed arrays.** Each route has two legs, and each leg stores two read-only point addresses. Both dimensions live inline. At checks a known index against its dimension at compile time. A runtime index is unchecked. [main.at](examples/point-demo/src/main.at#L18-L19)
>
> ```julia
> struct Route:
>     legs: Point@[2][2]
> ```

> **Addresses and indexing.** `&` takes each point’s address. `route.legs[1]` selects the homeward row, and indexing that row selects its departure or arrival. [main.at](examples/point-demo/src/main.at#L46-L48)
>
> ```julia
> route := Route{[[&origin, &start], [&start, &origin]]}
> homeward := route.legs[1]
> blocksToOrigin := geo.measure(homeward[0], homeward[1], manhattan)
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
> sample@ = geo.measure(route.legs[0][0], route.legs[0][1], metric)
> for step in steps:
>     geo.translate(&position, step)
>     sample += 1
>     sample@ = geo.measure(&origin, &position, metric)
> ```

> **Writing through a pointer.** `&@point.x` takes the address of the caller’s `x` field so `shift` can update it. `@point.y` reaches the other field directly. `step` is passed by value. [geometry/point.at](examples/point-demo/src/geometry/point.at#L8-L12)
>
> ```julia
> translate := (point: ~Point@, step: Offset): Void =>
>     shift(&@point.x, step.dx)
>     @point.y += step.dy
>
> shift := (axis: ~I64@, amount: I64): Void => @axis += amount
> ```

> **Iteration by reference and by index.** The first loop binds `step` to each element’s address and reverses the offsets in place. The second counts backward by one. Its exclusive `to -1` bound includes index zero. [main.at](examples/point-demo/src/main.at#L107-L111)
>
> ```julia
> for step: ~Offset@ in steps:
>     @step.dx = -@step.dx
>     @step.dy = -@step.dy
> for j from stepCount - 1 to -1 by -1:
>     geo.translate(&position, steps[j])
> ```

> **Pre-test loops and variant results.** `while` checks each reading before packing it. The `and` test stops at `i < count` if the buffer is exhausted. The declared result, `EncodeResult`, holds either the packed number or an error ordinal. [trace.at](examples/point-demo/src/trace.at#L46-L58)
>
> ```julia
> encode := (samples: I64@, count: I64): EncodeResult =>
>     if samples == 0 or count <= 0 or count > 9:
>         return InvalidInput
>
>     code: ~I64 := 0
>     i: ~I64 := 0
>     while i < count and samples[i] >= 0 and samples[i] <= 99:
>         code *= 100
>         code += samples[i]
>         i += 1
>     return match count - i:
>         0: code
>         _: InvalidReading
> ```

> **Post-test loops.** Once the guard succeeds, `do` decodes a reading before testing `while`. The `~I64` parameter gives the function a writable local copy of `code`, while `~I64@` lets it write into the caller’s array. [trace.at](examples/point-demo/src/trace.at#L64-L71)
>
> ```julia
> decodeNewestFirst := (code: ~I64, newest: ~I64@, count: I64): I64 =>
>     written: ~I64 := 0
>     if code >= 0 and count > 0:
>         do:
>             newest[written] = takeNewest(&code)
>             written += 1
>         while written < count
>     return written
> ```

> **Recursion and an explicit base case.** `checkDigit` sums decimal digits recursively. For a single digit, `unless` skips the recursive call and `else 0` supplies the sum of the remaining digits. [trace.at](examples/point-demo/src/trace.at#L95-L98)
>
> ```julia
> # Last digit of the sum of the decimal digits.
> checkDigit := (code: I64): I64 =>
>     higher := checkDigit(code / 10) unless code < 10 else 0
>     return (code % 10 + higher) % 10
> ```

</details>

<details>
<summary>Enums, variants, and matching</summary>

> **Enum tables.** `Departure`, `FirstTurn`, and `LastTurn` are ordinal keys `0`, `1`, and `2`. `valueof(LastTurn)` retrieves its associated value, `65`. The `from 1` in `Failure` makes its two keys usable as exit codes `1` and `2`. [main.at](examples/point-demo/src/main.at#L8-L16)
>
> ```julia
> enum Checkpoint:
>     Departure = 25
>     FirstTurn = 52
>     LastTurn = 65
>
> # Failure ordinals double as shell exit codes, in priority order.
> enum Failure from 1 to 3:
>     RouteMismatch
>     TraceMismatch
> ```

> **Iterating over values.** An enum visits its entries in declaration order. `for _, distance` skips the key and packs the three distances into `255265`. Use `for k, distance` for both or `for k` for just the ordinal. [main.at](examples/point-demo/src/main.at#L78-L79)
>
> ```julia
> expectedCode: ~I64 := 0
> for _, distance in Checkpoint: expectedCode = expectedCode * 100 + distance
> ```

> **Variant types.** `|` lets the encoder return either a packed integer or an error ordinal. The active type distinguishes a successful `I64` zero from `InvalidInput`, whose ordinal is also zero. [trace.at](examples/point-demo/src/trace.at#L8-L12)
>
> ```julia
> enum EncodeError:
>     InvalidInput
>     InvalidReading
>
> alias EncodeResult = I64 | EncodeError
> ```

> **Testing a variant.** Subtracting pointers counts elements. `Samples` pairs the first address with the count, and `..view` passes both to `encode`. The `is I64` check makes the packed integer available on the matching branch. [main.at](examples/point-demo/src/main.at#L74-L77)
>
> ```julia
> view := trace.Samples{first, U32(sample - first + 1)}
> encoded: trace.EncodeResult := trace.encode(..view)
> code := encoded if encoded is I64 else -1
> replay := trace.replay(code, U32(sampleCount))
> ```

> **Matching by type.** The hex and octal literals test both ends of `U8`. The `I64` arm binds the packed value to a typed lambda parameter. The `EncodeError` arm covers the other alternative. [main.at](examples/point-demo/src/main.at#L116-L121)
>
> ```julia
> byteLimits: U8[] := [0x00, 0o377]
> zeroPacked := match trace.encode([byteLimits[0]], 1):
>     I64: (packed: I64) => packed == 0
>     EncodeError: false
> large := trace.encode([byteLimits[1]], 1)
> largeRejected := large is EncodeError and large == InvalidReading
> ```

> **Matching by value and running cleanup.** `0` and `_` cover every reading. After the selected arm saves its result, `*:` removes the last two digits from the caller’s number. For `255265`, the call returns `65` and leaves `2552`. [trace.at](examples/point-demo/src/trace.at#L89-L93)
>
> ```julia
> takeNewest := (code: ~I64@): I64 =>
>     match @code:
>         0: () => 0
>         _: (packed: I64) => packed % 100
>         *: code[0] /= 100
> ```

> **Exhaustive ordinal matches.** `k` belongs to `Failure`, so listing its two keys covers every case. The loop keeps the first failing ordinal. [main.at](examples/point-demo/src/main.at#L124-L131)
>
> ```julia
> firstFailure := (routeOK: Bool, samplesOK: Bool): I64 =>
>     status: ~I64 := 0
>     for k in Failure:
>         failed := match k:
>             RouteMismatch: not routeOK
>             TraceMismatch: not samplesOK
>         if failed and status == 0: status = k
>     return status
> ```

</details>

<details>
<summary>Checked exceptions and panics</summary>

> **Wrapping exceptions.** Reading a sample can fail because the index is outside the trace or the buffer is missing. The `SampleFailure` union names both causes. One handler wraps either as `UnreadableTrace` with the sample count. [trace.at](examples/point-demo/src/trace.at#L22-L37)
>
> ```julia
> struct MissingSample: index: I64
> struct MissingBuffer: count: U32
> struct UnreadableTrace: count: U32
>
> alias SampleFailure = MissingSample | MissingBuffer
> alias SampleReader = (Samples): I64@ throws UnreadableTrace
>
> sampleAt := (view: Samples, index: I64): I64@ throws SampleFailure =>
>     if index < 0 or index >= view.count:
>         throw MissingSample{index}
>     unless view.data:
>         throw MissingBuffer{view.count}
>     return &view.data[index]
>
> last := (view: Samples) throws UnreadableTrace =>
>     sampleAt(view, I64(view.count) - 1) ?: SampleFailure: UnreadableTrace({count = view.count})
> ```

> **Recovering at the call site.** `readLast` holds a function with the `SampleReader` signature. Its `?:` handler turns `UnreadableTrace` into a null pointer. On success, `last` receives the pointer the function returned. [main.at](examples/point-demo/src/main.at#L80-L81)
>
> ```julia
> readLast: trace.SampleReader := trace.last
> last := readLast(view) ?: trace.UnreadableTrace: 0
> ```

> **Panics and pointers to pointers.** `I64~@@` lets `previous` move the caller’s pointer. `cursor@@` reads the sample through both addresses. At the first sample, `panic` raises the failure marked with `!` in the contract. [trace.at](examples/point-demo/src/trace.at#L40-L43)
>
> ```julia
> previous := (cursor: I64~@@, first: I64@): I64 throws MissingSample! =>
>     if @cursor == first: panic MissingSample{-1}
>     @cursor -= 1
>     return cursor@@
> ```

> **Handling a panic.** `!:` lets the caller recover with `-1` if it asks for a sample before the first one. A mismatch clears the `reverseOK` bit with `&= !reverseOK`. [main.at](examples/point-demo/src/main.at#L91-L92)
>
> ```julia
> prior := trace.previous(&reverse, newest) !: trace.MissingSample: -1
> if prior != @reading: verified &= !reverseOK
> ```

</details>

<details>
<summary>Memory, text, and C libraries</summary>

> **Allocating and freeing.** The point demo uses ordinary C library calls. `replay` checks the byte count before allocating the decoded samples. If allocating the view fails, it frees the samples. On success the caller owns both allocations. [trace.at](examples/point-demo/src/trace.at#L74-L87)
>
> ```julia
> replay := (code: I64, count: U32): ~OwnedSamples@ =>
>     bytes := I64(count) * sizeof(I64)
>     if count == 0 or I64(CSize(bytes)) != bytes:
>         return 0
>     data := ~I64@(stdlib.malloc(CSize(bytes)))
>     if data == 0: return 0
>     written := decodeNewestFirst(code, data, count)
>     view := ~OwnedSamples@(stdlib.malloc(CSize(sizeof(OwnedSamples))))
>     if view == 0:
>         stdlib.free(data)
>         return 0
>     value: OwnedSamples := {data, U32(written)}
>     string.memcpy(view, &value, CSize(sizeof(OwnedSamples)))
>     return view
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

> **Text and bytes.** The string initializes a writable, NUL-terminated byte array. `b"0"` supplies the ASCII digit zero. Iterating over checkpoint keys and values lets the demo check each sample and write its two decimal digits into the buffer. [main.at](examples/point-demo/src/main.at#L96-L100)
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

> **C callbacks.** C’s sort routine passes two `Void@` addresses. `I64@(left)` casts the first address to a read-only sample pointer, and the final `@` reads the integer. The comparator returns zero for equal values. [main.at](examples/point-demo/src/main.at#L23-L27)
>
> ```julia
> compareReadings := (left: Void@, right: Void@): CInt =>
>     a := I64@(left)@
>     b := I64@(right)@
>     if a < b: return -1
>     return 1 if a > b else 0
> ```

> **Element sizes.** `sizeof(I64)` supplies `qsort` with the width of each element in bytes. The C library reorders the samples in place using the At comparator, so the middle element is the median. [main.at](examples/point-demo/src/main.at#L102-L103)
>
> ```julia
> stdlib.qsort(samples, CSize(sampleCount), CSize(sizeof(I64)), compareReadings)
> median := samples[sampleCount / 2]
> ```

> **File I/O.** `stdio.FILE` names C’s opaque stream type. The `x` in `"wbx"` requests exclusive creation, preserving the first failure report. The function checks both the byte count and the result of closing the stream. [trace.at](examples/point-demo/src/trace.at#L101-L106)
>
> ```julia
> saveReadings := (path: CChar@, data: U8@, count: CSize): Bool =>
>     if file := stdio.fopen(path, "wbx"):
>         written := stdio.fwrite(data, 1, count, file)
>         closed := stdio.fclose(file)
>         return written == count and closed == 0
>     return false
> ```

> **Check an anonymous structure.** The caller gives `allPassed` two named Boolean fields. At specializes the function for that structure and expands the `fieldsof` loop once per field. The first failed check returns immediately. [main.at](examples/point-demo/src/main.at#L138-L142)
>
> ```julia
> allPassed := (checks: Structure): Bool =>
>     for passed in fieldsof(checks):
>         unless passed:
>             return false
>     return true
> ```

> **Report a failed route.** The caller supplies the compile-time `Type` argument with `typeof(route)`. The reporter uses `nameof(T)` to print the route’s type alongside its readings. [main.at](examples/point-demo/src/main.at#L133-L134)
>
> ```julia
> reportFailure := (T: Type, readings: U8@, status: I64): Bool =>
>     text.print("%s readings %s, failure %d\n", [nameof(T), readings, status], 3)
> ```

> **Exit status.** On failure the demo reports the first problem and tries to save the readings. The final `if` supplies the exit code, so the success path needs an explicit `else: 0`. [main.at](examples/point-demo/src/main.at#L144-L151)
>
> ```julia
> if not allPassed({route = routeOK, samples = samplesOK}):
>     status := firstFailure(routeOK, samplesOK)
>     RouteType := typeof(route)
>     reportFailure(RouteType, readings, status)
>     if trace.saveReadings("route-failure.txt", readings, CSize(sizeof(readings) - 1)): text.write("saved route-failure.txt\n")
>     else: trace.showSavedReadings("route-failure.txt")
>     status
> else: 0
> ```

</details>

## compiler

### See what broke when you change a type

Say you add `Paused` to an enum that used to contain only `Ready` and `Done`. A C `switch` can legally omit the new case. When an At `match` lists the original two, the compiler names the missing case and points to the expression you need to update.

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

The array check applies when the compiler can work out the index. It covers slices and the initial values of module storage too. Runtime indices still use C’s unchecked indexing rules.

### Make a C failure visible to every caller

`stdio.putchar` reports failure with C’s `EOF` sentinel. Check it once in an At wrapper and every caller gets a checked exception carrying the byte that failed. The Rust-style `?` shows exactly where that failure can escape.

```julia
import * as stdio from "stdio"

struct WriteFailed: byte: U8

writeByte := (byte: U8): CInt throws WriteFailed =>
    result := stdio.putchar(byte)
    if result == stdio.EOF: throw WriteFailed{byte}
    return result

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
./build/atc examples/point-demo/src/main.at --exception-slots 4 -o build/route
```

If a throw or panic exhausts the pool, the program reports its source location and stops. A program that needs no exception storage gets no pool. Set `--exception-slots 0` to make that a build requirement, including for imported code. `ap build` accepts the same flag.

### Build for debugging or release

Both `atc` and `ap build` default to a debug build (`-O0 -g`) so you can step through your program. Use `--release` for an optimized executable (`-O2 -g0`). From the repository root, build the same line counter both ways.

```sh
./build/atc --debug examples/count-lines/main.at --emit-c -o build/lines
./build/atc --release examples/count-lines/main.at -o build/lines-fast
```

`--emit-c` works with either profile. Open `build/lines.c` to inspect the code or compile it with `cc -std=c11 -Os build/lines.c -o build/lines-small` to optimize for size. Its `#line` directives carry the original At filenames and line numbers into C compiler diagnostics. Set `CC=clang` to select Clang for the At driver, or pass `--link-object path/to/library.a` to link an existing native library. If an At build fails, the last successful executable stays in place.

### Compile one file at a time

For a program where `main.at` imports `"./geometry"`, compile each file once and link the objects.

```sh
atc -c geometry.at
atc -c main.at
atc geometry.o main.o -o draw
```

The first command writes `geometry.o` and a generated interface, `geometry.ati`. If you change a function body and the interface stays the same, rebuild just `geometry.o` and relink. The [manual](manual.md#compile-and-link-separately) covers interface lookup and when to rebuild callers.

### Test one file

`atc --test` builds the tests in one file into a program of their own. `ap test` does this for a whole package.

```sh
atc --test math.at
./math-test --list   # Print the test names.
./math-test 1        # Run the first test.
./math-test          # Run them all, stopping at the first failure.
```

## Explore At

- Build a Unix-style filter that counts lines from standard input. [count-lines source](examples/count-lines/main.at)
- Follow a route through structures, callbacks, and checked exceptions in the [point demo guide](examples/point-demo/README.md).
- Explore the decisions behind At’s pointers, enums, and exception contracts. [Language design](DESIGN.md)
