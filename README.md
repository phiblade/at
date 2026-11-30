# the @ (at) programming language

## Why?

Programmers make mistakes. We’ve spent decades designing languages around that fact, and I think we’ve gotten stuck arguing about which decisions a programmer can be trusted to make. Garbage collection is a good example. Forgetting to free a buffer is an easy mistake. I still want to decide how long that buffer lives.

These days I can ask an agent to write a file reader and tests for its edge cases. Then I sit down with the diff. If a read fails halfway through, can I follow that path and see who frees the buffer? Would I make the same call? I created At because I want C’s control over the machine, and I want those decisions to be easy to spot and question when I read the code.

At is a statically typed systems language with explicit memory management. It takes its name from `@`, the operator that follows a pointer. Pointer types say who can write through an address, and a `?` on a call passes a checked exception back to the caller. The compiler translates At to C11, so you can build native executables and call the C libraries you already use.

[Language manual](manual.md) · [Build instructions](manual.md#build-the-compiler) · [Editor setup](editors/vscode/README.md)

## A first look

Save this as `main.at`. The program checks whether a target is within five units of the origin.

```text
import math, stdio

struct Point:
    x: Double
    y: Double

function inReach(target: Point@, radius: Double) => Bool:
    math.hypot(@target.x, @target.y) <= radius

target := Point{3.0, 4.0}
if inReach(&target, 5.0):
    stdio.puts("Target in reach")
0
```

`&target` passes the point’s address. The `Point@` parameter gives `inReach` read access to its coordinates. Both `hypot` and `puts` come from the C standard library.

From the repository root on a POSIX system with Meson, Ninja, Python 3, and a C11 compiler installed, run

```sh
meson setup build
meson compile -C build
./build/at main.at -o build/reach
./build/reach
```

The program prints `Target in reach`. To inspect the generated C, add `--emit-c` to the compiler command and open `build/reach.c`.

## Explore At

- Build a Unix-style filter that counts lines from standard input. [count-lines source](examples/count-lines/main.at)
- Follow a route through structs, callbacks, and checked exceptions in the [point demo guide](examples/point-demo/README.md).
- Explore the decisions behind At’s pointers, ranges, and exception contracts. [Language design](DESIGN.md)
