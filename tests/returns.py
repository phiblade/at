from pathlib import Path
import os
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as temp:
    root = Path(temp)

    def check(source, expected=42, error=None):
        (root / "main.at").write_text(dedent(source).strip() + "\n")
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        build = subprocess.run([at], cwd=root, env=env, capture_output=True, text=True)
        if error:
            assert build.returncode == 1 and error in build.stderr, (source, build.stderr)
        else:
            assert build.returncode == 0, (source, build.stderr)
            run = subprocess.run([root / "main"], cwd=root, capture_output=True, timeout=5)
            assert run.returncode == expected, (source, run.returncode, run.stderr)

    check("""
        function scan(n: I64) => I64:
            for i from 0 to 10:
                if i == n: return i
            -1
        function bump(p: ~I64@) => Void:
            unless p@ > 0: return
            p@ += 1
        n: ~I64 := 0
        bump(&n)
        42 if n == 0 and scan(3) == 3 and scan(11) == -1
    """)
    check("""
        function identity(T: Type): return sizeof(T)
        function next(n: I64):
            if n: return next(n - 1)
            42
        function value(flag: Bool):
            if flag: return next(2)
            false
        v := value(true)
        match v:
            I64: (i: I64): I64 => return i if identity(U8) == 1
            _: 0
    """)
    check("""
        structure Point: x: I64
        function point(flag: Bool): if flag: return Point{42}
        point(true).x + point(false).x
    """)
    check("""
        function projected(flag: Bool): 2 * (if flag: return 42
        else: 10)
        projected(true) + projected(false) - 20
    """)
    check("""
        function proc(): return
        f := (x: I64) => return x + 1
        function matched(x: I64) => I64:
            v := match x:
                _: (i: I64) =>
                    if i: return i
                    0
            v + 1
        proc()
        matched(f(40))
    """)
    check("""
        function descend(n: I64): if n: return descend(n - 1)
        42 + descend(3)
    """)
    check("""
        structure E: n: I64
        function bad() => Void: throw E{1}
        function f() => Void:
            match 1:
                _: (): Void => return
            bad() ?:
                E: (): Void => return
        f()
        42
    """)
    # A protected call starts its cleanup scope before evaluating its arguments.
    check("""
        structure E: n: I64
        function may(n: I64) => I64:
            if n == 0: throw E{n}
            n
        function f(p: ~I64@) => I64:
            may(if p@: return p@
            else: 1) ?:
                *: p@ += 10
        n: ~I64 := 16
        got := f(&n)?
        got + n
    """)
    # Return operands are evaluated once and captured before cleanup mutates them.
    check("""
        function take(p: ~I64@) => I64: p@ += 1; p@
        function f(p: ~I64@) => I64:
            match 1:
                _:
                    match 1:
                        _: return take(p)
                        *: p@ += 2
                *: p@ *= 10
        n: ~I64 := 1
        got := f(&n)
        n + got
    """)
    check("""
        structure E: n: I64
        function fail(n: I64) => I64: throw E{n}
        function inner(p: ~I64@) => I64:
            fail(20) ?:
                E: return p@ * 2
                *: p@ += 1
            0
        function outer(p: ~I64@) => I64:
            match 0:
                _: return inner(p)
                *: p@ += 10
        n: ~I64 := 10
        got := outer(&n)
        got + n + 1
    """)
    # An inline handler lambda exits just its arm. The calling function continues.
    check("""
        structure E: n: I64
        function fail() => I64: throw E{40}
        function f() => I64:
            value := fail() ?:
                E: (e: E) => return e.n
            value + 2
        f()
    """)
    check("""
        structure E: n: I64
        function fail(n: I64) => I64: throw E{n}
        function f() => I64:
            match 0:
                _: return 4
                *: fail(42)?
        f() ?: E: (e: E) => e.n
    """)
    # Returning out of cleanup replaces a success, while an escaping
    # exception keeps priority and can be recovered outside the cleanup.
    check("""
        structure E: n: I64
        function fail() => I64: throw E{22}
        function f() => I64:
            fail() ?:
                *: return 0
        function g() => I64:
            match 0:
                _: return 2
                *: return 20
        n := f() ?: E: (e: E) => e.n
        n + g()
    """)
    for source, error in [
        ("return 42", "return requires a function or lambda"),
        ("function f() => Void: return 42", "requires a bare return"),
        ("function f() => I64: return", "return requires a value"),
        ("function f(n: I64):\n    if n: return\n    1", "bare return"),
        ("function f() => I64: return \"wrong\"", "expected"),
        ("function f(): return\nv := f()", "Void call"),
        ("function f(p: ~I64@): return p@ += 1", "assignment cannot supply"),
        ("function f(x: I64) => I64@:\n    if x: return &x\n    0", "value parameter"),
    ]:
        check(source, error=error)
