"""Separate objects, generated interfaces, and ABI boundaries."""
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

atc = Path(sys.argv[1]).resolve()


def build(*args, error=None):
    result = subprocess.run([atc, *args], cwd=root, capture_output=True, text=True)
    if error is None:
        assert result.returncode == 0, (args, result.stderr)
        assert "unused import" not in result.stderr, result.stderr
    else:
        assert result.returncode == 1 and error in result.stderr, (args, result.stderr)
        return result.stderr


def run(*objects, code=42):
    build(*objects, "-o", "app")
    result = subprocess.run([root / "app"], cwd=root)
    assert result.returncode == code, (objects, result.returncode)


with TemporaryDirectory() as tmp:
    root = Path(tmp)
    lib, interface, entry = root / "geometry.at", root / "geometry.ati", root / "main.at"
    source = """struct Point: x: I64
twice := (x: I64) => x * 2
measure := (p: Point): I64 =>
    n := twice(p.x)
    return n
count: ~I64 := 0
bump := (): Void => count += 1
"""
    lib.write_text(source)
    entry.write_text("""import * as geo, Point from "./geometry"
geo.bump()
geo.measure(Point{20}) + geo.count + 1
""")
    # A consumer may be built first. It must not define the library symbols.
    build("-c", "main.at", "--emit-c")
    assert not (root / "main.ati").exists()
    assert "extern " in (root / "main.o.c").read_text()
    build("-c", "geometry.at", "--emit-c")
    assert "int main(void)" not in (root / "geometry.o.c").read_text()
    declarations = interface.read_text()
    assert "twice := (x: I64): I64 => ..." in declarations, declarations
    assert "x * 2" not in declarations and "n := twice" not in declarations
    run("geometry.o", "main.o")

    lib.unlink()
    build("-c", "main.at", "--release")
    run("main.o", "geometry.o")
    consumer = (root / "main.o").read_bytes()
    lib.write_text(source.replace("x * 2", "x * 3"))
    build("-c", "geometry.at")
    assert declarations == interface.read_text()
    run("geometry.o", "main.o", code=62)
    assert consumer == (root / "main.o").read_bytes()

    # Neither bad source nor native compiler/link errors may replace good output.
    old = (root / "geometry.o").read_bytes()
    lib.write_text("bad := () => missing\n")
    build("-c", "geometry.at", error="unknown name")
    lib.write_text(source)
    build("-c", "geometry.at", "--cc-arg", "-invalid-option-for-test", error="")
    assert interface.read_text() == declarations and (root / "geometry.o").read_bytes() == old
    prev = (root / "app").read_bytes()
    build("main.o", "-o", "app", error="")
    assert (root / "app").read_bytes() == prev
    build("main.o", "-o", "main.o", error="overwrite link input")
    build("-c", "main.at", "-o", "geometry.ati", error="overwrite input")
    build("-c", "geometry.at", "-o", "geometry.at", error="overwrite input")
    build("-c", "geometry.at", "main.o", error="linking objects")
    build("-c", "main.at", "--link-object", "geometry.o", error="no link inputs")
    interface.write_text("# atc-interface 0 1234\n")
    build("-c", "main.at", error="invalid or incompatible interface")
    # A unity build uses only the sources, even if a bad sidecar exists.
    run("main.at")
    entry.write_text("$stdio.puts(\"hello\")\n0\n")
    build("-c", "main.at", error="explicit import")

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "ports.at").write_text("""struct InvalidPort: value: I64
read := (x: I64): I64 throws InvalidPort =>
    if x > 65535: throw InvalidPort{x}
    return x
relay := (x: I64) throws InvalidPort => read(x)?
identity := <T>(x: T): T => x
""")
    (root / "service.at").write_text("""import * as ports, InvalidPort from "./ports"
readAgain := (x: I64) throws InvalidPort => ports.relay(x)?
""")
    (root / "main.at").write_text("""import * as service from "./service"
import InvalidPort as BadPort, identity from "./ports"
struct InvalidPort: n: I64
another := (): I64 throws InvalidPort => throw InvalidPort{5}
recovered := (x: I64) =>
    service.readAgain(x) ?:
        BadPort: (e) => e.value
identity(42) if recovered(70000) == 70000 and recovered(80000) == 80000 and recovered(41) == 41 else 0
""")
    for name in ("ports", "service"):
        build("-c", name + ".at")
        (root / (name + ".at")).unlink()
    build("-c", "main.at", "--exception-slots", "0", error="requires exception storage")
    build("-c", "main.at", "--exception-slots", "1")
    run("main.o", "service.o", "ports.o")

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    # The entry object's reporter sees only the interface. The library has
    # copied the text into an inline buffer before it returns the failure.
    lib = root / "checked.at"
    lib.write_text("""import * as string from "string"
struct Error:
    operation: CChar@
    message: ~CChar[256]
open := (): I64 throws Error =>
    err: ~Error := {operation = "private"}
    string.strcpy(err.message, "No available video device")
    throw err
""")
    build("-c", "checked.at")
    lib.unlink()
    (root / "main.at").write_text('import * as checked from "./checked"\nchecked.open()?\n')
    build("-c", "main.at")
    build("checked.o", "main.o", "-o", "app")
    result = subprocess.run([root / "app"], cwd=root, capture_output=True, text=True)
    assert result.returncode == 1, result
    assert result.stderr == "checked.at:8: uncaught Error: No available video device\n", result

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "build").mkdir()
    (root / "num.at").write_text('import abs from "stdlib"\nanswer := () => abs(-42)\n')
    (root / "main.at").write_text('import * from "num"\nanswer()\n')
    build("-c", "num.at", "-o", "build/num.o")
    (root / "num.at").unlink()
    build("-c", "main.at", "-I", "build", "-o", "build/main.o")
    run("build/num.o", "build/main.o")

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "left.at").write_text("""import * as right from "./right"
helper := () => 21
sum := () => right.one() + helper()
""")
    (root / "right.at").write_text('import * as left from "./left"\none := () => left.helper()\n')
    (root / "main.at").write_text('import sum from "./left"\nsum()\n')
    # Rebuilding one side of a declaration cycle must ignore its own stale interface.
    build("-c", "left.at")
    build("-c", "right.at")
    (root / "left.ati").write_text("obsolete\n")
    build("-c", "left.at")
    for name in ("left", "right"):
        (root / (name + ".at")).unlink()
    build("-c", "main.at")
    run("main.o", "left.o", "right.o")

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "ops.at").write_text("""alias Step = (I64): I64
increment := (x: I64) => x + 1
twice := (f: Step, x: I64) => f(f(x))
maker := (n: I64) => (x: I64) => x + n
struct Box: n: I64
struct Grid:
    small: I64[38][1]
    large: I64[1][2]
make := (n: I64) => Box{n}
""")
    (root / "main.at").write_text("""import * as ops, increment from "./ops"
func := ops.maker(1)
result := ops.make(ops.twice(func, 38))
42 if result.n == ops.twice(increment, 38) and func(1) == 2 else 0
""")
    build("-c", "ops.at")
    (root / "ops.at").unlink()
    build("-c", "main.at")
    run("main.o", "ops.o")

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "host.c").write_text("""#include <stdint.h>
typedef int64_t (*Step)(int64_t);
static Step saved[4];
static int count;
void install(Step f) { saved[count++] = f; }
int64_t invoke(int64_t i, int64_t x) { return saved[i](x); }
""")
    subprocess.run([os.environ.get("CC") or "cc", "-c", "host.c"], cwd=root, check=True)
    (root / "ops.at").write_text("""alias Step = (I64): I64
install := (f: Step): Void
add := (x: I64, n: I64) => x + n
bind := (n: I64): Void => install((x: I64) => add(x, n))
""")
    (root / "middle.at").write_text("""import bind from "./ops"
schedule := (n: I64): Void => bind(n)
""")
    entry = root / "main.at"
    entry.write_text("""import bind from "./ops"
import schedule from "./middle"
invoke := (i: I64, x: I64): I64
bind(2)
schedule(7)
for i from 8 to 10:
    schedule(i)
ok := invoke(0, 10) == 12 and invoke(1, 10) == 17
42 if ok and invoke(2, 10) == 18 and invoke(3, 10) == 19 else 0
""")
    # Compile the consumer first using sources, then rebuild it with interfaces only.
    build("-c", "main.at", "-o", "first.o")
    for name in ("ops", "middle"):
        source = root / (name + ".at")
        build("-c", source.name, "--emit-c")
        source.unlink()
        code = (root / (name + ".o.c")).read_text()
        assert "at_lambda_" not in code and "at_bind_" not in code
    assert "=> ..." in (root / "ops.ati").read_text()  # add stays in ops.o
    run("first.o", "middle.o", "ops.o", "host.o")
    build("-c", "main.at", "--emit-c")
    run("main.o", "middle.o", "ops.o", "host.o")
    code = (root / "main.o.c").read_text()
    assert len(re.findall(r"static int64_t at_lambda_.*\)\n\{", code)) == 1
    assert len(re.findall(r"static int64_t at_callback_\d+_\d+\(", code)) == 4
    assert re.search(r"static struct at_closure_\d+ at_env_\d+\[4\];", code)

    # An unused registration needs no wrappers, even through a retained interface.
    entry.write_text('import add from "./ops"\nadd(40, 2)\n')
    build("-c", "main.at", "--emit-c")
    assert "at_bind_" not in (root / "main.o.c").read_text()
    run("main.o", "ops.o")

    entry.write_text('import schedule from "./middle"\nfor i from 0 to 0:\n    schedule(i)\n42\n')
    build("-c", "main.at")
    run("main.o", "middle.o", "ops.o", "host.o")
    entry.write_text('import schedule from "./middle"\nfor i from 0 to 100001:\n    schedule(i)\n42\n')
    build("-c", "main.at", error="static C callback wrappers exceed")

    # An uncalled function in the entry unit cannot lose the bound.
    entry.write_text("""import bind from "./ops"
import schedule from "./middle"
invoke := (i: I64, x: I64): I64
unused := (n: I64): Void =>
    for i from 0 to n:
        schedule(i)
bind(2)
invoke(0, 40)
""")
    build("-c", "main.at")
    run("main.o", "middle.o", "ops.o", "host.o")

    # Locate the loss of the bound in the consumer even across two interfaces.
    for body, line in [
        ("n: ~I64 := 1\nwhile n > 0:\n    schedule(n)\n    n -= 1", 4),
        ("again := (n: I64): Void =>\n    schedule(n)\n    again(n)\nagain(1)", 4),
        ("accept := (f: (I64): Void): Void\naccept(schedule)", 3),
    ]:
        entry.write_text('import schedule from "./middle"\n' + body + '\n0\n')
        error = build("-c", "main.at", error="cannot bound registrations")
        assert f"main.at:{line}:" in error, error

    # A library still diagnoses unsafe registrations before publishing its interface.
    for body, error in [
        ("for i from 0 to n:\n        bind(i)", "cannot bound registrations"),
        ("save(bind)", "cannot bound registrations"),
        ("args := {(x: I64): Void => bind(n + x)}\n    save(..args)", "cannot bound registrations"),
        ("ptr := &n\n    install((x: I64) => @ptr + x)", "retained C callback captures the address"),
    ]:
        (root / "unsafe.at").write_text(f"""import * from "./ops"
save := (f: (I64): Void): Void
configure := (n: I64): Void =>
    {body}
""")
        build("-c", "unsafe.at", error=error)

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    for folder in ("original", "checkout"):
        (root / folder).mkdir()
        (root / folder / "root.at").write_text('answer := () => 42\n')
    (root / "main.at").write_text('import answer from "dep"\nanswer()\n')
    build("-c", "original/root.at", "--package", "numbers", "original")
    # Without a sidecar the compiler has to compute the same id in a second tree.
    build("-c", "main.at", "--package", "app", ".", "--package", "numbers", "checkout",
          "--dep", "app", "dep", "numbers")
    run("main.o", "original/root.o")
