"""Compile-time callback parameters, indexed fields and checked structure spread."""
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as directory:
    root = Path(directory)
    entry = root / "main.at"

    def build(*args):
        subprocess.run([at, *args], cwd=root, timeout=15, check=True)

    def check(source, status=42):
        entry.write_text(dedent(source).strip() + "\n")
        build()
        result = subprocess.run([root / "main"], cwd=root, timeout=5)
        assert result.returncode == status, (result.returncode, source)

    # One library helper, two arities. Fetch a column just once per batch.
    # The first Position advances per row. Its parent and optional zoom stay put.
    batch = root / "batch.at"
    batch.write_text(dedent("""
        struct Column:
            data: ~Void@
            shared: Bool
            writable: Bool

        each := <F>(visit: F, columns: Column@, count: I64): Void =>
            Args := paramsof(visit)
            args: ~Args := {}
            for i, arg in fieldsof(args):
                T := typeof(@arg)
                P := typeof(arg)
                if (P == ~T@) != columns[i].writable:
                    return
                arg = P(columns[i].data)
            for _ from 0 to count:
                visit(..args)!
                for i, arg in fieldsof(args):
                    if arg and not columns[i].shared:
                        arg += 1
    """))
    entry.write_text(dedent("""
        import Column, each from "./batch"

        struct Position: x: ~I64
        struct Zoom: scale: I64

        increment := (p: ~Position@): Void => @p.x += 1

        test := (offset: I64): I64 =>
            update := (local: ~Position@, parent: Position@, zoom: Zoom@): Void =>
                factor := @zoom.scale if zoom else 1
                @local.x += @parent.x * factor + offset
            positions: ~Position[] := [{1}, {2}]
            parent: ~Position := {10}
            zoom: ~Zoom := {3}
            local: Column := {positions, false, true}
            shared: Column := {&parent, true, false}
            absent: Column[] := [local, shared, {0, true, false}]
            present: Column[] := [local, shared, {&zoom, true, false}]
            each(increment, &local, 2)
            each(update, absent, 2)
            each(update, present, 2)
            return 0 if positions[0].x == 46 and positions[1].x == 47 and parent.x == 10 else 1

        test(2)
    """))
    for profile in ("--debug", "--release"):
        build(profile, "--emit-c")
        subprocess.run([root / "main"], cwd=root, timeout=5, check=True)
        c = (root / "main.c").read_text()
        assert "paramsof(" not in c and "malloc(" not in c
    # Infallible specializations must emit the ordinary call, including for
    # captured callbacks and a spread whose fields change between calls.
    source = batch.read_text()
    batch.write_text(source.replace("visit(..args)!", "visit(..args)"))
    build("--release", "--emit-c")
    assert (root / "main.c").read_text() == c
    batch.write_text(source)
    build("-c", batch)
    batch.unlink()
    build("-c", entry)
    build("main.o", "batch.o", "-o", "client")
    subprocess.run([root / "client"], cwd=root, timeout=5, check=True)

    # Names, result type, captured values and failure contract are not inputs.
    # Inspecting a factory call must not run it.
    check("""
        alias Op = (I64, I64): I64
        struct Bad: code: I64
        fail := (left: I64, right: I64): Bool throws Bad => throw Bad{left + right}
        make := (n: ~I64@): Op =>
            @n += 1
            return (a: I64, b: I64) => a + b
        size := <T>() => sizeof(T)
        identity := <T>(x: T): T => x
        run := (): I64 =>
            calls: ~I64 := 0
            Args := paramsof(make(&calls))
            args: Args := {40, 2}
            if calls or paramsof(Op) != paramsof(fail) or Args != paramsof(typeof(fail)):
                return 1
            if size<paramsof(identity<I64>)>() != sizeof(I64):
                return 2
            handled := fail(..args) ?: Bad: (e: Bad) => e.code == 42
            return 42 if handled else 1
        run()
    """)

    # No dummy argument and no unresolved lambda in an empty expansion.
    check("""
        run := <F>(f: F): I64 =>
            Args := paramsof(F)
            args: ~Args := {}
            for i, arg in fieldsof(args):
                add := (n: I64) => n + arg + i
                return add(10)
            return f(..args)
        run(() => 42)
    """)

    # Nonempty expansions keep an independent index for each nested lambda.
    check("""
        total := (a: I64, b: I64) => a + b
        Args := paramsof(total)
        args: ~Args := {}
        for i, x in fieldsof(args):
            value := () => 20 + 2 * i
            x = value()
        total(..args)
    """)

    check("""
        alias In = (I64@): Void
        alias Out = (~I64@): Void
        alias Mix = (I64@, ~I64@): Void
        alias Reverse = (~I64@, I64@): Void
        ok := paramsof(In) != paramsof(Out) and paramsof(Mix) != paramsof(Reverse)
        42 if ok else 1
    """)

    check("""
        struct Pair: a: ~I64; b: ~I64
        p: ~Pair := {19, 20}
        for i, field in fieldsof(p):
            field += i + 1
        p.a + p.b
    """)

    for source, message in [
        ("A := paramsof(42)\n0", "paramsof requires a callable"),
        ("A := paramsof(I64)\n0", "paramsof requires a callable"),
        ("alias F = (I64): Bool\nparamsof(F)", "Type cannot be used as a runtime value"),
        ("alias F = (I64): Bool\nA := paramsof(F)\na: A := {_0 = 1}\n0", "positional initializers"),
        ("alias F = (I64, I64): Bool\nA := paramsof(F)\na: A := {1}\n0", "too few structure initializers"),
        ("alias F = (~I64@): Void\nA := paramsof(F)\nx := 1\na: A := {&x}\n0", "writable storage"),
        ("alias F = (I64@): Void\nA := paramsof(F)\na: ~A := {}\nfor p in fieldsof(a): @p = 0\n0", "writable storage"),
        ("alias F = (I64): Void\nA := paramsof(F)\na: A := {1}\nfor p in fieldsof(a): p = 0\n0", "writable storage"),
        ("a := {1, 2}\nfor i, x in fieldsof(a): i += x\n0", "writable storage"),
        ("alias F = (I64): Void\nA := paramsof(F)\na: A := {1}\nf := () => 0\nf(..a)", "too many arguments"),
        ("alias F = (): Void\nA := paramsof(F)\na: A := {}\nf := (n: I64) => n\nf(..a)", "too few arguments"),
        ("struct E: n: I64\nf := (): I64 throws E => throw E{1}\nA := paramsof(f)\na: A := {}\nf(..a)", "checked call requires"),
    ]:
        entry.write_text(source + "\n")
        result = subprocess.run([at], cwd=root, env={**os.environ, "CC": str(root / "absent-cc")},
                                capture_output=True, text=True, timeout=10)
        assert result.returncode == 1 and message in result.stderr, (source, result.stderr)
