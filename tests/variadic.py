"""Variadic parameters and calls to variadic C functions."""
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

    write("lib.at", """
        alias Arg = U8@ | I64
        sum := (xs: I64...): I64 =>
            t: ~I64 := 0
            for x in xs: t = t * 10 + x
            return t
        pick := (xs: I64...): I64 => xs[0] * 100 + xs[2]
        fixed := pick(1, 2, 3)
        size := <T>(xs: T...) => xs.count * sizeof(T)
        score := (label: U8@, args: Arg...): I64 =>
            n: ~I64 := I64(label[0])
            for a in args:
                n += match a:
                    U8@: (s) => I64(s[0]) * 1000
                    I64: (i) => i
            return n
    """)
    write("main.at", """
        import * as lib from "./lib"
        import * as stdio from "stdio"

        struct Odd: value: I64
        struct Pair:
            a: I64
            b: I64
        alias Test = (I64): Bool

        fact := (n: I64, rest: I64...): I64 =>
            if n == 0: return rest.count
            return fact(n - 1, ..rest) if n > 5 else fact(n - 1, n, 1)
        typed := (T: Type, xs: I64...): I64 => xs.count * sizeof(T)
        checked := (xs: I64...): I64 throws Odd =>
            for x in xs:
                if x % 2: throw Odd{x}
            return xs.count
        all := (n: I64, tests: Test...): Bool =>
            for t in tests:
                if not t(n): return false
            return true
        positive := (n: I64) => n > 0
        small := (n: I64) => n < 10
        pairs := (xs: Pair...): I64 =>
            t: ~I64 := 0
            for x in xs: t += x.a * x.b
            return t
        bytes := (xs: U8...) => xs.count + I64(xs[0])
        forward := (label: U8@, xs: I64...) => lib.sum(..xs)
        next := (p: ~I64@): I64 =>
            @p += 1
            return @p

        test "values":
            assert lib.fixed == 103
            assert lib.sum() == 0
            assert lib.sum(4,) == 4
            assert forward("x", 4, 5) == 45
            assert forward("x") == 0
            xs := [7, 8, 9]
            assert lib.sum(..xs) == 789
            assert lib.sum(..xs[1 to]) == 89
            assert forward("x", ..xs) == 789
        test "types":
            assert lib.size(1, 2) == 16
            assert lib.size(U8(1), U8(2), U8(3)) == 3
            assert lib.size<U8>(1, 2) == 2
            assert lib.size<I64>() == 0
            assert typed(U8, 1, 2) == 2
            assert lib.score("a") == 97
            assert lib.score("a", "b", 3, "c") == 197100
            assert pairs({1, 2}, {a = 3, b = 4}) == 14
            assert bytes(200, b"a") == 202
        test "functions":
            assert all(3, positive, small) and not all(30, positive, small)
            f := lib.sum
            assert f([1, 2]) == 12
            assert fact(3) == 2
        test "order and nesting":
            n: ~I64 := 0
            assert lib.sum(next(&n), n, next(&n)) == 112
            assert lib.sum(lib.sum(1, 2), lib.sum(3)) == 123
        test "failures":
            assert checked(2, 4)? == 2
            x := checked(2, 5, 7) ?:
                Odd: (e: Odd) => e.value
            assert x == 5
        test "loop":
            total: ~I64 := 0
            for i from 0 to 4:
                if i == 1: continue
                total += lib.sum(i, 1)
            assert total == 53
        test "c":
            buffer: ~CChar[] := "................................"
            a: ~CInt := 0
            b: ~CInt := 0
            f: Float := 1.5
            n := stdio.snprintf(buffer, 32, "%d-%d %s %.1f %c", CInt(4), CInt(5), "hi", f, b"x")
            assert n == 12
            assert stdio.sscanf(buffer, "%d-%d", &a, &b) == 2
            assert a == 4 and b == 5
            stdio.printf("%s|%d|%lld|%d\\n", buffer, true, CLongLong(-7), n > 2)
            stdio.printf("plain %%\\n")
            stdio.fprintf(stdio.stdout, "%u %x\\n", CUInt(3), CUInt(255))
    """)
    for flags in ((), ("--release",)):
        result = run(at, "--test", "main.at", *flags)
        assert "warning" not in result.stderr, result.stderr
        assert "4-5 hi 1.5 x|1|-7|1\nplain %\n3 ff\nok c\n" in run(root / "main-test").stdout

    # A mismatched format is reported at its At line.
    write("format.at", 'import * as stdio from "stdio"\n\ntest "x": stdio.printf("%s\\n", CInt(3))\n')
    assert "format.at:3" in run(at, "--test", "format.at").stderr

    # Separate compilation reads both forms from the interface.
    (root / "app").mkdir()
    write("app/main.at", 'import * as lib from "../lib"\nimport * as ext from "../ext"\n'
                    'ext.total(CInt(2), 40, 2) + lib.sum(1, 2) + lib.size(1) - 20\n')
    write("ext.at", "total := (n: CInt, ...): I64\n")
    write("ext.c", """
        #include <stdarg.h>
        #include <stdint.h>
        int64_t total(int n, ...) {
            va_list args; int64_t t = 0;
            va_start(args, n);
            while (n--) t += va_arg(args, int64_t);
            va_end(args);
            return t;
        }
    """)
    run("cc", "-c", "ext.c", "-o", "ext-c.o")
    run(at, "app/main.at", "--link-object", "ext-c.o", "-o", "whole")
    run(root / "whole", status=42)
    for name in ("lib", "ext", "app/main"):
        run(at, "-c", f"{name}.at")
    assert "values" not in (root / "lib.ati").read_text() and "I64..." in (root / "lib.ati").read_text()
    run(at, "app/main.o", "lib.o", "ext.o", "ext-c.o", "-o", "parts")
    run(root / "parts", status=42)

    prefix = ('import * as stdio from "stdio"\nstruct P: a: I64; b: I64\n'
              'sum := (xs: I64...) => xs.count\nadd := (a: I64, b: I64) => a + b\n'
              'same := <T>(xs: T...) => xs.count\nafter := (a: I64, xs: I64...) => a + xs.count\n')
    for source, error in [
        ("f := (xs: I64..., n: I64) => n", "a variadic parameter must be the last one"),
        ("f := (xs: ~I64...) => 0", "a variadic parameter is read-only"),
        ("f := (xs: U8@ | I64...) => 0", "needs a type alias for its variant type"),
        ("f := ((xs: I64...) => 0)", "a variadic parameter requires a named function"),
        ("f := (a: I64, ...): I64 => a", "only an external C function can end with '...'"),
        ("f := (xs: I64...): I64", "without a name or type"),
        ("f := (...): I64", "'...' follows the named parameters"),
        ("f := (a: I64, ..., b: I64): I64", "'...' must end the parameter list"),
        ("sum(1, \"x\")", "unexpected pointer value"),
        ("same(1, \"x\")", "inferred array elements must have the same type"),
        ("same([1, \"x\"])", "inferred array elements must have the same type"),
        ("same()", "cannot infer generic type parameter 'T'"),
        ("after()", "too few arguments"),
        ("sum(1, ..[2, 3])", "a spread must supply every variadic argument"),
        ("after(..[2, 3])", "a spread must supply every variadic argument"),
        ("sum(..[2, 3], 1)", "a spread must be the last argument"),
        ("sum(..P{1, 2})", "expected"),
        ("add(1, ..P{1, 2})", "a structure spread must supply the entire argument list"),
        ("g := sum\ng(1, 2)", "too many arguments"),
        ("stdio.printf()", "too few arguments"),
        ('stdio.printf("x", P{1, 2})', "a variadic C argument must be"),
        ('xs := [1, 2]\nstdio.printf("x", xs[0 to 1])', "a variadic C argument must be"),
        ('stdio.printf("x", 18446744073709551615)', "exceeds I64 range"),
        ('stdio.printf(..["x"])', "a variadic C function does not accept a spread"),
        ("g := stdio.printf", "a variadic C function requires a direct call"),
    ]:
        write("main.at", prefix + source + "\n0\n")
        result = run(at, status=1)
        assert error in result.stderr, (source, result.stderr)
