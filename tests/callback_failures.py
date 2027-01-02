"""A function that fails in fewer ways fits a callable type that allows more."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

PRELUDE = """\
struct Bad: n: I64
struct Worse: n: I64
alias Plain = (I64): I64
alias Reader = (I64): I64 throws Bad
alias Risky = (I64): I64 throws Bad, Worse!
struct Slot: read: Reader = inc; n: I64 = 41
inc := (n: I64) => n + 1
fail := (n: I64): I64 throws Bad =>
    if n > 1: throw Bad{n}
    return n
use := (read: Reader, n: I64): I64 throws Bad => read(n)?
risk := (read: Risky, n: I64): I64 => read(n) !:
    Bad: (e) => e.n
    Worse: (e) => e.n
"""

# Each program exits with 42.
ACCEPTED = {
    "named function": "use(inc, 41) ?_: 0",
    "lambda": "use((n: I64) => n * 2, 21) ?_: 0",
    "fewer, but some": "risk(fail, 42)",
    "capturing lambda": """
        go := (k: I64): I64 => use((n: I64): I64 => n + k, 2) ?_: 0
        go(40)
    """,
    "local closure": """
        go := (k: I64): I64 =>
            add := (n: I64): I64 => n + k
            return use(add, 2) ?_: 0
        go(40)
    """,
    "local closure that panics": """
        explode := (n: I64): I64 throws Worse! => panic Worse{n}
        go := (k: I64): I64 =>
            f := (n: I64): I64 throws Worse! => explode(n + k)!
            return risk(f, 2)
        go(40)
    """,
    "callable parameter": """
        go := (f: Plain): I64 => use(f, 41) ?_: 0
        go(inc)
    """,
    "reassigned local": """
        go := (): I64 =>
            f: ~Plain := inc
            first := use(f, 1) ?_: 0
            f = (n: I64) => n * 40
            return first + (use(f, 1) ?_: 0)
        go()
    """,
    "assignment": """
        go := (): I64 =>
            f: ~Reader := inc
            first := f(1) ?_: 0
            f = (n: I64) => n * 20
            return first + (f(2) ?_: 0)
        go()
    """,
    "field and member default": """
        s := Slot{}
        t := Slot{read = (n: I64) => n}
        (s.read(s.n) ?_: 0) + (t.read(0) ?_: 9)
    """,
    "array": """
        fs: Reader[3] := [inc, (n: I64) => n + 2, fail]
        total: ~I64 := 0
        for f in fs: total += f(13) ?: Bad: (e) => e.n
        total
    """,
    "return and conditional": """
        pick := (i: I64): Reader =>
            if i == 0: return inc
            return fail if i == 1 else (n: I64): I64 => n
        (pick(0)(20) ?_: 0) + (pick(1)(1) ?_: 0) + (pick(2)(20) ?_: 0)
    """,
    "one adapter per contract": """
        a: Reader := inc
        b: Reader := inc
        c: Risky := inc
        d: Risky := a
        42 if a == b and (c(1) !_: 0) == 2 and (d(1) !_: 0) == 2 else 0
    """,
    "generic signature": """
        apply := <T>(x: T, f: (T): T throws Bad): T throws Bad => f(x)?
        go := (k: I64): I64 => apply(2, (n: I64): I64 => n + k) ?_: 0
        (apply(20, inc) ?_: 0) + go(19)
    """,
    "generic function parameter keeps its contract": """
        run := <F>(f: F): I64 => f(41)
        run(inc)
    """,
    "variadic": """
        all := (fs: Reader...): I64 throws Bad =>
            total: ~I64 := 0
            for f in fs: total += f(1)?
            return total
        all(inc, (n: I64) => n + 39) ?_: 0
    """,
    "recursive callee with a capture": """
        twice := (f: Reader, n: I64): I64 throws Bad => f(f(n)?)?
        four := (f: Reader, n: I64): I64 throws Bad => twice(f, twice(f, n)?)?
        go := (k: I64): I64 => four((n: I64): I64 => n + k, 2) ?_: 0
        go(10)
    """,
    "inferred result declared later": """
        go := (): I64 => use(later, 41) ?_: 0
        later := (n: I64) => middle(n)
        middle := (n: I64) => n + 1
        go()
    """,
    "first use in unevaluated and unused code": """
        unused := (): I64 => use(inc, 1) ?_: 0
        size := sizeof(use(inc, 1) ?_: 0)
        (use(inc, 41) ?_: 0) + size - 8
    """,
    "void result": """
        alias Action = (~I64@): Void throws Bad
        act := (f: Action, p: ~I64@): Void throws Bad => f(p)?
        add := (p: ~I64@): Void => @p += 21
        total: ~I64 := 0
        act(add, &total) ?_: 0
        act((p: ~I64@): Void => add(p), &total) ?_: 0
        total
    """,
    "structure result": """
        struct Pair: x: I64; y: I64
        join := (f: (Pair): Pair throws Bad): I64 throws Bad =>
            r := f({2, 40})?
            return r.x + r.y
        swap := (p: Pair): Pair => {p.y, p.x}
        join(swap) ?_: 0
    """,
    "variadic source": """
        count := (xs: I64...): I64 => xs.count + xs[1]
        call := (f: (I64[]@): I64 throws Bad): I64 throws Bad => f([1, 39, 2])?
        call(count) ?_: 0
    """,
    "C function": """
        import * as stdlib from "stdlib"
        call := (f: (CInt): CInt throws Bad): CInt throws Bad => f(CInt(-42))?
        call(stdlib.abs) ?_: CInt(0)
    """,
}

DIFFER = "throws contracts differ"
REJECTED = {
    "more failures": ("f: Plain := fail", DIFFER),
    "another failure": ("alias Other = (I64): I64 throws Worse\nf: Other := fail", DIFFER),
    "checked is not panic": ("alias Panics = (I64): I64 throws Bad!\nf: Panics := fail", DIFFER),
    "lambda must declare": ("use((n: I64): I64 => fail(n)?, 1) ?_: 0", "must be handled or declared in throws"),
    "caller must handle": ("use(inc, 1)", "requires '?'"),
    "parameters": ("use((n: I32): I64 => 1, 1) ?_: 0", "parameter 1 expects"),
    "results": ("use((n: I64) => n > 1, 1) ?_: 0", "result types differ"),
    "result inferred later": ("go := (): I64 => use(later, 1) ?_: 0\nlater := (n: I64) => n > 1\ngo()",
                              "result types differ"),
    "field source": ("struct S: f: Plain\ngo := (s: S): I64 => use(s.f, 1) ?_: 0\ngo({inc})",
                     "call it from a lambda"),
    "closure in a field": ("go := (k: I64): I64 =>\n    f := (n: I64): I64 => n + k\n"
                           "    s := Slot{read = f}\n    return s.n\ngo(1)", "needs storage"),
    "pointer to a callable": ("f: Plain := inc\np := &f\nq: Reader@ := p", "expected pointer"),
    "callback parameter": ("alias Takes = (Plain): I64\ng := (f: Reader): I64 => 0\nh: Takes := g",
                           "parameter 1 expects"),
}

BASE = """\
struct Bad: n: I64
alias Reader = (I64): I64 throws Bad
inc := (n: I64) => n + 1
struct Slot: a: Reader = inc; b: Reader = (n: I64) => n + 2
preset: Reader := inc
use := (read: Reader, n: I64): I64 throws Bad => read(n)?
"""
USER = 'import Reader, inc from "./base"\nget := (): Reader => inc\n'
MAIN = """\
import * as base, Slot from "./base"
import * as one from "./one"
import * as two from "./two"
s := Slot{}
go := (k: I64): I64 => base.use((n: I64): I64 => n + k, 1) ?_: 0
(s.a(1) ?_: 0) + (s.b(1) ?_: 0) + (base.preset(1) ?_: 0) + (one.get()(1) ?_: 0) + (two.get()(1) ?_: 0) + (base.use(base.inc, 1) ?_: 0) + go(28)
"""

with TemporaryDirectory() as temp:
    root = Path(temp)

    def run(cwd, *args):
        return subprocess.run(args, cwd=cwd, capture_output=True, text=True, timeout=20)

    def program(number, source):
        work = root / str(number)
        work.mkdir()
        # Imports come first in a file.
        lines = dedent(source).strip().splitlines(keepends=True)
        imports = "".join(line for line in lines if line.startswith("import "))
        rest = "".join(line for line in lines if not line.startswith("import "))
        (work / "main.at").write_text(imports + PRELUDE + rest + "\n")
        return work, run(work, at)

    def accepts(item):
        number, (name, source) = item
        work, built = program(number, source)
        assert built.returncode == 0, (name, built.stderr)
        result = run(work, work / "main")
        assert result.returncode == 42, (name, result)

    def rejects(item):
        number, (name, (source, error)) = item
        _, built = program(number, source)
        assert built.returncode == 1 and error in built.stderr, (name, built)

    with ThreadPoolExecutor(4) as pool:
        list(pool.map(accepts, enumerate(ACCEPTED.items())))
        list(pool.map(rejects, enumerate(REJECTED.items(), len(ACCEPTED))))

    # Separately compiled files each make their own adapters.
    for name, source in {"base": BASE, "one": USER, "two": USER, "main": MAIN}.items():
        (root / f"{name}.at").write_text(source)
    built = run(root, at)
    assert built.returncode == 0, built.stderr
    assert run(root, root / "main").returncode == 42
    for name in ["base", "one", "two", "main"]:
        built = run(root, at, "-c", f"{name}.at", "-o", f"{name}.o")
        assert built.returncode == 0, built.stderr
    built = run(root, at, "main.o", "base.o", "one.o", "two.o", "-o", "linked")
    assert built.returncode == 0, built.stderr
    assert run(root, root / "linked").returncode == 42
