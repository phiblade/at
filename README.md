# at

`at` is a statically typed language with explicit memory management. Its compiler is written in C and translates `.at` source to C11. See the [language design](DESIGN.md).

## Build the compiler

On a POSIX host, build with Meson, Ninja, and a C11 compiler. The integration tests use Python 3.

```sh
meson setup build
meson compile -C build
./build/at --help
meson test -C build
```

Run `meson setup build` once per checkout. After editing the compiler, repeat the compile and test commands.

## Compile a program

Save this program as `main.at`.

```text
function distanceSquared(x: I64, y: I64): I64:
	xx := x * x
	yy := y * y
	xx + yy

answer := distanceSquared(3, 4)
answer
```

From that directory, run the compiler built above (shown here as `at` on your path).

```sh
at
./main
echo $?    # 25
```

`at -o hello` names the executable `hello`. An explicit input path works too, as in `at src/main.at -o hello`. Add `--emit-c` to keep the generated C beside the executable as `hello.c`. The driver invokes `cc` by default. Set `CC` to a compiler executable such as `clang` to select another.

The compiler accepts uniquely named file-scope functions with positional `I64` parameters and an optional return annotation. Calls can appear before function declarations.

Function bodies and the entry file execute statements in source order. `name := expr` and `name: I64 := expr` create a read-only local after evaluating the initializer. `name: ~I64 := expr` creates writable storage. Parameters can also be declared `~I64`. A local becomes visible to later statements in the same body. Use newlines or separate statements on one line with `;`. An inline function body extends to the end of its logical line.

Expressions support decimal `I64` literals, parameters, locals, calls, parentheses, unary signs, and the arithmetic operators `+`, `-`, `*`, `/`, and `%`. Blank lines and `#` comments are allowed.

A function's final statement must produce its result. A `:=` declaration has no value. An `=` assignment to a writable name yields the stored value and can end a function.

In `main.at`, the final executable expression supplies the exit status. Ending the file's execution with a declaration or an empty body gives status zero. Exit status must fit a C `int`. The compiler checks literal arithmetic at compile time and the executable checks other results before conversion.

## Import a file

Move the `distanceSquared` function above into `geometry.at` beside `main.at`. Use the following entry file to call it.

```text
import geometry
geometry.distanceSquared(3, 4)
```

The same build command produces an executable that exits with `25`. Each import resolves relative to the file containing it. For example, `import math.geometry as geo` loads `math/geometry.at` and makes its functions available through `geo`. Imported files can contain functions and their own direct file imports. All files compile into one C11 translation unit.
