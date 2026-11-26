# at

`at` is a statically typed language with explicit memory management. Its compiler is written in C and will translate `.at` source to C11. See the [language design](DESIGN.md).

## Build the compiler

From the repository root, use Meson, Ninja, and a C11 compiler.

```sh
meson setup build
meson compile -C build
./build/at --help
meson test -C build
```

Run `meson setup build` once per checkout. After editing the compiler, repeat the compile and test commands.

The driver currently supports `--help`. The first compilation milestone is a single `main.at` that calls `add(20, 22)` and exits with status 42.
