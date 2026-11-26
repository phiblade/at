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
