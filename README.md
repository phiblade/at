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

Put `40 + 2` in `main.at`. From that directory, run the compiler built above (shown here as `at` on your path).

```sh
at
./main
echo $?    # 42
```

`at -o hello` names the executable `hello`. An explicit input path works too, as in `at src/main.at -o hello`. Add `--emit-c` to keep the generated C beside the executable as `hello.c`. The driver invokes `cc` by default. Set `CC` to a compiler executable such as `clang` to select another.

The current slice accepts one line of decimal `I64` arithmetic with `+`, `-`, `*`, `/`, `%`, unary signs, and parentheses. Blank lines and `#` comments are allowed. The result must fit a C `int`. An empty entry exits with zero. Named functions and calls are the next step.
