# at

`at` is a statically typed language with explicit memory management. Its compiler is written in C and translates `.at` source to C11. See the [language design](DESIGN.md).

## Build the compiler

On a POSIX host, build with Meson, Ninja, and a C11 compiler. The integration test uses Python 3.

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
function add(a: I64, b: I64): I64:
	a + b

add(20, 22)
```

From that directory, run the compiler built above (shown here as `at` on your path).

```sh
at
./main
echo $?    # 42
```

`at -o hello` names the executable `hello`. An explicit input path works too, as in `at src/main.at -o hello`. Add `--emit-c` to keep the generated C beside the executable as `hello.c`. The driver invokes `cc` by default. Set `CC` to a compiler executable such as `clang` to select another.

The compiler accepts uniquely named file-scope functions and one optional entry expression. Each function takes positional `I64` parameters and returns the value of a single inline or indented expression. The return annotation is optional. Calls can appear before declarations.

Expressions support decimal `I64` literals, parameter names, calls, parentheses, unary signs, and the arithmetic operators `+`, `-`, `*`, `/`, and `%`. Blank lines and `#` comments are allowed.

The entry result must fit a C `int`. Literal arithmetic is checked at compile time. When the entry calls a function, the executable checks the result before narrowing it and reports an error on overflow. An entry file containing only declarations or comments exits with zero.
