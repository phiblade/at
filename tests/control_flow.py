"""elif branches, and break and continue in each kind of loop."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

RAISES = """
        struct Fault:
            value: I64
        log: ~I64 := 0
        risky := (n: I64): I64 throws Fault =>
            if n % 2: throw Fault{n}
            return n"""

valid = {
    "conditions used as statements": """
        add := (p: ~I64@, n: I64): Bool =>
            @p += n
            return true
        log: ~I64 := 0
        n := 3
        value: I64 | U8@ := "text" if n == 3 else 1
        n == 5 or add(&log, 1)
        n == 3 or add(&log, 100)
        n > 2 or add(&log, 100)
        n == 3 and add(&log, 1)
        n < 3 and add(&log, 100)
        not (n == 3) or add(&log, 10)
        value is I64 or add(&log, 10)
        value is U8@ and add(&log, 10)
        value is U8@ or add(&log, 100)
        if value is U8@: add(&log, 10)
        log
        """,
    "elif value": """
        kind := (n: I64): I64 =>
            if n < 0: return 1
            elif n == 0: return 2
            elif n < 10:
                return 3
            else: return 4
        name := if kind(5) == 1: 10
        elif kind(5) == 3: 30
        else: 40
        name + kind(-1) + kind(0) * 2 + kind(3) + kind(50)
    """,
    "elif statement": """
        total: ~I64 := 0
        for i from 0 to 5:
            if i == 0: total += 1
            elif i == 1:
                total += 10
            elif i == 2: total += 1
        unless total == 12: total = 0
        elif total == 12: total += 30
        total
    """,
    "elif binding and narrowing": """
        find := (n: I64): I64 => n - 2
        pick := (x: I64 | U8): I64 =>
            if x is U8: return 0
            elif y := find(x): return y
            else: return 100
        pick(44) if pick(2) == 100 else 0
    """,
    "while": """
        i: ~I64 := 0
        total: ~I64 := 0
        while true:
            i += 1
            if i % 2: continue
            if i > 12: break
            total += i
        total
    """,
    "range": """
        total: ~I64 := 0
        for i from 0 to 100 by 3:
            if i == 6: continue
            if i > 21: break
            total += i
        total - 36
    """,
    "last value": """
        n: ~I64 := 0
        for i from 9223372036854775805 to 9223372036854775807:
            n += 1
            if n < 50: continue
        n + 40
    """,
    "array, slice and reference": """
        xs: ~I64[5] := [1, 2, 3, 4, 5]
        total: ~I64 := 0
        for x in xs:
            if x == 2: continue
            if x == 5: break
            total += x
        for x: ~I64@ in xs[1 to]:
            if @x == 3: continue
            if @x == 5: break
            @x *= 10
        total + xs[1] + xs[2] + xs[3] - 29
    """,
    "enum table": """
        enum Step from 0 to 8 by 2:
            A = 1
            B = 5
            C = 7
            D = 90
        total: ~I64 := 0
        for key, value in Step:
            if value == 5: continue
            if value == 90: break
            total += value + I64(key)
        total + 30
    """,
    "do": """
        i: ~I64 := 0
        total: ~I64 := 0
        do:
            i += 1
            more := i < 10
            if i == 3: continue
            if i == 8: break
            total += i
        while more
        total + 17
    """,
    "nested": """
        total: ~I64 := 0
        for i from 0 to 5:
            for j from 0 to 5:
                if j == i: break
                if j == 1: continue
                total += 1
            if i == 3: break
            total += 10
        total + 8
    """,
    "match arm": """
        total: ~I64 := 0
        for i from 0 to 9:
            match i:
                2: continue
                7: break
                _: total += i
        total + 23
    """,
    "value position": """
        total: ~I64 := 0
        for i from 0 to 10:
            x := if i == 2: continue
            elif i == 5: break
            else: i
            y := match x:
                3: continue
                _: x * 10
            total += y
        total - 8
    """,
    "field loop": """
        struct Size:
            a: I64
            b: I64
            c: I64
            d: I64
        s := Size{1, 2, 40, 80}
        total: ~I64 := 0
        for i, f in fieldsof(s):
            if i == 1: continue
            if i == 3: break
            total += f
        for f in fieldsof(s):
            if f == 1: continue
            total += 1
            if total > 10: break
        total
    """,
    "cleanup": """
        log: ~I64 := 0
        for i from 0 to 6:
            match i:
                1: continue
                4: break
                _: 0
                *: log += 1
            log += 10
        log + 7
    """,
    "return, break and continue through cleanup": """
        log: ~I64 := 0
        run := (stop: I64, log: ~I64@): I64 =>
            for i from 0 to 9:
                match i:
                    1: continue
                    3:
                        if stop: return 7
                        break
                    _: 0
                    *: @log += 1
            return 5
        a := run(0, &log)
        b := run(1, &log)
        a + b + log + 22
    """,
    "nested cleanup": """
        log: ~I64 := 0
        for i from 0 to 3:
            match i:
                _:
                    match i:
                        1: break
                        _: continue
                        *: log += 1
                *: log += 10
        log + 20
    """,
    "jump inside cleanup": """
        log: ~I64 := 0
        for i from 0 to 9:
            match i:
                _: log += 1
                *:
                    if i == 2: break
                    continue
            log += 100
        log + 39
    """,
    "loop inside cleanup": """
        log: ~I64 := 0
        for i from 0 to 2:
            match i:
                _: 0
                *:
                    for j from 0 to 9:
                        if j == 1: continue
                        if j == 3: break
                        log += 1
        log + 38
    """,
    "handler": RAISES + """
        for i from 0 to 9:
            x := risky(i) ?:
                Fault: (e: Fault) => 100
            if x == 100: continue
            log += x
        got: ~I64 := 0
        for i from 0 to 9:
            got += risky(i) ?:
                Fault:
                    if i == 5: break
                    continue
        log + got + 16
    """,
    "handler with cleanup": RAISES + """
        for i from 0 to 5000:
            n := risky(1) ?:
                Fault:
                    if i == 4000: break
                    continue
                *: log += 1
            log += n
        42 if log == 4001 else 1
    """,
    "failure after a jump": RAISES + """
        run := (log: ~I64@): I64 throws Fault =>
            for i from 0 to 9:
                if i == 1: continue
                match i:
                    2: break
                    _: 0
                    *: @log += 1
            risky(41)?
            return 0
        x := run(&log) ?:
            Fault: (e: Fault) => e.value
        x + log - 1
    """,
    "one iteration placeholders": """
        run := (n: I64): I64 =>
            x: I64 := ?v
            for i from 0 to 1:
                if n == 1:
                    v = 40
                    break
                elif n == 2:
                    v = 2
                    continue
                v = 0
            return x
        run(1) + run(2) + run(3)
    """,
    "loop local placeholders": """
        total: ~I64 := 0
        for i from 0 to 4:
            x: I64 := ?v * 2
            if i == 3:
                v = 1
                break
            v = i
            if i == 1: continue
            total += x
        total + 38
    """,
    "lambda with its own loop": """
        total: ~I64 := 0
        for i from 0 to 3:
            count := (limit: I64): I64 =>
                n: ~I64 := 0
                while true:
                    n += 1
                    if n > limit: break
                return n
            if i == 1: continue
            total += count(i)
        total + 38
    """,
    "names in a do condition": """
        struct S:
            more: ~I64
        i: ~I64 := 0
        s: ~S := {0}
        do:
            i += 1
            if i == 2: continue
            more := i * 2
            s.more = more
        while s.more < 80 and i < 42
        i + 2
    """,
}

invalid = {
    "break": "break requires a loop",
    "continue": "continue requires a loop",
    "while true:\n    f := (): Void =>\n        break\n    f()": "break requires a loop",
    "for i from 0 to 3:\n    x := match i:\n        _: (): I64 =>\n            break": "break requires a loop",
    "elif true: 1": "elif must align",
    "if true: 1\nelse: 2\nelif true: 3": "elif must align",
    "x := if true: 1\nelif false: 2\n0": "requires an explicit else",
    "f := (n: I64): I64 =>\n    if n: return 1\n    elif n == 2: return 2\nf(1)": "explicit return on every successful path",
    "if true: 1\nelif: 2": "main.at:2:5",
    "i: ~I64 := 0\ndo:\n    i += 1\n    if i == 2: continue\n    more := i < 9\nwhile more\n0": "continue can skip this binding",
    "x: I64 := ?v\nfor i from 0 to 2:\n    if i: break\n    v = 1\nx": "exactly one loop iteration",
    "x: I64 := ?v\nfor i from 0 to 1:\n    if x0(): break\n    v = 1\nx\nx0 := (): Bool => true": "consistently on every branch",
    "for i from 0 to 2:\n    x: I64 := ?v\n    if i: break\n    v = 1\n    x\n0": "deferred initializer must resolve",
}

with TemporaryDirectory() as temp:
    def compile_source(name, source, **env):
        root = Path(temp) / name
        root.mkdir()
        (root / "main.at").write_text(dedent(source).strip() + "\n")
        result = subprocess.run([at], cwd=root, env={**os.environ, **env}, capture_output=True, text=True)
        return root, result

    def runs(item):
        number, (name, source) = item
        root, result = compile_source(f"valid{number}", source)
        if result.returncode: return f"{name}: {result.stderr}"
        if "[-W" in result.stderr: return f"{name}: {result.stderr}"
        code = subprocess.run([root / "main"], timeout=10).returncode
        return None if code == 42 else f"{name}: exit {code}"

    def rejects(item):
        number, (source, error) = item
        _, result = compile_source(f"invalid{number}", source, CC="absent-cc")
        if result.returncode != 1 or error not in result.stderr:
            return f"{source}\nexpected {error!r}: {result.stderr}"

    with ThreadPoolExecutor(4) as pool:
        failures = [*pool.map(runs, enumerate(valid.items())), *pool.map(rejects, enumerate(invalid.items()))]
    failures = [f for f in failures if f]
    assert not failures, "\n\n".join(failures)
