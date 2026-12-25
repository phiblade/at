"""Test blocks, assertions and the programs built by atc --test."""
import os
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

    write("math.at", """
        import * as stdlib from "stdlib"

        struct Odd: value: I64
        calls: ~I64 := 0
        add := (a: I64, b: I64) => a + b
        half := (n: I64): I64 throws Odd =>
            assert n < 100
            if n % 2: throw Odd{n}
            return n / 2
        next := (): I64 =>
            calls += 1
            return calls

        test "adds":
            inc := (x: I64) => add(x, 1)
            assert inc(4) == 5
            assert stdlib.abs(-3) == 3 and not false
            assert next() == 1
        test "separate state": assert next() == 1
        test "wrapped":
            assert add(2,
                       3) == 6  # The report joins this.
        test "uncaught": half(3)?
        test "in a function": half(200)!
        test "catches":
            x := half(3) ?:
                Odd: (e: Odd) => e.value
            assert x == 3
        test "values":
            for i from 0 to 9:
                if i < 2: continue
                assert Float(i) != 2.0
        test "unsigned": assert U8(200) < b"a"
        test "flag":
            ok := false
            assert ok != false
        test "plain": assert add(1, -1), 
        test "last": assert "??" == "\\"%d"
    """.replace("assert add(1, -1), \n", "assert add(1, -1)\n"))
    for flags in ((), ("--release",)):
        run(at, "--test", "math.at", *flags)
        names = run(root / "math-test", "--list").stdout.splitlines()
        assert names == ["adds", "separate state", "wrapped", "uncaught", "in a function", "catches",
                         "values", "unsigned", "flag", "plain", "last"]
        for name, error in [
            ("adds", None), ("separate state", None), ("catches", None),
            ("wrapped", "math.at:21: assertion failed: add(2, 3) == 6\n  left: 5\n  right: 6\n"),
            ("uncaught", "uncaught Odd"),
            ("in a function", "math.at:7: assertion failed: n < 100\n  left: 200\n  right: 100\n"),
            ("values", "assertion failed: Float(i) != 2.0\n  left: 2\n  right: 2\n"),
            ("unsigned", 'assertion failed: U8(200) < b"a"\n  left: 200\n  right: 97\n'),
            ("flag", "assertion failed: ok != false\n  left: false\n  right: false\n"),
            ("plain", "math.at:37: assertion failed: add(1, -1)\n"),
            ("last", 'assertion failed: "??" == "\\"%d"\n  left: '),
        ]:
            result = run(root / "math-test", str(names.index(name) + 1), status=1 if error else 0)
            assert (error or "") in result.stderr and bool(error) == bool(result.stderr), (name, result.stderr)
        # Without a number the tests share a process, and the first failure stops it.
        result = run(root / "math-test", status=1)
        assert result.stdout == "ok adds\n" and "left: 2\n" in result.stderr, result
    run(root / "math-test", "12", status=2)

    # Ordinary builds drop assertions and tests, but an import only they use is not unused.
    write("main.at", """
        import * as math from "./math"
        import * as stdio from "stdio"
        n := math.half(200) ?:
            math.Odd: 0
        assert math.next() == 7
        test "entry":
            assert math.add(1, 1) == 2
            stdio.puts("from the entry test")
        n - 58 - math.next() + 1
    """)
    for flags in ((), ("--release",)):
        result = run(at, "--emit-c", *flags)
        assert "unused import" not in result.stderr, result.stderr
        generated = (root / "main.c").read_text()
        assert "at_assert" not in generated and "at_test" not in generated and "entry test" not in generated
        run(root / "main", status=42)
    run(at, "--test", "main.at", "-o", "entry")
    assert run(root / "entry").stdout == "from the entry test\nok entry\n"
    run(root / "main", status=42)

    # A tested file can be part of an import cycle, and 'test' stays an ordinary name.
    write("a.at", 'import * as b from "./b"\none := () => 1\ntest "cycle": assert b.two() == 2\n')
    write("b.at", 'import * as a from "./a"\ntwo := () => a.one() + 1\ntest := 1\ntest "other": assert false\n')
    run(at, "--test", "a.at")
    assert run(root / "a-test").stdout == "ok cycle\n"

    # Placeholders, compile-time evaluation and separate compilation.
    write("c.at", """
        positive := (n: I64): I64 =>
            assert n > 0
            return n
        limit := positive(2)
        test "deferred":
            x: I64 := ?v
            v = limit
            assert x == 2
    """)
    run(at, "--test", "c.at")
    run(root / "c-test")
    run(at, "-c", "c.at")
    assert "assert false" not in (root / "c.ati").read_text()
    write("bad.at", (root / "c.at").read_text().replace("positive(2)", "positive(-2)"))
    assert "assertion failed while evaluating" in run(at, "--test", "bad.at", status=1).stderr
    run(at, "-c", "bad.at")

    for source, error in [
        ("test \"\": assert true", "a test needs a name"),
        ("test \"a\\n\": assert true", "cannot contain escapes"),
        ("test \"a\": assert true\ntest \"a\": assert true", "duplicate test name"),
        ("test \"a\"\n    assert true", "expected ':' after the test name"),
        ("test \"a\": return", "return requires a function"),
        ("test \"a\":\n    x: ~I64 := 0\n    assert x = 1", "an assertion cannot assign"),
        ("test \"a\": assert missing", "unknown name"),
        ("one := 1\n", "no tests in bad.at"),
        ("puts(1)\ntest \"a\": assert true", "expected a declaration or import"),
        ("f := (n: I64): I64 =>\n    assert n\ntest \"a\": f(1)", "explicit return"),
    ]:
        write("bad.at", source + "\n")
        assert error in run(at, "--test", "bad.at", status=1).stderr, source
    # An assertion's types are checked even though the build leaves it out.
    write("main.at", "assert missing\n0\n")
    assert "unknown name" in run(at, status=1).stderr
    for args in (["--test"], ["--test", "-c", "a.at"], ["--test", "a.txt"]):
        assert "--test" in run(at, *args, status=1).stderr
