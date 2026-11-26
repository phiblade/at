from ctypes import c_int, sizeof
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()


def run(cwd, *args, status=0, env=None):
    result = subprocess.run(args, cwd=cwd, capture_output=True, text=True, env=env)
    assert result.returncode == status, (args, result.returncode, result.stderr)
    return result


with TemporaryDirectory() as temp:
    root = Path(temp)
    entry = root / "main.at"
    entry.write_text("40 + 2\n")
    run(root, at)
    run(root, root / "main", status=42)
    assert not (root / "main.c").exists()

    entry.write_bytes(b"# precedence, grouping, signed division and remainder\r\n"
                      b"050 - (3 * -(-2) + 6 / 2 + -5 % 3) # 43\r\n")
    run(root, at, "--emit-c", "-o", "my program")
    run(root, root / "my program", status=43)
    run(root, os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
        "my program.c", "-o", "from-c")
    run(root, root / "from-c", status=43)

    src = root / 'space & "quotes"'
    src.mkdir()
    other = src / "main.at"
    other.write_text("9223372036854775807 - (9223372036854775806 - 8)\n")
    run(root, at, other, "-o", "explicit")
    run(root, root / "explicit", status=9)

    entry.write_text("(-9223372036854775808 + 9223372036854775807) + 43\n")
    run(root, at)
    run(root, root / "main", status=42)

    for source, location, message in [
        ("# comment\n40 +\n", "2:5", "expected an expression"),
        ("40 +", "1:5", "expected an expression"),
        ("40 +\n2\n", "1:5", "expected an expression"),
        ("(40 + 2", "1:8", "expected ')'"),
        ("40 2", "1:4", "unexpected text"),
        ("4\n2", "2:1", "only one top-level expression"),
        ("9" * 20, "1:19", "integer literal exceeds I64 range"),
    ]:
        entry.write_text(source)
        failure = run(root, at, status=1)
        assert f"main.at:{location}: error: {message}" in failure.stderr, failure.stderr
        if source == "40 +":
            assert "40 +\n    ^" in failure.stderr
        run(root, root / "main", status=42)

    if sizeof(c_int) < 8:
        entry.write_text("9223372036854775807\n")
        failure = run(root, at, status=1)
        assert "entry result must fit a C int" in failure.stderr
        run(root, root / "main", status=42)

    entry.write_text("0\n")
    failure = run(root, at, "-o", "./main.at", status=1)
    assert "overwrite input" in failure.stderr
    assert entry.read_text() == "0\n"
    failure = run(root, at, env={**os.environ, "CC": str(root / "absent-cc")}, status=1)
    assert "cannot start" in failure.stderr
    run(root, root / "main", status=42)
    assert not list(root.glob(".at-*"))

    entry.write_text("# empty entry\n")
    run(root, at)
    run(root, root / "main")

    entry.write_text("function add(a: I64, b: I64): I64:\n"
                     "\ta + b\n\n"
                     "add(20, 22)\n")
    run(root, at)
    run(root, root / "main", status=42)

    # All three calls precede their declarations. The inner calls must run in order.
    entry.write_text("combine(\n  left(),\n  right(), # trailing comma\n)\n"
                     "function left(): I64: value(4)\n"
                     "function right():\n  # body\n  value(2)\n"
                     "function combine(\n  a: I64, b: I64,\n): a * 10 + b\n"
                     "function value(a: I64): I64: a\n")
    run(root, at, "--emit-c")
    run(root, root / "main", status=42)
    main_c = (root / "main.c").read_text().split("int main(void)", 1)[1]
    steps = [line for line in main_c.splitlines() if "at_fn_" in line]
    assert len(steps) == 3, steps
    for line, name in zip(steps, ("at_fn_left", "at_fn_right", "at_fn_combine")):
        assert name in line, line
    run(root, os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
        "main.c", "-o", "from-c")
    run(root, root / "from-c", status=42)

    # C keywords and the entry function have ordinary, separate names in at.
    entry.write_text("function main(int: I64): -(-int)\nmain(21) * 2\n")
    run(root, at)
    run(root, root / "main", status=42)

    for source, location, message in [
        ("function f(x: I64): y", "1:21", "unknown parameter"),
        ("function f(x: I64): x\nx", "2:1", "unknown parameter"),
        ("function f(): missing()", "1:15", "unknown function"),
        ("missing(42)", "1:1", "unknown function"),
        ("function f(x: I64): x\nf()", "2:1", "too few arguments"),
        ("function f(): 0\nf(1)", "2:3", "too many arguments"),
        ("function f(x: I64, x: I64): x", "1:20", "duplicate parameter name"),
        ("function f(): 1\nfunction f(): 2", "2:10", "duplicate function name"),
        ("function g(): 1\nfunction f(g: I64): g()", "2:21", "I64 parameter cannot be called"),
        ("function f():\n42", "2:1", "expected an indented function body"),
        ("function f(x: F64): x", "1:15", "expected I64"),
        ("function f(): F64: 1", "1:15", "expected I64"),
        ("function f(): 4\nf(,)", "2:3", "expected an expression"),
    ]:
        entry.write_text(source)
        failure = run(root, at, status=1, env={**os.environ, "CC": str(root / "absent-cc")})
        assert f"main.at:{location}: error: {message}" in failure.stderr, failure.stderr
    run(root, root / "main", status=42)

    if sizeof(c_int) < 8:
        entry.write_text("function large(): 9223372036854775807\nlarge()\n")
        run(root, at)
        failure = run(root, root / "main", status=1)
        assert "entry result must fit a C int" in failure.stderr

    entry.write_text("function first(): second()\nfunction second(): first()\n")
    run(root, at)
    run(root, root / "main")
