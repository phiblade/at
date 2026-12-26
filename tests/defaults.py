"""Declared defaults for structure members."""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as temp:
    root = Path(temp)

    def write(name, source):
        (root / name).write_text(dedent(source).lstrip())

    def run(*args, status=0):
        result = subprocess.run(args, cwd=root, capture_output=True, text=True, timeout=20)
        assert result.returncode == status, (args, result.returncode, result.stdout, result.stderr)
        return result

    write("limits.at", "SIDE := 160\n")
    write("win.at", """
        import * as limits from "./limits"
        BASE := 600
        scale := (n: I64) => n * 2
        shared: ~I64 := 7
        enum Mode from 1 to 3: Windowed; Full
        alias Title = U8@ | I64
        alias Fn = (I64): I64
        struct Point: x: ~I64 = 3; y: ~I64
        struct Window:
            width: ~I64 = scale(limits.SIDE) * 2
            height: I64 = BASE - 120
            mode: Mode = Full
            name: CChar@ = "At"
            ratio: F32 = 1.5
            origin: Point
            corner: Point = {y = 9}
            cells: ~I64[3] = [1, 2, 3]
            points: Point[2]
            title: Title = "t"
            apply: Fn = scale
            address: ~I64@ = &shared
            next: Window@
            plain: I64
        main: Window := {width = 1}
        make := (): Window => {plain = 4}
        inner := main.points[1].x + main.corner.y
    """)
    write("main.at", """
        import * as win, Point, Window from "./win"

        struct Outer: window: ~Window; id: ~I64
        struct Failed: code: I64 = 42; detail: Point
        struct Inner: value: I64
        area := (w: Window): I64 => w.width * w.height
        same := <T>(value: T): T => value
        fail := (): I64 throws Inner => throw Inner{1}
        wrap := (): I64 throws Failed => fail() ?: Inner: Failed
        point := (p: Point, n: I64) => p.x + n
        fresh := <F>(f: F): I64 =>
            Args := paramsof(f)
            args: ~Args := {}
            return f(..args)

        test "omitted":
            w: ~Window := {height = 5}
            assert w.width == 640
            assert w.height == 5
            assert w.mode == win.Full
            assert w.name[0] == 65 and w.name[2] == 0
            assert w.ratio == 1.5
            assert w.origin.x == 3 and w.origin.y == 0
            assert w.corner.x == 3 and w.corner.y == 9
            assert w.cells[0] == 1 and w.cells[2] == 3
            assert w.points[0].x == 3 and w.points[1].x == 3
            assert w.title is U8@
            assert w.apply(4) == 8
            assert w.address@ == 7
            assert w.next == 0 and w.plain == 0
        test "copies":
            a: ~Window := {}
            a.cells[2] = 9
            a.width = 1
            b := Window{}
            assert b.cells[2] == 3 and b.width == 640
        test "contexts":
            assert area({}) == 640 * 480
            assert area({width = 1, height = 2}) == 2
            assert win.make().plain == 4 and win.make().width == 640
            assert same(Window{}).width == 640
            o: Outer := {id = 1}
            assert o.window.width == 640 and o.window.points[1].x == 3
            many: Window[2] := [{}, {width = 2}]
            assert many[0].width == 640 and many[1].height == 480
            pair := {left = Point{}, right = Point{x = 1}}
            assert pair.left.x == 3 and pair.right.x == 1
            assert fresh(point) == 3
        test "positional":
            p := Point{7, 8}
            assert p.x == 7 and p.y == 8
        test "module data":
            assert win.main.width == 1 and win.main.height == 480 and win.main.points[0].x == 3
            assert win.inner == 12
        test "exceptions":
            assert (wrap() ?: Failed: (e: Failed) => e.code + e.detail.x) == 45
    """)
    for flags in ((), ("--release",)):
        assert "warning" not in run(at, "--test", "main.at", *flags).stderr
        assert run(root / "main-test").stdout.count("ok ") == 6

    # An interface carries the defaults, including names private to its file.
    (root / "app").mkdir()
    write("app/main.at", """
        import Window from "../win"
        w: Window := {plain = 2}
        w.plain + w.points[1].x + w.apply(5) + w.corner.y + w.address@ if w.width == 640 else 0
    """)
    run(at, "app/main.at", "-o", "whole")
    run(root / "whole", status=31)
    for name in ("limits", "win", "app/main"):
        run(at, "-c", f"{name}.at")
    for name in ("limits", "win"):
        (root / f"{name}.at").unlink()
    run(at, "-c", "app/main.at")
    run(at, "app/main.o", "win.o", "limits.o", "-o", "parts")
    run(root / "parts", status=31)

    for source, error in [
        ("struct A: x: I64 = true and 2.5", "expected type"),
        ("struct A: x: U8 = 256", "integer literal outside U8 range"),
        ("struct A: x: I64 = missing", "unknown name"),
        ("struct A: x: I64[2] = [1, 2, 3]", "array"),
        ("struct A: x: I64 =", "expected an expression"),
        ("struct A: x: I64 = ?later", "placeholder"),
        ("struct A: x: I64 = A{}.x", "cyclic"),
        ("struct A: x: I64; y: I64 = x", "unknown name"),
        ("f := (): I64\nstruct A: x: I64 = f()", "module initializer requires runtime execution"),
        ("f := (): I64 =>\n    n: ~I64 := 0\n    while n < 3: n += 1\n    return n\nstruct A: x: I64 = f()", "runtime execution"),
        ("enum E from 1 to 2: B\nstruct A: x: I64 = 1; e: E\na: A := {}\na.x", "field 'e' requires an explicit initializer"),
        ("struct A: x: I64 = 1; y: I64 = 2\na := A{5}\na.x", "too few structure initializers"),
        ("f := (x: I64 = 1) => x\nf()", "expected"),
        ("a := (): I64 => throw E{}\nstruct E: x: I64 = 1\n0", "throws"),
    ]:
        write("main.at", source + "\n0\n")
        assert error in run(at, status=1).stderr, source
    write("native.at", 'header "stdlib.h"\ntype div_t: quot: CInt = 1; rem: CInt\n')
    write("main.at", 'import * as n from "./native"\nd: n.div_t := {}\nd.quot\n')
    assert "a native record cannot declare field defaults" in run(at, status=1).stderr
