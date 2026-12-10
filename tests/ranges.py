from package_fixtures import package_args, public_fixture
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as temp:
    root = Path(temp)

    def build(source, error=None):
        (root / "main.at").write_text(dedent(source).strip() + "\n")
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, *package_args(root), "--emit-c"], cwd=root, env=env, capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
        else:
            assert result.returncode == 0, result.stderr

    def run(expected=42, error=None, program="main"):
        result = subprocess.run([root / program], capture_output=True, text=True, timeout=5)
        assert result.returncode == expected, (result.returncode, result.stderr)
        if error:
            assert error in result.stderr, result.stderr

    build("""
        struct Bounds: from: I64; to: I64; by: I64
        sum := (in: Bounds): I64 =>
            total: ~I64 := 0
            for by from in.from to in.to by in.by: total += by
            total
        42 if sum({2, 14, 2}) == 42 and sum({12, 0, -2}) == 42
    """)
    run()

    # The header words are contextual; the old domain keyword is available as a name.
    build("""
        from := [20, 22]
        total: ~I64 := 0
        for domain in from: total += domain
        for from from 0 to 1: total += from
        total
    """)
    run()

    # Capture each operand before evaluating the next one. Body writes cannot change them.
    build("""
        n: ~I64 := 2
        by: ~I64 := 0
        total: ~I64 := 0
        for n from n to (n = n + 12) by (by = by + n / 7):
            total = total + n
            by = 0
        42 if total == 42 and n == 14 and by == 0
    """)
    run()
    build("""
        n: ~I64 := 40
        result := n + if true:
            for i from (n = 1) to 3:
                for i from i to 2: n = n + i
            n
        result
    """)
    run()
    build("""
        count := (start: I64, stop: I64, step: I64): I64 =>
            hits: ~I64 := 0
            for i from start to stop by step: hits = hits + 1
            hits
        hi := 9223372036854775807
        lo := -9223372036854775808
        up := count(hi - 1, hi, 2) == 1 and count(lo, hi, hi) == 3
        down := count(lo + 1, lo, -2) == 1 and count(hi, lo, lo) == 2
        empty := count(1, 1, 1) == 0 and count(1, 2, -1) == 0 and count(2, 1, 1) == 0
        42 if up and down and empty
    """)
    run()
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors", "-O2",
                    root / "main.c", "-o", root / "strict"], check=True)
    run(program="strict")
    build("for i from 0 to 3: i")
    run(0)

    # The range is empty, but a dynamic zero step must still fail before the body.
    public_fixture(root, "lib", "count := (by: I64): I64 =>\n  for i from 0 to 0 by by: i\n  42\n")
    build("import lib\nlib.count(0)")
    run(1, "lib.at:2: range step must be nonzero")

    for step in ["0", "-0", "(6 % 3)", "not 1", "3 <= 2", "1 if false", "0 and (1 / 0)",
                 "to - by", "(-9223372036854775808 / 2) + 4611686018427387904"]:
        build(f"to := 3 * -2\nby := to\nfor i from 0 to 10 by {step}: i", "range step must be nonzero")

    for source, error in [
        ("for 1 from 0 to 1: 0", "expected a loop variable"),
        ("for i 0 to 1: i", "expected 'from' or 'in'"),
        ("for i in 0 to 1: i", "integer ranges use 'from'"),
        ("for i from 0: i", "expected 'to'"),
        ("for i from 0 1: i", "expected 'to'"),
        ("for i from 0 to 3 by: i", "expected an expression"),
        ("for i from 0 to 3\n  i", "expected ':'"),
        ("for i from 0 to 3:\ni", "expected an indented for body"),
        ("for i from 0 to 3: i = 1", "assignment requires writable storage"),
        ("for i from 0 to 3: i := 1", "duplicate local name"),
        ("for i from i to 3: i", "unknown name"),
        ("for i from 0 to 3: i\ni", "unknown name"),
        ("f := (): I64 => for i from 0 to 3: i", "function must end with an expression"),
        ("struct S: n: I64\nfor i from S{1} to 3: i", "expected type 'I64', got 'S'"),
        ("struct S: n: I64\nfor i from 0 to S{1}: i", "expected type 'I64', got 'S'"),
        ("struct S: n: I64\nfor i from 0 to 3 by S{1}: i", "expected type 'I64', got 'S'"),
    ]:
        build(source, error)
