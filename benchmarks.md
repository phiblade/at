# Compiler timing baseline

How long does At take to produce one C11 translation unit, and how long does a C compiler take to turn that exact file into a relocatable object? Each timing column measures a separate compiler invocation. All times are wall-clock milliseconds, reported as the median of 11 warm runs with the observed minimum and maximum in parentheses.

| Date | At revision | Workload and revision | Generated C lines | At → C | C → debug object | C → release object |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| 2026-12-03 | `a091501` | point-demo · `a091501` | 2,238 | 4.02 (3.72–4.79) | 67.12 (63.48–100.83) | 133.36 (123.59–161.67) |
| 2026-12-03 | `a091501` | warlock-at · `1a6e8de` | 25,185 | 31.48 (28.88–42.85) | 633.99 (607.96–728.22) | 1,671.76 (1,572.22–1,790.46) |

On Warlock, GCC took 20.1× the At stage time for a debug object and 53.1× for a release object.

The December baseline used Debian 13 on x86-64 (AMD EPYC 9V74) with GCC 14.2.0. Meson built the At compiler itself in release mode (`-O3`). Warlock used the At bindings pinned in its `ap.lock` and native headers from Flecs 4.2.0, SDL 3.2.10, and SDL_ttf 3.2.2.

## What the clock covers

The runner discards one warm-up for each stage. Each measured iteration starts a fresh At process, resolves imports, checks the program, and writes C to disk. At’s `--emit-c` driver expects its backend to create an output file, so the runner supplies a shell stub that creates an empty placeholder. The At time includes that handoff and publication of the C file.

The runner then invokes the real C compiler twice on that file, once with `-std=c11 -O0 -g -c` and once with `-std=c11 -O2 -g0 -c`. Both stop at the object file. Linking, package installation, SDK flag discovery, and building At itself are outside the measurements. [Timing runner](tools/time-compile.py)

## Repeat the measurements

From a checkout containing this document, build a release compiler and run the bundled example. Python 3 measures both stages with a monotonic clock.

```sh
export CC=gcc
unset CPPFLAGS
meson setup build-bench --buildtype=release
meson compile -C build-bench at
compiler_repo=$(pwd)
python3 tools/time-compile.py ./build-bench/at examples/point-demo/src/main.at
```

For Warlock, start in its checkout at `1a6e8de`, keep `compiler_repo` from above, and make the native SDKs visible to pkg-config. The package paths below come from the game's lockfile.

```sh
ap install
flecs_src=".ap-packages/$(awk '$2 ~ /\/flecs-at\.git$/ {print $1}' ap.lock)/src"
sdl_src=".ap-packages/$(awk '$2 ~ /\/sdl3-at\.git$/ {print $1}' ap.lock)/src"
export CPPFLAGS="$(pkg-config --cflags flecs sdl3 sdl3-ttf)"
python3 "$compiler_repo/tools/time-compile.py" "$compiler_repo/build-bench/at" src/main.at \
    --package app src --package flecs "$flecs_src" --package sdl "$sdl_src" \
    --dep app flecs flecs --dep app sdl sdl
```

The runner can also time an older compiler when you pass its executable as the first argument. Append a row when remeasuring. To compare compiler revisions, keep the workload checkout, host, native compiler, SDKs, and flags fixed. For point-demo, run the newer compiler from the pinned example checkout. Record changes to those conditions alongside the new rows.

## Compiler changes

The standard compiler check pairs the test suite with a release benchmark. Meson can run the bundled workload directly. Its benchmark log includes the three medians and generated line count.

```sh
meson test -C build-bench --benchmark --verbose
```

For a phase breakdown, build a separate compiler with timing enabled. Each compilation reports elapsed monotonic wall time per phase on standard error. The native backend line includes linking when the normal driver links an executable. The table above measures only object generation for its native columns. A default compiler build compiles out the timing calls.

```sh
meson setup build-timing --buildtype=release -Dphase_timings=true
meson compile -C build-timing at
build-timing/at examples/point-demo/src/main.at -o build-timing/demo
```
