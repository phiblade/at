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
        scan := (n: I64): I64 =>
            for i from 0 to 10:
                if i == n: return i
            return -1
        bump := (p: ~I64@): Void =>
            unless p@ > 0: return
            p@ += 1
        n: ~I64 := 0
        bump(&n)
        42 if n == 0 and scan(3) == 3 and scan(11) == -1 else 0
    """)
    check("""
        identity := (T: Type): I64 => return sizeof(T)
        next := (n: I64): I64 =>
            if n: return next(n - 1)
            return 42
        value := (flag: Bool): I64 | Bool =>
            if flag: return next(2)
            return false
        v := value(true)
        match v:
            I64: (i: I64): I64 => return i if identity(U8) == 1 else 0
            _: 0
    """)
    check("""
        struct Point: x: I64
        point := (flag: Bool): Point =>
            if flag: return Point{42}
            return Point{0}
        point(true).x + point(false).x
    """)
    check("""
        projected := (flag: Bool): I64 => return 2 * (if flag: return 42
        else: 10)
        projected(true) + projected(false) - 20
    """)
    check("""
        proc := (): Void => return
        f := (x: I64): I64 => return x + 1
        matched := (x: I64): I64 =>
            v := match x:
                _: (i: I64): I64 =>
                    if i: return i
                    return 0
            return v + 1
        proc()
        matched(f(40))
    """)
    check("""
        descend := (n: I64): I64 =>
            if n: return descend(n - 1)
            return 0
        42 + descend(3)
    """)
    check("""
        struct E: n: I64
        bad := (): Void throws E => throw E{1}
        f := (): Void =>
            match 1:
                _: (): Void => return
            bad() ?:
                E: (): Void => return
        f()
        42
    """)
    # A protected call starts its cleanup scope before evaluating its arguments.
    check("""
        struct E: n: I64
        may := (n: I64): I64 throws E =>
            if n == 0: throw E{n}
            return n
        f := (p: ~I64@): I64 throws E =>
            return may(if p@: return p@
            else: 1) ?:
                *: p@ += 10
        n: ~I64 := 16
        got := f(&n)?
        got + n
    """)
    # Return operands are evaluated once and captured before cleanup mutates them.
    check("""
        take := (p: ~I64@): I64 => p@ += 1; return p@
        f := (p: ~I64@): I64 =>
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
        struct E: n: I64
        fail := (n: I64): I64 throws E => throw E{n}
        inner := (p: ~I64@): I64 =>
            fail(20) ?:
                E: return p@ * 2
                *: p@ += 1
            return 0
        outer := (p: ~I64@): I64 =>
            match 0:
                _: return inner(p)
                *: p@ += 10
        n: ~I64 := 10
        got := outer(&n)
        got + n + 1
    """)
    # An inline handler lambda exits just its arm. The calling function continues.
    check("""
        struct E: n: I64
        fail := (): I64 throws E => throw E{40}
        f := (): I64 =>
            value := fail() ?:
                E: (e: E): I64 => return e.n
            return value + 2
        f()
    """)
    check("""
        struct E: n: I64
        fail := (n: I64): I64 throws E => throw E{n}
        f := (): I64 throws E =>
            match 0:
                _: return 4
                *: fail(42)?
        f() ?: E: (e: E) => e.n
    """)
    # Returning out of cleanup replaces a success, while an escaping
    # exception keeps priority and can be recovered outside the cleanup.
    check("""
        struct E: n: I64
        fail := (): I64 throws E => throw E{22}
        f := (): I64 throws E =>
            fail() ?:
                *: return 0
        g := (): I64 =>
            match 0:
                _: return 2
                *: return 20
        n := f() ?: E: (e: E) => e.n
        n + g()
    """)
    for source, error in [
        ("return 42", "return requires a function or lambda"),
        ("f := (): Void => return 42", "requires a bare return"),
        ("f := (): I64 => return", "return requires a value"),
        ("f := (n: I64): I64 =>\n    if n: return\n    return 1", "return requires a value"),
        ("f := (): I64 => return \"wrong\"", "expected"),
        ("f := (): Void => return\nv := f()", "Void call"),
        ("f := (p: ~I64@): I64 => return p@ += 1", "assignment cannot supply"),
        ("f := (x: I64): I64@ =>\n    if x: return &x\n    return 0", "value parameter"),
    ]:
        check(source, error=error)

    # Result visibility is lexical. Wrapping a single expression across lines
    # or returning a separately annotated lambda keeps the outer result inferable.
    check("""
        select := (n: I64) =>
            match n:
                0: 0
                _: (v) => v + 1
        factory := () => (): I64 =>
            base := 40
            return select(base)
        add := (x: I64, y: I64) => x + y
        total := () => add(
            factory()(),
            1,
        )
        total()
    """)
    needs_result = "declare a result type"
    for source in [
        "f := () => x := 42; x",
        "f := () => return 42",
        "f := () => return",
        "f := () => if true: return 42",
        "f := () => match 1:\n  _: x := 42; x",
        "f := () => 2 + (if true: x := 40; x\nelse: 0)",
        "alias F = (): I64\nf: F := () => x := 42; x",
        "f := (): I64 => match 1: _: () => x := 42; x",
        "g := (T: Type) => x := sizeof(T); x",
    ]:
        check(source, error=needs_result)
    check("sink := (): Void => return\nf := () => sink()", error="Void")
    check("f := () => match 1: _: (): Void => return", error=needs_result)

    # The implicit result rule is the same for named functions, local lambdas,
    # and match or handler lambdas. Semicolons still separate statements.
    needs_return = "explicit return"
    for source in [
        "f := (): I64 => x := 42; x",
        "f := (): I64 =>\n    x := 42\n    x",
        "f := (n: I64): I64 =>\n    if n: return n\n    0",
        "f := (n: I64): I64 => if n: return n",
        "f := (n: I64): I64 =>\n    if n: return n\n    else: 42",
        "f := (): I64 => match 1:\n    _: n := 42; n",
        "f := (): I64 =>\n    n := 42\n    match n:\n        _: (): I64 => return n",
        "g := (): I64 =>\n    f := (): I64 => x := 42; x\n    return f()",
        "alias F = (): I64\nf: F := (): I64 => x := 42; x",
        "f := <T>(x: T): T => y := x; y\nf(42)",
        "match 1: _: (): I64 => x := 42; x",
        "struct E: n: I64\nfail := (): I64 throws E => throw E{42}\n"
        "fail() ?: E: (e): I64 => n := e.n; n",
        "struct E: n: I64\nf := (): I64 throws E => 42\n"
        "g := (): I64 => f() ?: E: return 0",
    ]:
        check(source, error=needs_return)

    # All paths can leave directly. An explicit return can also wrap a
    # value-producing match whose arms have local statements.
    check("""
        struct Missing: n: I64
        read := (n: I64): I64 throws Missing =>
            match n:
                0: throw Missing{20}
                _: return n
        choose := (n: I64): I64 =>
            if n:
                return n
            else:
                return read(n) ?: Missing: (err): I64 =>
                    recovered := err.n
                    return recovered
        answer := (): I64 =>
            n := choose(0)
            return match n:
                20:
                    next := n + 2
                    next + choose(n)
                _: 0
        answer()
    """)
    # A Void annotation deliberately discards the call's integer result.
    check("""
        alias Effect = Void
        increment := (n: ~I64@): I64 => @n += 1; return @n
        bump := (n: ~I64@): Void => increment(n)
        twice := (n: ~I64@): Effect =>
            bump(n)
            bump(n)
        n: ~I64 := 40
        twice(&n)
        n
    """)
