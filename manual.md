# At programming manual

At is a statically typed language with explicit memory management. Its compiler is written in C and translates `.at` source to C11. See the [language design](DESIGN.md).

[VS Code and Visual Studio setup](editors/vscode/README.md) · [GitHub highlighting](https://github.com/phiblade/at-chrome)

**Getting started** · [Build the compiler](#build-the-compiler) · [Compile a program](#compile-a-program) · [Compile and link separately](#compile-and-link-separately) · [Write tests](#write-tests) · [Build a package](#build-a-local-package) · [Format source](#format-at-source-with-pat)

**Language guide** · [Functions and bindings](#function-and-expression-basics) · [Idiomatic At](#idiomatic-at) · [Allocation](#allocate-resize-and-release-storage) · [Generics](#generic-functions) · [Closures](#pass-a-function) · [Exceptions](#propagate-or-handle-exceptions-and-panics) · [Conditions](#choose-a-value-with-if-or-unless) · [Loops](#repeat-with-while-and-do) · [Break and continue](#leave-a-loop-or-skip-an-iteration) · [Arrays](#index-and-iterate-over-a-local-array) · [Slices](#pass-an-array-with-its-count) · [Variadic functions](#accept-any-number-of-arguments) · [Imports](#import-a-file-or-directory-module) · [C bindings](#call-c-from-at) · [`printf`](#call-a-variadic-c-function)

## Build the compiler

On a POSIX host, build with Meson, Ninja, and a C11 compiler. The integration tests use Python 3.

```sh
meson setup build
meson compile -C build
export PATH="$PWD/build:$PATH"
atc --help
meson test -C build
```

The test suite includes a short, reproducible compiler stress run. For a longer run, choose a starting seed, a seed count, and module graph sizes. The runner checks computed results and side effects in debug and release builds, and checks the diagnostics on invalid source. To repeat a failing seed, pass its printed number with `--seed` and use `--seeds 1`.

```sh
python3 tools/stress-compiler.py build/atc --seed 20261206 --seeds 128 --modules 16 64 256 512 1024
```

The point demo is the runnable tour of implemented At syntax. The test suite builds it both as a single program and as six separately compiled objects. [Point demo source guide and run instructions](examples/point-demo/README.md)

The count-lines example counts newline bytes on standard input, like `wc -l`. It writes the count to standard output and reports read or write errors on standard error. [Example source](examples/count-lines/main.at)

```sh
./build/atc examples/count-lines/main.at -o build/count-lines
printf 'one\ntwo\nthree' | ./build/count-lines  # prints 2
```

## Format At source with pat

The same build produces `pat`. Run it in a project to format its At files in place, or give it files and directories. In check mode it prints the paths that need formatting and exits with a nonzero status.

```sh
pat src tests
pat --check src tests
pat --vertical-params 8 --vertical-exceptions 16 src
```

Parameters, declared exceptions, selected imports, and union type aliases use the same three layouts. A declaration that fits in 100 columns stays on one line. Wrapped lists of up to 16 items use one item per line. Longer lists pack whole items into rows up to column 100. Continuation rows indent one level (four spaces) beyond the declaration.

A wrapped path import puts the names one indent below `import` and aligns `from` with `import`. A wrapped union keeps the first alternative beside `=`, preserves declaration order, and puts `|` at the end of each continued row. When a callable signature needs to wrap, Pat breaks the longer list first if either list would suffice. The closing parameter parenthesis aligns with the declaration. A wrapped exception list ends before a standalone `=>` aligned with the declaration; the body starts one level in.

Pat groups quoted paths by origin. Bundled modules come first, followed by packages, parent paths and local paths. Pat sorts paths and selected names within each group, keeping `* as name` first.

Pat groups legacy imports by origin: compiler aliases first, project-root paths second, and relative paths last. It separates the groups with a blank line and alphabetizes the module paths within each group, ignoring case and the origin prefix. It sorts selected names by their original spelling and keeps aliases with their names. For example, `import @flecs: World as W, Entity` becomes `import @flecs: Entity, World as W`. Imports of the same path retain their relative order.

A standalone comment immediately above an import keeps that import in place. An end-of-line comment travels with its import. Comments and blank lines inside a selection or union alias preserve its grouping.

Pat uses [single-arm shorthands](#single-arm-shorthands) for a lone wildcard or cleanup handler. It leaves typed handlers and multiple arms in their expanded form.

Pat puts panics first in a `throws` clause and alphabetizes each group by its written, qualified name, ignoring case. For example, `throws MissingFile, io.Fault!, BadState!` becomes `throws BadState!, io.Fault!, MissingFile`. A comment inside the list preserves the author's ordering so it stays with the entry it describes.

Set the limits independently with `--vertical-params N`, `--vertical-exceptions N`, `--vertical-imports N`, and `--vertical-alternatives N`. A limit of zero packs every wrapped list of that kind. The same flags apply in check mode.

Pat spaces ordinary expressions and expands simple inline control-flow bodies. When a call needs to wrap, a single continuation aligns with the first argument. Longer calls indent one level and put the closing parenthesis on its own line. Struct literals that exceed 100 columns wrap after `{`, with one field per line and the closing brace aligned with the statement. Existing statement indentation, comments, multiline data tables, and exception-handler layouts guide what it preserves. Types, imports, and control-flow choices belong to the author. Directory traversal skips hidden entries, `bin`, `build`, and symbolic links.

## Compile a program

Save this program as `main.at`.

```text
distanceSquared := (x: I64, y: I64): I64 =>
	xx := x * x
	yy := y * y
	return xx + yy

answer := distanceSquared(3, 4)
answer
```

From that directory, run the compiler built above (shown here as `atc` on your path).

```sh
atc
./main
echo $?    # 25
```

`atc -o hello` names the executable `hello`. An explicit input path works too, as in `atc src/main.at -o hello`. Add `--emit-c` to keep the generated C beside the executable as `hello.c`. The driver invokes `cc` by default. Set `CC` to a compiler executable such as `clang` to select another.

`atc` and `ap build` default to `-O0 -g` for debugging. Select `--debug` explicitly or use `--release` for `-O2 -g0`. An explicit profile takes precedence over optimization and debug flags in dependency `pkg-config` Cflags. The profile applies to the program you build. For example, use `atc --release -o hello` for a standalone executable or `ap build --release` for a package’s `bin/main`.

On macOS, a debug build that compiles and links in one step also writes `OUTPUT.dSYM`, such as `hello.dSYM`. Keep it beside the executable so a debugger can find `.at` source lines. The next successful build replaces it, and a release build removes it. When you link separately compiled objects, the debug information stays in the `.o` files.

The compiler also accepts a package graph on the command line. Each `--package ID DIR` names a source directory. The first package owns the input file. Each `--dep OWNER NAME TARGET` lets the owner import from `"NAME"`. Pass native compiler and linker arguments individually with `--cc-arg` and `--link-arg`.

```sh
atc game/src/main.at --package game game/src --package physics physics/src \
  --dep game physics physics --cc-arg -I/opt/physics/include --link-arg -lphysics
```

Use `--module-dir game systems game/src/systems` to give a directory a name inside `game`. For example, `import install from "systems/operations"` selects `operations.at` or `operations/root.at` inside that directory. The short path `"systems"` selects its own `root.at`. With `--dep-dir app short lib lib/src/nested`, the files keep the identity and dependencies of `lib` when imported through `"short"` in `app`.

Use `--module-file game GameTypes game/src/types/gameTypes.at` to make `"GameTypes"` select one file. `--dep-file app short lib lib/src/nested/types.at` does the same inside a declared dependency. The file must be inside its owning package's source root and cannot be `main.at`. All paths to the same module share its types, functions and storage.

### Compile and link separately

Put the `distanceSquared` definition above in `geometry.at`. In `main.at`, write just the import and the call.

```at
import distanceSquared from "./geometry"
distanceSquared(3, 4)
```

```sh
atc -c geometry.at
atc -c main.at
atc geometry.o main.o -o distance
./distance
echo $?  # 25
```

Each `-c` command sends one translation unit to the C compiler. Only `main.at` defines the entry point. Library files produce an object and an At interface next to it. For instance, `-o build/geometry.o` also writes `build/geometry.ati`. Add `--emit-c` to keep `build/geometry.o.c`. Use the desired optimization profile and native include flags when compiling each object. Put native archives and `--link-arg` options on the final command in link order.

Use explicit [path imports](#import-a-file-or-directory-module) with `-c`. The compiler looks for a generated `.ati` at the imported path first. If none exists it reads the `.at` source for declarations. This also lets either side of a declaration cycle compile first. A relative path starts at the importing file, so keep relative interface paths intact when moving a library. To select `build/geometry.ati` from another directory, use `import distanceSquared from "geometry"` with `-I build`. Ordinary `atc main.at` builds read source files and ignore interfaces.

The interface records inferred results, contracts and declarations. It can contain source, including generic definitions, initializers and functions used for specialization. A module initializer that evaluates a function at compile time needs the body in its unit or in the imported interface. The entry object owns the exception pool. Set `--exception-slots` when compiling `main.at`.

Build dependencies first after an edit. If an ordinary body changes and its interface stays identical, relink the new object with existing callers. Recompile dependents when an interface changes, including transitive changes to layouts, constants or specializations. The linker cannot check At type compatibility. Use the same compiler version and target ABI for all objects. For standalone source builds, moving the source changes its symbol identity. Configured packages use the package ID and path within the package, so keep IDs consistent across commands.

## Write tests

A `test` block names a check and holds the code that runs it. Put it at the top level of any file, next to the code it covers.

```text
add := (a: I64, b: I64) => a + b

test "adds two numbers":
    assert add(2, 3) == 5
```

Run `ap test` in a package to find and run every test, or build the tests in one file yourself.

```sh
atc --test math.at
./math-test
```

`assert` stops the test when its condition is false. It reports the line and the condition, and a comparison also shows both values.

```text
math.at:4: assertion failed: add(2, 3) == 6
  left: 5
  right: 6
```

A test passes when it reaches its end. It can call `read()?` or `read()!` without declaring a contract, and an uncaught failure fails the test. Share setup through ordinary functions, and use a `*:` handler for cleanup. A test cannot read the locals of `main.at`, only declarations.

Ordinary builds check the types in an `assert` and then leave it out in every profile, so its condition is never evaluated and cannot assign. They skip the contents of `test` blocks apart from their syntax. A test build also checks assertions in the functions that a test calls.

The program built by `--test` runs the tests in order and stops at the first failure. Pass `--list` to print their names, or a number to run one of them. `--test` accepts the same package, profile and native options as an ordinary build. Tests in imported files belong to those files and do not run.

## Build a local package

Install [the At package manager](https://github.com/phiblade/ap) and put `atc` and `ap` on your path, then run `ap build` in the directory containing `ap.yml`. It compiles the source root's `main.at`, creates `bin/` if needed, and writes `bin/main`. Start in the repository root to run the point demo.

```sh
cd examples/point-demo
ap build
./bin/main
```

A package can depend on another local package by naming the directory containing its manifest. Paths are relative to the manifest that declares them. The source directory defaults to `src`.

```yaml
name: calculator
dependencies:
  arithmetic:
    path: ../arithmetic
    as: arith
```

If `../arithmetic/src/root.at` defines `answer := () => 42`, write `import * as arith from "arith"` and call `arith.answer()`. The optional `as` in the manifest sets the dependency alias. For a submodule, write `import add from "arith/ops"` and call `add(2, 3)`. Direct submodule imports also work in packages that omit `root.at`.

Use `aliases` to give a file or directory a shorter import path. For example, append this block to the calculator manifest if `src/settings.at` belongs to the calculator and `ops.at` belongs to the arithmetic package.

```yaml
aliases:
  operations: {from: arith, subpath: ops.at}
  settings: ./src/settings.at
```

`import add from "operations"` now selects the same declaration as `import add from "arith/ops"`. The `subpath` starts at the named package’s source root. The local path for `import limit from "settings"` starts at the manifest directory. Neither alias adds another checkout.

A top-level `as: game` in the manifest also makes the package's own source root available as `"game"`. From any file in that package, `import Position from "game/components"` selects the declaration in the components module. The compiler spelling is `--package ID DIR --as NAME`. Each package chooses its own dependency names and internal alias.

With the At package manager on your path, `ap init hello` creates a runnable project. In that project, `ap add phiblade/flecs-at` adds the GitHub repository and makes its package available through `import * as flecs from "flecs"`. The dependency can also be written directly in `ap.yml`.

```yaml
dependencies:
  flecs: phiblade/flecs-at
```

Commit `ap.yml` and `ap.lock`. Run `ap install` on a fresh checkout to restore each pinned commit into `.ap-packages/`, then run `ap build`. Use `ap build --verbose` to print the compiler command. Set `AT` to choose a particular compiler executable. The builder reads the installed files offline. Older packages with an `at.yml` can be built by `ap`. Rename it to `ap.yml` to edit dependencies with `ap add`. Native SDKs still come from your system through pkg-config.

A binding package can list the native libraries it needs under `pkg-config`. An SDL binding could use the following manifest.

```yaml
name: at-sdl
pkg-config:
  - sdl3
```

The binding's `.at` files declare the functions. When a game depends on the binding, `ap build` inherits `sdl3` and uses the compiler and linker flags from the installed `sdl3.pc`. Each list entry is a module name. Set `PKG_CONFIG_PATH` to locate metadata outside the default search paths, or `PKG_CONFIG` to select a different pkg-config executable.

The generated Flecs package uses the same mechanism. Its headless example registers components and a movement system entirely in At. [Flecs binding](bindings/flecs/README.md) · [Movement example](examples/flecs-move/src/main.at)

## Function and expression basics

A single expression supplies its value directly. You can omit both `return` and the result type, even when the expression spans several lines. A `match` with one expression per arm qualifies.

```at
square := (n: I64) => n * n

distanceSquared := (x: I64, y: I64): I64 =>
    xx := square(x)
    yy := square(y)
    return xx + yy
```

With multiple statements, declare the result type and use `return` on every successful path. An early `return` also rules out an implicit result on the remaining paths. You can return a whole expression with `return match …` or `return if …`, or write `return` in each branch. These rules apply to named functions, lambdas and inline arm lambdas.

Always write `: Void` for a function that runs for its effects, even with a single expression. It discards any value the expression produces. A `Void` body can fall through or exit early with a bare `return`.

```at
import * as stdio from "stdio"

log := (message: CChar@): Void => stdio.puts(message)
```

Bind a lambda with `name := (parameters) => body`. File-scope functions have unique names and positional parameters. A last parameter written `values: I64...` [collects any number of arguments](#accept-any-number-of-arguments). Calls can appear before function declarations. A fallible `Void` function uses the same exception contracts and call suffixes as a value-returning function. A callback passed to a native function that expects an ordinary C callback must handle its failures before returning.

Function bodies and the entry file execute statements in source order. `name := expr` and `name: I64 := expr` create a read-only local after evaluating the initializer. `name: ~I64 := expr` creates writable storage. Parameters can also be writable. A local becomes visible to later statements in the same body. Use newlines or separate statements on one line with `;`. An inline function body extends to the end of its logical line.

Every variable needs an initializer, including writable variables. You can update writable fields individually. Assigning a whole structure with `=` is an error.

In a function or the entry file, use `?name` to defer a local initializer until an input is available. Bind the input once with `name = expression`. The result can stay read-only even when different branches supply the input.

```at
offset: ~I64 := 10
total: I64 := ?left + ?right + offset
left = 2
offset = 20
right = 3  # total becomes 25 here
```

The last input triggers the whole initializer immediately. Multiple initializers waiting on that input run in declaration order. A nested block can bind an outer placeholder. Each path must resolve the initializer before leaving its scope, even if the result is unused. A loop can supply an outer input only when the compiler can prove it runs exactly once. Reading or taking the address of a pending value is an error.

The prefix in `?input` marks a placeholder. The suffix in `read()?` propagates a checked exception.

Expressions support integer and floating-point literals, parameters, locals, calls, parentheses, unary signs, and the arithmetic operators `+`, `-`, `*`, `/`, and `%`. Blank lines and `#` comments are allowed.

Write integers in decimal, hexadecimal (`0x2A`), binary (`0b101010`), or octal (`0o52`). All three examples equal `42`. A leading zero alone keeps the number decimal, so `052` equals `52`.

Integer masks use `&` (AND), `|` (OR), `^` (XOR), and prefix `!` (complement). Complement keeps the operand's width, so `!U8(0)` gives `255`. Bitwise operators follow C precedence. Parenthesize a mask test as in `(flags & mask) == mask`.

```text
flags: ~U8 := 0
flags |= 3          # Set bits 0 and 1.
flags ^= 1          # Toggle bit 0 off.
flags &= !U8(2)     # Clear bit 1.
```

Shifts keep the left operand's width. `U8(1) << 7` gives `U8(128)`, and `-3 << 1` gives `-6`. The count must be nonnegative and smaller than the width. The compiler checks counts it can determine at compile time. Use `<<=` and `>>=` to shift a writable value in place.

Where a `U8` is expected, integer literals from 0 through 255 are accepted. For example, `buffer: ~U8[] := [0, 65, 0xff]` stores three bytes, and `buffer[0] = 10` updates the first. An unannotated `n := 65` infers `I64`. A byte can widen to `I64`.

At supports signed and unsigned integers of 8, 16, 32, and 64 bits. A declaration such as `n: U64 := 18446744073709551615` accepts the full unsigned 64-bit range. In a C binding, `U32` maps to `uint32_t` and `CUInt` maps to `unsigned int`. These have distinct At type identities, even on targets where their widths agree.

Use `Type(value)` to convert between integer and floating-point types, including native types, C ABI types, and aliases. For example, `Double(blocks) * 0.5` converts an integer block count to miles. An ordinal supplies its integer value.

Float-to-integer casts truncate toward zero, so `U8(255.9)` gives `255`. The compiler rejects known NaN, infinity, and values outside the integer range after truncation, including `U8(-1.0)`. Dynamic casts use C11's unchecked conversion. Integer-to-integer casts retain C's unsigned wrapping, so `U8(-1)` gives `255`.

Write `c"猫"` or `c"\u{732B}"` for a `Rune`. Both spellings denote the same Unicode scalar and match the same pattern. `U32(c"猫")` gives its code point, `0x732B`.

Byte literals have type `U8` on their own. Write `b"A"` for ASCII 65, `b"\n"` for a line feed, and `b"\xFF"` for 255. Each literal must decode to exactly one byte.

```text
input := [b"A", b"\n", b"B", b"\n"]
lines: ~I64 := 0
for byte in input:
	lines += match byte:
		b"\n": 1
		_: 0
lines  # 2
```

A `return` exits the nearest function or lambda. A plain `match` or exception handler arm shares the enclosing function. An arm written as a lambda has its own return destination. Assignments cannot supply a function result. To update and return `n`, write `n += 1` followed by `return n`. A writable `I64` also supports `+=`, `-=`, `*=`, `/=`, and `%=`. Each compound assignment evaluates its target once.

At evaluates the return value before running any enclosing `*:` clauses, from the innermost out. A cleanup failure propagates. A return inside cleanup can replace a pending successful result. An exception already propagating stays primary.

In `main.at`, the final statement supplies the exit status if it produces a value. An empty entry file or one whose last executable statement is a declaration or a loop gives status zero. Exit status must fit a C `int`. The compiler checks literal arithmetic at compile time and the executable checks other results before conversion.

## Idiomatic At

### Put the type on the binding

Let At infer the type when it's clear from the expression. To make a binding's type explicit, write `name: Type := value`.

```at
size := sdl.renderOutputSize(renderer)?
width: Int := size.width
height: Int := size.height
```

The renderer reports both dimensions as `CInt`, which At currently treats as `Int`. Writing `width := Int(size.width)` suggests a conversion where none is needed.

Use `Type(expression)` for an actual conversion. Here `math.fmaxf` clamps negative coordinates to zero, then `Int(...)` drops the fractional part to give an integer pixel bound.

```at
left := Int(math.fmaxf(0, p.x - w))
```

`math.fmaxf` returns `CFloat`. The compiler rejects `left: Int := math.fmaxf(0, p.x - w)` because a type annotation alone cannot convert a floating-point value to an integer.

### Use `SCREAMING_SNAKE_CASE` for named constants

Use uppercase letters and underscores for fixed values such as mathematical constants, unit scales, limits and configuration defaults.

```at
TAU: Float := 6.28318530718
PIXELS_PER_METER: Float := 32
MAX_SHAPES: Int := 8
```

Ordinary locals use lower camel case even though bindings are read-only by default. For example, `WINDOW_WIDTH` sets the initial window width, while `width` above holds the actual width reported by the renderer.

## Allocate, resize, and release storage

Use `stdlib.alloc<T>(count)` to allocate uninitialized storage for an `I64`
count of elements. It returns a writable `~T@`, or null for a nonpositive count,
a byte count that cannot fit in `CSize`, or allocation failure. Check the result
before writing. Release the base pointer once with `stdlib.free`.
For a byte count, use `stdlib.malloc(bytes)` directly. Both forms use the C
allocator, and `stdlib.free(0)` is a no-op.

```text
import * as stdlib from "stdlib"

p := stdlib.alloc<I64>(1)
if p:
    @p = 42
    stdlib.free(p)
0
```

`realloc(p, count)` resizes a heap allocation to hold `count` elements of the pointee type. A typed null pointer starts a new allocation. Growth preserves existing elements and leaves the extra storage uninitialized. Shrinking keeps the first `count` elements. On success, use the returned pointer and discard all aliases into the old allocation. A nonpositive count, size overflow, or allocator failure returns `0` and leaves the original allocation live.

```text
import * as stdlib from "stdlib"

data: ~I64~@ := stdlib.alloc<I64>(1)
if data != 0:
	@data = 42
	grown := realloc(data, 2)
	if grown != 0:
		data = grown
		data[1] = data[0] + 1
stdlib.free(data)
0
```

`nameof(Velocity)` produces the static, NUL-terminated string `"Velocity"` in every build. It accepts a named type, including a qualified name such as `motion.Velocity`. Import renames preserve the original declaration name. A type alias introduces its own name, so after `alias Speed = Velocity`, `nameof(Speed)` produces `"Speed"`. The result works anywhere a string literal does, including a `CChar@` field in a C binding.

An alias can also give a named function or module binding another name. For example, after `import * as driver from "./driver"`, `alias run = driver.compile` names the same function. An alias to module storage refers to the original storage, including its mutability. Aliases do not run expressions or allocate storage.

`alignof(T)` gives the target C11 alignment of a complete type in bytes as an `I64`.

`sizeof(T)` and `sizeof(value)` return an `I64` byte count using the target C layout. An expression operand is type-checked and never evaluated. For `grid: I64[2][3]`, `sizeof(grid)` is 48 and `sizeof(grid[0])` is 24. For a pointer `p`, `sizeof(p)` gives the pointer size and `sizeof(@p)` gives the pointee size, even when `p` is null. The At constant evaluator can use target-independent sizes such as `sizeof(I64[3])` in array bounds. Sizes that depend on the target ABI, including structure padding, are resolved by the C backend.

## Generic functions

Write a type parameter between the function name and its value parameters. The
type is in scope throughout the signature and body. The compiler emits an
ordinary C function for each concrete specialization. Generic type arguments
are erased before runtime.

```text
struct Pair: x: I64; y: I64
identity := <T>(value: T): T => value
bytes := <T>() => sizeof(T)

number := identity(42)        # infer T as I64 from the value parameter
pairBytes := bytes<Pair>()    # specify T when no value parameter reveals it
```

A direct call can supply the first few type arguments and let the compiler
infer the rest. At looks at value types, pointer layers and the parameters and
result of an inline callback signature. Each occurrence of an inferred type
parameter must agree. For example, both calls below infer `R` as `I64`.

```text
apply := <T, R>(value: T, transform: (T): R): R => transform(value)
twice := (n: I64) => n * 2

n := apply(10, twice)
apply<I64>(n, (x: I64) => x + 22)  # 42
```

A parameter such as `visit: (~T@, S@): Void` can supply both types by itself.
Passing a function that takes `~Star@` and `Screen@` infers `Star` and `Screen`.
A callback taking `~Screen@` would require write access to a read-only input,
so the call fails to compile. The callback's parameter types, result and
`throws` contract must match the specialized signature. A direct At call can
also take a closure with that signature and preserve its captured values.

When a type parameter supplies the whole callback type, a bare `!` lets one
helper call both fallible and infallible callbacks. For an infallible
specialization, At emits the same call as if you had omitted the `!`.

```text
struct Missing: id: I64
lookup := <F>(read: F, id: I64): I64 throws Missing => read(id)!
local := (id: I64) => id
remote := (id: I64): I64 throws Missing => throw Missing{id}

a := lookup(local, 40)?
b := lookup(remote, 2) ?: Missing: (e: Missing) => e.id
a + b
```

Both calls to `lookup` use its declared contract. With a fixed signature
such as `read: (I64): I64`, At rejects `read(id)!`. Propagating with `?`
and attaching a handler block both require a fallible call.

Supply types explicitly when inference has no evidence, including types used
only in a union or a `throws` list. A function reference or a call using
`..` expansion needs all its type arguments. A type argument may be a query
such as `identity<typeof(update)>`. At checks the expression inside `typeof`
without evaluating it.

To use `identity` as a callback, choose the concrete type when assigning it.

```text
identity := <T>(value: T): T => value
alias Transform = (I64): I64
asTransform: Transform := identity<I64>
asTransform(42)
```

An unspecialized generic function is not a function pointer. Generic aliases
are not part of this feature.

## Pass a type as an argument

A named At function can take a type as a positional argument. Declare the parameter as `Type`. The caller can supply a built-in, a user-defined type, a type alias, or another `Type` parameter. A compound type such as `I64[3]` also works for layout queries. Give it a named alias when using `nameof(T)`.

```text
struct Component: name: CChar@; size: I64; alignment: I64
component := (T: Type): Component => {nameof(T), sizeof(T), alignof(T)}
struct Velocity: x: Float; y: Float
velocity := component(Velocity)
```

At checks the specialized body with the caller’s concrete type. The `Type` argument has no runtime storage or C ABI. Repeated calls with the same types and declared names reuse a specialization. Distinct type aliases can have identical layouts and different `nameof` results.

Use direct calls for these functions. Unlike generic functions, the `Type` value is passed explicitly in the ordinary argument list, even though it disappears from the generated C signature.

An inferred return type can still depend on the type argument. For example,
`heap := (T: Type) => ~T@(stdlib.malloc(CSize(sizeof(T))))` takes a type as an ordinary argument, so the call is `heap(I64)`. The [typed allocator example](examples/typed-allocators) uses the generic spelling `heap<I64>()` for the same operation.

### Inspect values and structure fields

`typeof(expression)` yields the static type. At checks the expression without executing it. A read-only local can hold the result, as in `T := typeof(point)` or `T: Type := Point`. Use the local in a type annotation, pass it to a type parameter, or compare types with `==` and `!=`. A type alias compares equal to its underlying type. Passing the alias by name preserves its spelling for `nameof`. Taking the type of a value gives its resolved type.

```text
fieldBytes := (values: Structure): I64 =>
    total: ~I64 := 0
    for value in fieldsof(values):
        total += sizeof(typeof(value))
    return total

sample := {distance = I64(12), tag = U8(3)}
fieldBytes(sample)  # 9, excluding structure padding
```

A nonempty brace literal with no expected type infers each field using the same rules as a local binding. Use either labels or positional values. Identical ordered labels and types share a shape. A named structure keeps its own type, even with identical fields. An empty literal `{}` needs a contextual type.

A named function with a `Structure` parameter accepts either kind and specializes once per concrete structure type. The C function receives the ordinary structure value. A `fieldsof` loop evaluates its source once and expands its body once per direct field, in declaration order. Each iteration refers to the field's storage with its own type and write permissions. Nested structures are single fields. A temporary source lives through the loop.

Use `for i, value in fieldsof(record)` to get the field position too. Each
copy of the loop body gets a read-only `I64` index starting at zero.

### Build arguments from a callback

`paramsof(f)` gives the positional structure type for the inputs of a callable
value or type. At checks the operand without running it. You can fill the
fields in order, then pass the entire structure with `..`.

```text
callWith := <F>(visit: F, values: I64@): I64 =>
    Args := paramsof(visit)
    args: ~Args := {}
    for i, arg in fieldsof(args):
        arg = values[i]
    return visit(..args)

subtract := (a: I64, b: I64) => a - b
callWith(subtract, [45, 3])  # 42
```

Here the caller must supply enough values for the callback. The compiler
checks each assignment, so this helper accepts callbacks whose arguments can
all receive an `I64`. A zero-argument callback gets zero iterations and an
empty argument list.

The input types, their order and their pointer permissions determine the
structure type. Repeated types occupy separate positions. Parameter names,
captures, result and `throws` stay with the callable. The call still checks
its result and exception contract.

Declare the argument storage with `~` to fill its fields. Reassigning a
pointer slot preserves the original access to its pointee. For example,
a `Position@` slot can hold a different address, but writes through that
address require a `~Position@` parameter. The usual initializer rules apply.
You can also supply all arguments positionally, as in `args: Args := {45, 3}`.

The [Flecs example](examples/flecs-move/src/main.at) uses `typeof(column)` to
cast each column once per batch, then calls the same closure for every row.

## Pass a function

A callable type lists its positional parameter types, followed by `:` and its result type. A named function supplies its address when used as a value.

```text
alias Transform = (I64): I64

twice := (f: Transform, x: I64): I64 => f(f(x))
increment := (x: I64) => x + 1

step := increment
twice(step, 40)  # 42
```

A lambda takes typed parameters. Write a single expression after `=>`, or start an indented body on the next line. A single expression can supply the result type. With several statements, declare the result type and return the value explicitly. To declare it, place `: Type` before the arrow, as in `(dx: I64, dy: I64): geo.Offset => {dx, dy}`. Each call has its own locals. The body can use file-level declarations and imports. Referencing an enclosing local or parameter captures its value when the lambda is evaluated. Captures are read-only. Capturing a pointer copies its address and preserves the pointee permissions. The owner of the pointee determines how long that address is valid.

```text
twice((x: I64) => x + 1, 40)  # 42

advance: Transform := (x: I64): I64 =>
	doubled := x * 2
	return doubled + 1
advance(20)  # 41
```

A factory can return a closure by value. Each call to `adder` below produces an independent snapshot. A direct call to an At function accepts a closure through a matching callable parameter.

```text
adder := (n: I64): Transform => (x: I64) => x + n
five := adder(5)
ten := adder(10)
twice(five, 32)  # 42
ten(32)          # 42
```

The compiler stores the captures inline and shares the generated function across instances of each literal. A local or result annotation can supply the signature when the compiler can determine a single concrete capture layout. Fields declared with only a callable signature and dynamically selected receiver functions use function pointers.

A native function can take a capturing lambda as a plain C callback. For example, suppose `buttons.bind` takes an item ID and a callback with the signature `(): Void`:

```text
items := [swordId, shieldId]
for item in items:
    buttons.bind(item, (): Void => selectItem(item))
```

If this loop runs once, At generates two C wrappers. Each registration stores a copy of its captures in a separate static slot, so C can invoke either wrapper after the loop or its enclosing function returns. A pointer capture still requires its pointee to live long enough for every callback that uses it.

At counts registrations across direct calls and nested loops with known bounds. It assumes C may retain every registration. With `atc -c`, the compiler keeps the bodies of functions on the registration path in their `.ati` files. This works through intermediate libraries. When compiling `main.at`, At emits the registration functions locally and reserves the slots and C wrappers required by the callers. Two calls to the same function can share a callback implementation while keeping separate captures.

A runtime-sized loop, recursion or passing the registering function itself as a C function pointer can prevent At from proving a bound. At reports the call or function reference that loses the bound. If the native API accepts user data, a noncapturing callback with an explicitly owned context pointer also works for unbounded registrations.

The parameter and result types must match the signature exactly, including pointer write permissions. A function can have an inferred result. Use `module.name` to pass an imported function, and `~Transform` on a binding to allow reassignment. A nullable callback can be checked with `f != 0` before calling it.

## Propagate or handle exceptions and panics

Declare an ordinary structure for the payload. Named functions and lambdas list every failure that can escape after `throws`. Omitting the clause promises an empty failure set. A single-expression body can infer its result with either spelling. Use `?` to propagate a checked exception or `?:` to handle it.

```text
struct InvalidPort: value: I64

port := (n: I64): I64 throws InvalidPort =>
	if n < 1 or n > 65535: throw InvalidPort{n}
	return n

readPort := (n: I64) throws InvalidPort => port(n)?

chosen := readPort(70000) ?: InvalidPort: (err: InvalidPort) =>
	8080 if err.value > 65535 else 80
```

`readPort` declares `InvalidPort` and infers `I64` from the call to `port`. Include failures that can escape from arguments, unmatched handler cases, and cleanup. A failure recovered inside the body needs no entry. A wrapper outcome exposes the wrapper in the caller’s contract and preserves the original as its cause.

A callable type lists its failures explicitly. A function or lambda fits when the type lists every failure it declares, with the same kind. For example, `readPort` above fits `Reader` through its declared contract.

```text
alias Reader = (I64): I64 throws InvalidPort
readWith := (read: Reader, n: I64) throws InvalidPort => read(n)?
portNumber := readWith(readPort, 70000) ?: InvalidPort: 8080
```

A function that fails in fewer ways fits too. This one never fails.

```text
fixedPort := (n: I64): I64 => 8080
portNumber := readWith(fixedPort, 70000) ?: InvalidPort: 80  # 8080
```

`readWith` still has to handle or propagate everything `Reader` lists. A function that can fail in a way `Reader` omits is an error.

A callable stored in a field needs a local first: `f := config.read`, then `readWith(f, 70000)`. The compiler says so when it applies.

The same structure can describe a broken invariant. Raise it with `panic` and list it with a trailing `!` in an explicit clause. Every call to a function whose contract permits a panic uses `!` to propagate or `!:` to handle failures of either kind.

```text
configuredPort := (n: I64): I64 throws InvalidPort! =>
	port(n) ?: InvalidPort: InvalidPort((err) => {value = err.value})

startPort := (n: I64): I64 throws InvalidPort! => configuredPort(n)!

configured := startPort(70000) !: InvalidPort: 8080
```

A handler can supply the call's recovery value or select a wrapper listed in the enclosing callable's `throws` clause. `InvalidPort: ConfigError` wraps with default field values. `InvalidPort: ConfigError({line = lineNumber})` fills the fields from the surrounding scope. A mapper such as the one above can read the original payload. Each form preserves the original exception as the cause. Handle any failure from a helper inside the arm. Use wrapping to send a new failure to the caller.

A union of exception structures can name a set of failures in a contract and in a handler. In this example, a caller of `read` can catch either member individually. The configuration loader handles both the same way.

```text
alias ReadFailure = MissingFile | InvalidPort

read := (path: CChar@): Config throws ReadFailure =>
    parseConfig(readFile(path)?)?

readConfig := (path: CChar@): Config throws ConfigError =>
    read(path) ?: ReadFailure: ConfigError
```

Here `read` declares `throws ReadFailure`, equivalent to `throws MissingFile, InvalidPort`. A trailing `!` on the union declares every member as a panic. Each raised exception keeps its concrete type and payload. The same union handler can handle a call that only throws one member. A bound parameter has the declared union type.

For a one-off shared outcome, list the types in one arm. Leave a failure out of the handler to propagate it unchanged. Here `load` handles two failures and lets `ReadFailed` escape with its original payload.

```at
struct MissingFile: code: I64
struct EmptyFile: code: I64
struct ReadFailed: code: I64

read := (n: I64): I64 throws EmptyFile, MissingFile, ReadFailed =>
    if n == 0: throw MissingFile{n}
    if n == 1: throw EmptyFile{n}
    if n < 0: throw ReadFailed{n}
    return n

load := (n: I64): I64 throws ReadFailed =>
    read(n) ?: EmptyFile, MissingFile: 0

load(-42) ?: ReadFailed: (err) => -err.code  # 42
```

Each label must match at least one escaping failure. Different arms must cover disjoint sets of types.

Use `_:` for remaining eligible failures and an optional final `*:` for cleanup. Cleanup runs once on success, recovery, or propagation, including when a call argument fails. An argument panic skips an enclosing `?:` handler and still runs its cleanup. If cleanup also fails while a failure is escaping, the first failure stays primary.

### Single-arm shorthands

For a single wildcard or cleanup arm, put the label directly between the call suffix and the colon. The three characters stay together. Leave a space between the call and its handler.

| Shorthand | Expanded form | Behavior |
| --- | --- | --- |
| `read() ?_: 0` | `read() ?: _: 0` | Recover from any checked failure with `0`. |
| `read() !_: 0` | `read() !: _: 0` | Also recover from panics. |
| `read() ?*: close()` | `read() ?: *: close()` | Run cleanup on success or failure and propagate any failure. |
| `read() !*: close()` | `read() !: *: close()` | Also allow the call to panic and propagate the panic after cleanup. |

Use `!` when the callee can panic. A wildcard handles all eligible failures, including ones added to the contract later. Name the exception when only one failure should get the fallback.

Keep a longer body one level below the call. For example, the first call below always releases both resources. The second recovers from a missing configuration but still propagates other failures after closing the file.

```at
render(window, image) !*:
    destroyImage(image)
    closeWindow(window)

config := readConfig(file) ?:
    MissingConfig: defaults()
    *: close(file)
```

### Uncaught failures

When a failure reaches the entry point, At prints the primary failure, its causes and any cleanup failures to standard error and exits with failure. Each line can include a `message`, even when a wrapper has none. This works for checked exceptions and panics. Handling a failure suppresses automatic output.

```at
struct Error:
    operation: CChar@
    message: CChar@

start := (): Void throws Error =>
    throw Error{"init", "No available video device"}

start()?
0
```

Running this as `main.at` prints `main.at:6: uncaught Error: No available video device`. The reporter omits `operation` and all other fields. A missing, null, empty or unsupported `message` leaves just the location and type.

Keep a `CChar@` string valid through cleanup and reporting. If a library can overwrite its error text, copy it into a fixed buffer such as `message: ~CChar[256]` before cleanup. At stops at the first NUL or the end of the buffer. A percent sign prints literally.

The runtime provides 1024 static exception slots by default. Use `atc --exception-slots 4` or `ap build --exception-slots 4` to set a whole-program limit. A throw or panic takes one slot, propagation reuses it, wrapping takes one additional slot, and completing recovery releases the chain. Exhaustion reports the source location and terminates. Builds without an evaluated throw or panic omit the pool. Use `--exception-slots 0` to enforce that at compile time.

## Choose a value with `if` or `unless`

```text
portOrDefault := (port: I64): I64 =>
	if port < 1:
		8080
	else:
		port

portOrDefault(42)
```

A block condition can introduce a read-only local. In this example the lookup runs once. Both branches can read `id`, including when it is zero. The name goes out of scope after the conditional. The same syntax works with `unless`.

```text
if id := findPlayer(name):
    drawPlayer(id)
else:
    drawEmptySlot()
```

Only the selected branch runs. Each branch has its own locals, and its final expression supplies its value. The compact form is `8080 if port < 1 else port`. An `if` or `unless` needs an `else` wherever its result is used. This includes the final expression that sets the exit status of `main.at`. A statement used only for its effects can omit `else`.

`unless` runs its first branch when the whole condition is false. Both `unless hidden or paused: draw()` and `draw() unless hidden or paused` mean `if not (hidden or paused): draw()`. The `else` branch runs when the condition is true. For example, `port unless port < 1 else 8080` returns the configured port or its fallback.

Use `elif` to test another condition when the earlier ones did not hold. Align it with the `if` or `unless`. Only the first matching branch runs, and `elif` can introduce a local just as `if` can.

```text
grade := (score: I64): I64 =>
    if score >= 90: return 4
    elif score >= 80: return 3
    elif score >= 70:
        return 2
    else: return 0

grade(75) + 40
```

A guard can return early and let execution continue when the condition is false. A conditional inside `return` must supply a value either way.

```text
compare := (a: I64, b: I64): I64 =>
    if a < b: return -1
    return 1 if a > b else 0
```

The comparisons `==`, `!=`, `<`, `<=`, `>`, and `>=` produce a `Bool`. Conditions use the C scalar rule. Zero (including floating-point `-0.0`) and null pointers are false. Nonzero numbers, `true`, and non-null object or function pointers are true. For example, `if p := findPlayer(name):` tests the pointer and keeps its original type for use inside the branch. A `Bool` can widen to `I64` as zero or one. Without a destination type, branches with different result types infer a variant. An explicit result type can widen compatible values in each branch. For example, if `byte` is a `U8`, `n := byte if ok else 0` infers `U8 | I64`. Write `n: U8 := byte if ok else 0` to keep the result a byte.

```text
divides := (n: I64, d: I64): Bool =>
	d != 0 and n % d == 0
```

`divides(42, 0)` returns `false` before reaching the remainder operation. Both `and` and `or` evaluate the left operand once and return the selected operand, so `0 or 42` yields `42`. Comparisons bind more tightly than `not`, followed by `and` and then `or`. The expression `not n < 0` means `not (n < 0)` and produces a `Bool`.

## Choose a value with `match`

`match` evaluates its subject once and takes the first matching arm whose optional guard succeeds. An `if` guard requires a true condition and an `unless` guard requires a false one. Use `_:` for remaining values. An arm can give a value directly or run a lambda with zero arguments or with the subject as its argument.

```text
popDigit := (number: ~I64@): I64 =>
	match @number:
		0: 0
		_: (n: I64) => n % 10
		*: number[0] /= 10
```

For a number holding `42`, this returns `2` and leaves `4` in the caller’s storage. The optional final `*:` runs after the selected arm’s result has been saved. It can use enclosing locals. Ordinary arms must cover all values, including when the result is discarded.

## Declare a variant

A `|` annotation lists the types a value can hold. It works on locals, function parameters, and results. A `match` checks the active type before comparing a value pattern.

```text
enum Foo from 0 to 10 by 2: Bar; Baz

alias KeyOrNumber = ordinal | I64

isBaz := (value: KeyOrNumber): Bool =>
	match value:
		Baz: true
		_: false

keyOrNumber := (asKey: Bool) =>
	Baz if asKey else Baz + 0

v: KeyOrNumber := keyOrNumber(true)
42 if isBaz(v) and not isBaz(keyOrNumber(false))
```

`keyOrNumber` infers `Foo | I64` from its branches. Both calls produce the number 2. The first carries the ordinal tag and the second carries the `I64` tag. The file-level alias `KeyOrNumber` names the annotation `ordinal | I64`. In another file, qualify an alias with its import name, as in `trace.EncodeResult`. An exact alternative wins over numeric widening. Alternative order makes no difference. A value from a mixed enum table can pass directly to a matching variant parameter.

Use `is` to test one alternative. On a matching path the compiler lets you read a local or parameter of that type directly when its binding is read-only.

```text
numberOr := (value: Foo | I64, fallback: I64): I64 =>
    value if value is I64 else fallback
```

## Repeat with `while` and `do`

```text
gcd := (a: ~I64, b: ~I64): I64 =>
	while b != 0:
		remainder := a % b
		a = b
		b = remainder
	return a

gcd(126, 84)
```

This program exits with `42`. Calling `gcd(42, 0)` also returns `42`. The loop tests its condition before each iteration, so that call skips the remainder operation entirely. A binding inside the loop is local to that iteration.

Use `do` when the body should run at least once. Its trailing `while` can read bindings from the body of the current iteration.

```text
digits := (n: ~I64): I64 =>
	count: ~I64 := 0
	do:
		count = count + 1
		n = n / 10
		more := n != 0
	while more
	return count
```

`digits(0)` returns `1` and `digits(420)` returns `3`. The binding `more` goes out of scope after each test.

## Leave a loop or skip an iteration

`break` leaves the innermost loop. `continue` skips the rest of the body and goes on to the next iteration. Both work in every kind of loop.

```text
evens: ~I64 := 0
for n from 1 to 100:
    if n % 2: continue
    if n > 12: break
    evens += n
evens
```

This sums the even numbers from 2 through 12 and exits with `42`. After `continue`, a numeric loop still advances by its step, and `do` still tests its trailing condition. The compiler rejects a `continue` that would skip a binding which that condition reads.

A `*:` cleanup runs when a jump leaves its `match` or handled call. A lambda cannot jump out of a loop around it. To leave two loops at once, put them in a function and use `return`.

## Iterate over an integer range

```text
total: ~I64 := 0
for n from 2 to 14 by 2:
	total += n
total
```

This sums the even numbers from `2` through `12` and returns `42`. The stopping bound is exclusive. The step defaults to `1`, and a negative step counts down. The start, stop, and step evaluate once, in that order. A known zero step is a compile error. A zero discovered at runtime reports the source location and exits before the first iteration.

The loop variable is a read-only `I64` scoped to the body. The header words `from`, `to`, `by`, and `in` remain available as ordinary names, so a bound can be written as `bounds.to`.

## Iterate over an enum table

```text
enum Foo from 0 to 10 by 2:
	Bar = "Hello"
	Baz = 5

total: ~I64 := 0
for k, v in Foo:
	total += k
	total += match v:
		U8@: (text: U8@) => text[0]
		I64: (number: I64) => number
total  # 79
```

| Loop header | Bindings on successive iterations |
| --- | --- |
| `for k in Foo:` | `0`, `2` |
| `for k, v in Foo:` | `(0, "Hello")`, `(2, 5)` |
| `for _, v in Foo:` | `"Hello"`, `5` |

The loop evaluates its source once and visits each declared entry in order. The read-only ordinals `Bar` and `Baz` can be used in arithmetic. `valueof(Bar)` and `valueof(Baz)` give their associated values. `Foo[2]` gives `5`. Indexing at `1` or `4` reports a bounds error. For a function parameter declared `k: Foo`, a `match k` with arms for `Bar` and `Baz` is exhaustive.

## Index and iterate over a local array

```text
values: ~I64[3] := [10, 20, 10]
values[1] += 2
total: ~I64 := 0
for value in values:
	total += value
total
```

This program exits with `42`. The loop visits elements in index order. Each iteration binds `value` to a read-only copy of the current element. A write to an upcoming element of `values` is visible when the loop reaches it. A computed array such as `[first(), second()]` is evaluated once before the loop starts.

Array indices start at zero. The compiler rejects `values[3]` here, and any other index or slice bound it can work out, including one computed in a [module initializer](#shared-storage-and-initialization). Runtime indices have C-style unchecked access. An indexed update such as `values[nextIndex()] += 2` evaluates the index once.

Fixed-size arrays store their elements inline, including numbers, structures, pointers, and other arrays. An explicit length must be a positive compile-time integer and match the initializer. Write `values: I64[] := [1, 2]` to infer the length, or `values := [1, 2]` to infer both length and element type. An unannotated literal requires elements of the same type. A local copy owns its elements.

```text
grid: ~I64[2][3] := [[1, 2, 3], [4, 5, 6]]
grid[1][2] = 42
row: I64@ := grid[1]
row[2]  # 42
```

`I64[2][3]` stores two contiguous rows of three integers each, in C row-major order. Each index selects one dimension. A local annotation can omit the outer bound, as in `I64[][3]`. An unannotated rectangular literal infers all dimensions.

Structure fields require an explicit length for every dimension. Copying a structure copies its array elements. When those elements are pointers, the copies still point to the same objects.

```text
struct Pair:
	values: ~I64[2]

pair: ~Pair := {[20, 21]}
slots: ~I64@[2] := [&pair.values[0], &pair.values[1]]
slots[1]@ += 1
pair.values[0] + pair.values[1]  # 42
```

`~I64@[2]` gives each pointer write access to its integer. To replace a pointer in the array, use `I64~@[2]` for read-only integers or `~I64~@[2]` for writable ones. Updating an inline field's elements also requires a writable structure and field.

To work on the elements in place, bind a pointer in the loop header.

```text
values: ~I64[] := [19, 21]
for p: ~I64@ in values:
	p@ += 1
values[0] + values[1]  # 42
```

Each iteration binds `p` to the address of the current element. Use `T@` for read-only access, including to elements of a computed array. Use `~T@` with a writable array to modify elements. A structure field also needs its own `~` for a write such as `@point.x += 1`.

## Work with text

A string literal normally supplies a read-only `U8@` pointing to static, NUL-terminated UTF-8 bytes. A `U8[]` declaration copies the bytes into its own array. The inferred length includes the trailing zero. An explicit length must match, so `cat: U8[4] := "猫"` fits the three UTF-8 bytes and the terminator.

```text
import * as text from "text"

label: ~U8[] := "port"
label[0] = b"P"
ok := text.compare(label, "Port") == 0
0 if ok and text.print("%s %d\n", [label, 8080], 2) else 1
```

This prints `Port 8080`. Pointer `==` compares addresses. `text.compare(a, b)` compares unsigned bytes through the first NUL and returns a negative, zero, or positive integer. An embedded `\0` ends the text seen by the library. The array still contains any bytes that follow it.

`text.write(s)` writes plain text to stdout. `text.print(format, args, count)` accepts `%s` for text, `%d` for an `I64`, and `%%` for one percent sign. Each argument has type `text.Arg` (`U8@ | I64`). Supply the number of available arguments, or pass `0, 0` for an empty list. Both output functions return a `Bool`. A format, argument, or output error returns `false` and may leave a prefix on stdout.

For other formats, such as floating-point or padded numbers, call [`stdio.printf`](#call-a-variadic-c-function). It takes its arguments directly and needs each one to have the C type its format names.

## Pass an array through a read-only pointer

```text
sum := (values: I64@, count: I64): I64 =>
	total: ~I64 := 0
	for i from 0 to count:
		total += values[i]
	return total

numbers: ~I64[3] := [10, 20, 12]
sum(numbers, 3)
```

This returns `42`. Passing a named array to a `T@` parameter passes the address of its first element. Both writable and read-only arrays work. The pointer carries only the address, so the caller supplies the count. Use a [slice](#pass-an-array-with-its-count) to pass both together. Pointer indexing is unchecked.

Read `I64@` aloud as “I64 address” and `@values` as “at values”. So `@values` is the integer at that address, the first element. The function can forward the pointer to another `I64@` parameter. A write such as `values[0] = 99` is a compile error. A computed array argument such as `sum([10, 32], 2)` supplies temporary storage for the call.

## Pass an array with its count

A slice holds the address of the first element and a count, so a function can accept arrays of any length.

```text
sum := (values: I64[]@): I64 =>
	total: ~I64 := 0
	for value in values:
		total += value
	return total

numbers := [10, 20, 12]
sum(numbers)  # 42
```

`I64[]@` reads its items and `~I64[]@` can also write them. A slice refers to storage that belongs to something else, which must stay alive while the slice is used. Copying or passing a slice copies the address and count. The items stay where they are.

An array converts to a slice wherever a slice type is expected, and the compiler supplies the count. A writable slice needs a writable array. A writable slice also passes to an `I64[]@` parameter. An array literal such as `sum([10, 32])` supplies temporary storage for the call, and `[]` gives an empty slice.

Read the length with `values.count` and an item with `values[i]`. Use `for p: ~I64@ in values` to change items in place. `values[2 to 5]` is a slice of items 2, 3 and 4. Leave out the end, as in `values[2 to]`, to take everything from item 2. Both forms evaluate each part once. A pointer can also be sliced, but it needs an explicit end.

```text
double := (values: ~I64[]@): Void =>
	for p: ~I64@ in values:
		@p *= 2

numbers: ~I64[4] := [1, 2, 9, 10]
double(numbers[2 to 4])
numbers[2] + numbers[3] + numbers[0 to 4].count  # 42
```

A `T@` pointer has no count of its own, so provide one, as in `items[0 to count]`. In the other direction, `values.items` is the pointer to the first item. Pass `values.items` and `values.count` as separate arguments to a C function. A string literal is a `U8@` and also needs an explicit count.

To move a slice along its items, put `~` before the `@`.

```text
values := [10, 20, 12]
rest: I64[]~@ := values
total: ~I64 := 0
while rest.count > 0:
	total += rest[0]
	rest = rest[1 to]
total  # 42
```

The compiler rejects a slice that is known to leave its array, a negative constant index, and returning a slice of a local array. It does not check a slice’s bounds or indices at run time, so keep them within `0` and `count`.

`I64[]` without the `@` still declares an array whose length comes from its initializer. A generic function can write `T[]@` and infer `T` from an array or slice argument. Slices can be stored in structures, arrays, variants, and module bindings. A slice parameter cannot be rebound. Copy it to a local first.

## Accept any number of arguments

Write `...` after the type of the last parameter to collect the remaining arguments.

```text
sum := (values: I64...): I64 =>
	total: ~I64 := 0
	for value in values:
		total += value
	return total

sum(10, 20, 12)  # 42
```

Inside the function, `values` is an ordinary read-only `I64[]@` [slice](#pass-an-array-with-its-count), so `values.count` gives the number of arguments. `sum()` passes an empty slice. Each argument is checked and converted to the declared type, and is evaluated once from left to right. The items live in temporary storage in the caller, so do not keep the slice after the call returns.

Put `..` before an array or slice to pass its items instead of listing them. It must supply all of the variadic arguments.

```text
total := (label: U8@, values: I64...): I64 => sum(..values)
numbers := [10, 20, 12]
total("points", ..numbers)  # 42
```

To accept several types, name a variant with an alias. The function can then match on each item.

```text
alias Arg = U8@ | I64

width := (args: Arg...): I64 =>
	n: ~I64 := 0
	for arg in args:
		n += match arg:
			U8@: 10
			I64: (value) => value
	return n

width("score", 32)  # 42
```

A generic function infers `T` from the arguments of a `T...` parameter, which must then all have the same type. A variadic parameter needs a named function and cannot be writable. A function value for `sum` takes one `I64[]@` argument.

## Write through a pointer

```text
bump := (p: ~I64@): Void =>
	@p += 1

count: ~I64 := 41
bump(&count)
count  # 42
```

`~I64@` keeps the pointer fixed and grants write access to its elements. Both `@p` and `p@` designate the first element. Write `@p = value` or `p@ += amount` to update it. A compound update evaluates the target and reads its old value before evaluating the right operand.

`&count` takes the address of the caller's variable. You can also take the address of a value parameter, a structure field (`&point.x`), or an indexed element (`&values[i]`). The index evaluates once. An address is valid for the lifetime of the underlying storage.

`&` preserves permissions. If `count` is declared with `count := 41`, its address has type `I64@` and calling `bump(&count)` is a compile error. A reader accepting `I64@` can use either kind of address.

Placement determines which value you follow. `@slots[i]` dereferences `slots` and then indexes the result. `slots[i]@` indexes first and follows the pointer stored there. Use `@p.x` to read a field through a structure pointer and `&@p.x` to take the field’s address. If the pointer comes from a call, write `@(getPoint()).x`.

## Return a pointer

```text
last := (values: I64@, count: I64): I64@ =>
	&values[count - 1] if values != 0 and count > 0 else 0

numbers := [10, 42]
p := last(numbers, 2)
@p if p != 0  # 42
```

The result points into `numbers`, which must stay alive while `p` is used. An explicit `T@` result gives callers read-only access even when the function receives writable storage. Use `~T@` to preserve write access, or omit the annotation to infer the result type. The compiler rejects direct returns such as `&local` and `&valueParameter`.

## Reassign a pointer local

```text
a: ~I64 := 20
b: ~I64 := 0
p: ~I64~@ := &a
original: I64@ := p
p = &b
p@ = 22
@original + b  # 42
```

The `~` before `@` lets `p = &b` change the address held in `p`. The `~` before `I64` lets `p@ = 22` write through that address. The fixed, read-only pointer `original` still points to `a`. A pointer local can also take the literal `0` or a compatible array. A named array supplies the address of its first element.

`==` and `!=` compare addresses of pointers to the same type, including pointers with different write permissions. The literal `0` on either side tests for null.

```text
readOr := (p: I64@, fallback: I64): I64 =>
	fallback if p == 0 else @p
```

## Redirect a caller’s pointer

```text
redirect := (slot: I64~@@, target: I64@): Void =>
	@slot = target

first := 10
second := 42
p: I64~@ := &first
redirect(&p, &second)
@p  # 42
```

The middle `~` makes the pointer stored in the caller’s slot writable. `slot@@` reads the integer through both pointers. Use `~I64@@` to let a function write the integer through a fixed slot, or `~I64~@@` to grant both permissions.

## Walk an array with a pointer

```text
values := [10, 20, 12]
p: I64~@ := values
end := p + 3
total: ~I64 := 0
while p != end:
	total += @p
	p += 1
total  # 42
```

`p + n`, `n + p`, and `p - n` move by elements and preserve pointee permissions. A reassignable pointer also accepts `+=` and `-=`. Subtracting two pointers to the same element type gives their signed distance as an `I64`. Both pointers must belong to the same array, including its one-past position. That position is valid as a loop boundary. Dereferencing requires a pointer to an element.

## Use a structure by value

```text
struct Size:
	width: I64
	height: I64

makeSize := (width: I64, height: I64): Size =>
	{width, height}

area := (size: Size): I64 =>
	size.width * size.height

area(makeSize(6, 7))
```

This program exits with `42`. The return annotation supplies the type of the positional literal. An explicit constructor also works, as in `Size{height = 7, width = 6}`. Positional entries follow field declaration order. Labeled entries can omit fields with a valid zero value. An ordinal field whose table excludes zero needs an explicit initializer. A write to an integer field requires `~` on the containing storage and the field.

When a function takes separate parameters, `..` spreads a structure into the entire argument list. Here, `multiply` takes the fields of the `Size` returned by `makeSize`.

```text
multiply := (a: I64, b: I64): I64 => a * b
multiply(..makeSize(6, 7))
```

`makeSize` runs once. Its `width` field supplies `a` and its `height` field supplies `b`.

## Give members default values

Write `= value` after a member’s type to set what it holds when an initializer leaves it out.

```text
struct Window:
	title: CChar@ = "At"
	width: I64 = 640
	height: I64 = 480
	fullscreen: Bool

area := (window: Window): I64 => window.width * window.height

area({width = 2, height = 21}) if area({}) == 640 * 480 else 1
```

This exits with `42`. `{}` uses every default, and `{width = 800}` keeps the other three. A member without a default is still zero, so `fullscreen` starts as `false`. A positional list such as `Window{"Map", 800, 600, true}` supplies every member.

This is also how to write a function with optional arguments. Take one structure and let callers name the settings they want to change. Function parameters have no defaults of their own.

A default must be known at compile time. It can use constants, `sizeof`, and calls that the compiler can evaluate, under the same rules as a [module initializer](#shared-storage-and-initialization). Names in it refer to the file that declares the structure.

Defaults also apply to structures and arrays stored inside another structure. If `Player` has a `spawn: Point` member and you omit it, `spawn` gets the defaults of `Point`. A type with no valid zero, such as an enum that starts at 1, can be omitted once it has a default. A pointer default gives every value the same address.

Only initializers fill in defaults. Memory from `stdlib.alloc` starts uninitialized, and a record that a C header declares cannot have them.

## Keep a pointer in a structure

```text
struct Buffer:
	data: ~I64@
	count: I64

values: ~I64[] := [20, 2]
buffer := Buffer{values, 2}
buffer.data[buffer.count - 1] += 20
values[0] + values[1]  # 42
```

`buffer.data` points into `values`. Copying the structure copies the address and count. The array must stay alive while either copy uses it. Here `~I64@` lets the program write an element through a fixed field. To redirect a field, put `~` immediately before its `@`, as in `data: I64~@`, and use a writable structure.

## Import a file or directory module

Move the `distanceSquared` function above into `geometry.at` beside `main.at`. Use the following entry file to call it.

```text
import * as geometry from "./geometry"
geometry.distanceSquared(3, 4)
```

The same build command produces an executable that exits with `25`. Choose the names to bring into this file.

| Selection | Effect |
| --- | --- |
| `import * from "./geometry"` | All declarations, unqualified. |
| `import * as geo from "./geometry"` | A namespace for calls like `geo.distanceSquared(3, 4)`. |
| `import Point, distanceSquared as square from "./geometry"` | Only `Point` and `square`. |
| `import * as geo, Point from "./geometry"` | Both the namespace and a direct name. |

A wildcard goes first. Only an aliased wildcard may share a list with named selections. Conflicting names are errors. Imports stay local to the importing file, including in `root.at`. A leading underscore is a privacy convention. Use an explicit alias declaration to publish another name.

```at
import
    * as geo,
    Point,
    distanceSquared as square
from "../geometry"
```

Paths beginning with `./` and `../` start at the importing file. A package confines them to its source root. For a bare path such as `"stats/raw"`, the first part names a configured dependency, a bundled module or a standalone `-I` lookup. A package directory exposes `root.at`. A file and directory root matching the same extensionless path are ambiguous. Write the explicit `.at` suffix to select the file.

Use `--exclude-c-runtime` to disable the bundled aliases. A sibling `stdio.at` and the bundled C module have distinct paths, `"./stdio"` and `"stdio"`.

### Publish selected names from a directory

A directory can offer a short public path without forcing every caller to know its internal layout. For example, [geometry/root.at](examples/point-demo/src/geometry/root.at) selects declarations from two siblings. Here is a subset.

```at
import * as distance from "./distance"
import * as point from "./point"

alias Point = point.Point
alias distanceSquared = distance.distanceSquared
```

The client can now import the type directly and use the namespace for the function.

```at
import * as geo, Point from "./geometry"

origin: Point := {}
target := Point{3, 4}
geo.distanceSquared(&origin, &target)  # 25
```

Only the aliases are visible through this directory in the example. The names `point` and `distance` belong to `root.at`. A client that needs a specific file can also use `import Point from "./geometry/point"`. Both paths resolve to the same type.

### Shared storage and initialization

An imported file can own shared storage such as `count: ~I64 := 0`. Its initial value must be available as static data. For example, a call to an At helper that builds a component descriptor from `nameof(T)`, `sizeof(T)`, and `alignof(T)` can supply that data. Sizes and alignments follow the target C ABI. The compiler can reduce expressions, known calls, and branches with a known outcome. A helper that needs a loop or an assignment belongs in explicit setup.

Put setup that opens a file, allocates memory, or registers a component in a function. Call it from `main.at` when the program needs it. Reordering imports leaves startup behavior unchanged. A binding may read the initial value of another binding declared later. A circular dependency between initial values is a compile error.

For example, the point demo declares `milesPerBlock: Float := 0.5` in `geometry/distance.at` and re-exports it from `geometry/root.at`. The entry file reads it as `geo.milesPerBlock`.

### Legacy imports

Whole-program builds still accept older source during migration. Use quoted paths for new files and for `-c`. Migrate directory entry files with their callers. The older syntax could expose imported names through `root.at` implicitly, so add explicit `alias` declarations for names clients use.

| Older spelling | Quoted path |
| --- | --- |
| `import @stdio` or `$stdio.puts("hi")` | `import * as stdio from "stdio"` then `stdio.puts("hi")` |
| `import .geometry as geo` | `import * as geo from "./geometry"` |
| `import ..types.controls: Button` | `import Button from "../types/controls"` |
| `import geometry.point: Point` in the source root | `import Point from "./geometry/point"` |
| Implicit `trace.encode(...)` from a sibling | `import * as trace from "./trace"` then `trace.encode(...)` |

## Call C from At

```text
import * as stdlib from "stdlib"
stdlib.abs(-42)  # Exits with 42.
```

`lib/stdlib.at` declares the C signature in At.

```text
abs := (value: CInt): CInt
```

A function declaration ending at the result type names a linker symbol. At checks calls against the declared signature. The target C compiler also checks the declarations in each bundled C binding against its native header. For example, `import @stdio: fopen` selects the bundled declaration even when the project contains `stdio/fopen.at`.

A header-backed binding may declare a function or callback with `throws` when its C implementation uses At's exception calling convention. The C return type is `struct at_exception *`. Return `NULL` on success, or transfer ownership of an exception returned by an At callback to the caller. For a successful result other than `Void`, write the value through a final output pointer. The compiler checks the C signature against the header. The binding author must preserve the declared checked and panic types and transfer each owned exception exactly once. Treat the exception and its cause chain as opaque.

A C helper defined in the binding header can transfer the owned pointer back to At or discard the whole chain with `at_release(e)`. To print the default diagnostic for a non-null exception, `at_uncaught(e)` returns a failure exit code and leaves ownership with the caller. In a whole-program build, both helpers have internal linkage. A header that uses them can forward declare them after `struct at_exception;` as shown below. For separate compilation, declare `void at_release(struct at_exception *);` with external linkage so callers use the entry object’s pool. `at_uncaught` remains local.

```c
static inline void at_release(struct at_exception *);
static inline int at_uncaught(const struct at_exception *);
```

A third-party binding can start its `.at` file with a header declaration. The build finds the header through the native compiler's include paths, including flags supplied by the package's `pkg-config` dependency.

```text
header "device/device.h"
type Device
type Packet:
    reading: ~CInt
read_packet := (device: ~Device@, packet: ~Packet@): CInt
```

Use `alias Name = Type` to give a type another name. The `type` keyword here declares a C type rather than an alias. `type Device` exposes an opaque C typedef. `type Packet:` exposes selected fields of a C typedef while the native header owns its full size, alignment and layout. Use `{}` or labeled initializers for native records. Omitted fields receive C aggregate zero initialization. At checks exposed field and function types against the header at build time. Native array and bit-field members are outside this initial field syntax.

Use `import * as stdio from "stdio"` to load the bundled declarations for `<stdio.h>`. Project files that declare native bindings can specify the header explicitly with `header "stdio.h"`. The original `c`-prefixed spelling also works, so `stdio.FILE` and `cstdio.FILE` name the same type. If a local dependency is named `math`, give it a different namespace with `as` in `ap.yml`.

| Import | C11 facilities available in At |
| --- | --- |
| `stdio` | Formatted output and input with the `printf` and `scanf` families, streams, binary and line I/O, buffering, seeking, renaming and removing files |
| `stdlib` | Integer absolute value, string-to-number conversion, sorting, random numbers, `system`, exit status constants |
| `string` | NUL-terminated string lengths, comparisons and copies, counted byte operations including `memmove` |
| `ctype` | All C11 byte classification and case conversion functions. Pass an unsigned byte or `stdio.EOF`. |
| `errno` | Read the current `errno` after a failing call and the C11 constants `EDOM`, `EILSEQ`, and `ERANGE` |
| `math` | Float and double functions including `sqrtf`, `hypot`, `atan2`, and `modf` |

```text
import * as math from "math"
import * as string from "string"

radius := math.hypot(3.0, 4.0)
42 if radius == 5.0 and string.strlen("猫") == 3
```

Both At drivers link the math library when an import reaches `math`. When compiling emitted C yourself on Unix, put `-lm` after the source or objects. C string functions operate on bytes up to the first NUL. For binary data, pass an explicit byte count to `memcmp`, `memcpy`, or `memmove`. Use `memmove` when the buffers overlap.

Use `Int`, `Float`, or `Double` for native At values. Today each has the same type as its C counterpart, so an At function pointer of type `(Int): Int` can hold `stdlib.abs`. Write `CInt`, `CFloat`, or `CDouble` in a binding to specify the ABI it requires. Sized names such as `I64` and `F32` express a width requirement. [Full native and C type table](DESIGN.md#primitive-types-and-literals)

```text
shortest: Short := -12
limit: ULongLong := 18446744073709551615
scale: Float := 0.5
weight: Double := 1.25
```

`CInt` means the target's signed C `int`. It accepts in-range integer literals, `U8`, and `Bool`, and widens to `I64`. For example, `stdio.getchar()` returns a `CInt` so the caller can distinguish every input byte from the negative end-of-file indicator.

To call your own C function, declare it in any At source file and supply the object that defines it. For example, this entry file expects the C signature `int64_t checksum(const uint8_t *data, int64_t count)`.

```text
checksum := (data: U8@, count: I64): I64
bytes: U8[] := [19, 23]
checksum(bytes, 2)
```

```sh
cc -std=c11 -c checksum.c -o checksum.o
atc --link-object checksum.o
```

Repeat `--link-object` to pass additional objects or static archives in link order. For a binding without a corresponding header check, the author is responsible for matching the native signature.

A C function with result `Void` can be called as a statement. For example, `stdlib.qsort` sorts an array in place. C passes each element address to the comparator as a `Void@`. The comparator casts each address to `I64@` and reads the sample with a postfix `@`.

```text
import * as stdlib from "stdlib"

compare := (left: Void@, right: Void@): CInt =>
    a := I64@(left)@
    b := I64@(right)@
    if a < b: return -1
    return 1 if a > b else 0

numbers: ~I64[] := [42, 99, 1]
stdlib.qsort(numbers, 3, CSize(sizeof(I64)), compare)
numbers[1]  # 42
```

A cast from `~Void@` can recover a writable or read-only pointer. A cast from `Void@` grants read access only. The caller supplies the original object type and keeps its storage alive.

### Call a variadic C function

End the declaration of an external C function with `...` to pass it further arguments. The bundled `stdio` binding declares `printf`, `fprintf`, `snprintf`, `scanf`, `fscanf` and `sscanf` this way.

```text
import * as stdio from "stdio"

points := 1200
stdio.printf("%s: %lld, %.1f%%\n", "score", CLongLong(points), 99.5)
```

This prints `score: 1200, 99.5%`. Arguments in place of the `...` can be numbers, `Bool`, `Rune`, pointers, C strings and arrays, which pass the address of their first item. C receives no type information, so the function relies on its format to read them. An integer literal is an `I64`, so write `CInt(3)` for `%d` and `CLongLong(3)` for `%lld`. The native compiler checks a literal format and warns about a mismatch. Pass a null pointer as `Void@(0)`. A variadic C function must be called directly. It cannot be stored in a function value.

At functions use a [typed variadic parameter](#accept-any-number-of-arguments) instead.

## Open a file with libc

```text
import * as stdio from "stdio"

readFirst := (path: CChar@): CInt =>
	file := stdio.fopen(path, "rb")
	if file == 0:
		return -1
	byte := stdio.fgetc(file)
	closed := stdio.fclose(file)
	return byte if closed == 0 else -1

first := readFirst("input.bin")
0 if first >= 0 else 1
```

The binding module declares `type FILE`. The target’s `<stdio.h>` supplies its definition. A stream has type `~stdio.FILE@` because libc updates its position and buffers even during reads. At lets you compare a handle with `0`, store it, pass it, and return it. Close each successfully opened stream once. After `fgetc` returns a negative result, `feof` and `ferror` distinguish end of file from a read error while the stream is still open.

`stdio.stdin`, `stdio.stdout`, and `stdio.stderr` give you the process's three already-open streams. Each is a read-only binding of type `~stdio.FILE@`. Shell redirection and pipes work as usual. This program copies one byte, or reports a read error if the input stream failed.

```text
import * as io from "stdio"

byte := io.fgetc(io.stdin)
if byte != io.EOF:
	0 if io.fputc(byte, io.stdout) >= 0 and io.fflush(io.stdout) == 0 else 1
else:
	if io.ferror(io.stdin) == 0: 0
	else:
		io.fputs("read error\n", io.stderr)
		1
```

`fopen` accepts a NUL-terminated `CChar@` path and mode. A quoted literal in that context supplies the C string directly. Use `path: CChar@ := "input.bin"` to keep one for later, or `path: ~CChar[] := "input.bin"` for a writable copy. An unannotated string still has type `U8@`.

For binary I/O, `stdio.fread(buffer, 1, count, file)` borrows writable storage through `~Void@`. `stdio.fwrite(buffer, 1, count, file)` borrows readable storage through `Void@`. Both return the number of complete elements transferred as a `CSize`. With element size 1, this is a byte count. The caller supplies a count that fits the buffer.
