"""Run-time bounds checks for arrays and slices in each build profile."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import signal
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as temp:
    root = Path(temp)

    def build(source, *flags, cwd=root):
        (cwd / "main.at").write_text(dedent(source).strip() + "\n")
        result = subprocess.run([at, "--emit-c", *flags], cwd=cwd, capture_output=True, text=True)
        assert result.returncode == 0, (source, result.stderr)
        return (cwd / "main.c").read_text()

    def run(cwd=root):
        return subprocess.run([cwd / "main"], cwd=cwd, capture_output=True, text=True, timeout=10)

    # Valid programs behave the same way, and each operand still runs once.
    valid = """
        next := (n: ~I64@): I64 =>
            @n += 1
            return @n - 1
        pick := (n: ~I64@, xs: ~I64[]@): ~I64[]@ =>
            @n += 1
            return xs
        struct Board: cells: ~I64[2][3]
        n: ~I64 := 0
        calls: ~I64 := 0
        board: ~Board := {[[1, 2, 3], [4, 5, 6]]}
        board.cells[next(&n)][next(&n)] += 10
        row: ~I64[]@ := board.cells[next(&n) - 1]
        pick(&calls, row)[next(&n) - 1] = 20
        part := pick(&calls, row)[next(&n) - 4 to]
        all := part[n - 5 to part.count]
        p := &row[n - 3]
        empty := row[row.count to]
        ok := n == 5 and calls == 2 and board.cells[0][1] == 12 and board.cells[1][2] == 20
        42 if ok and p@ == 20 and all[2] == 20 and empty.count == 0 and part.items[-1] == 3 else 1
    """
    for flags, checked in [((), True), (("--debug",), True), (("--release",), False),
                           (("--release", "--bounds-checks"), True)]:
        c = build(valid, *flags)
        assert ("at_index(" in c) == ("at_slice(" in c) == checked, flags
        assert run().returncode == 42, flags

    # Accesses proven at compile time and raw pointers need no check.
    c = build("""
        values := [1, 41]
        i := 1
        p: I64@ := values
        total: ~I64 := 0
        for x in values: total += x
        for x in values[0 to 2]: total += x
        total - 42 + values[0] + values[i] * p[0]
    """)
    assert "at_index" not in c and "at_slice" not in c, c

    index, bounds, order = "index out of bounds", "slice bounds out of range", "slice end comes before its start"
    prefix = 'import * as stdio from "stdio"\nstdio.puts("before")\nk: ~I64 := 0\na: ~I64[3] := [1, 2, 3]\ns: ~I64[]@ := a\n'
    failures = [
        ("k = 3; a[k]", f"{index} (index 3, count 3)"),
        ("k = -1; a[k]", f"{index} (index -1, count 3)"),
        ("k = 3; a[k] = 1; 0", f"{index} (index 3, count 3)"),
        ("k = 4; a[k] += 1; 0", f"{index} (index 4, count 3)"),
        ("k = 3; p := &a[k]; p@", f"{index} (index 3, count 3)"),
        ("k = 3; s[k]", f"{index} (index 3, count 3)"),
        ("s[7]", f"{index} (index 7, count 3)"),
        ("k = -2; s[k] = 1; 0", f"{index} (index -2, count 3)"),
        ("t := s[1 to]; k = 2; t[k]", f"{index} (index 2, count 2)"),
        ("t: I64[]@ := []; t[0]", f"{index} (index 0, count 0)"),
        ("g := [[1, 2], [3, 4]]; k = 2; g[1][k]", f"{index} (index 2, count 2)"),
        ("g := [[1, 2], [3, 4]]; k = 2; g[k][1]", f"{index} (index 2, count 2)"),
        ("k = 4; a[1 to k].count", f"{bounds} (1 to 4, count 3)"),
        ("k = -1; s[k to 2].count", f"{bounds} (-1 to 2, count 3)"),
        ("s[1 to 5].count", f"{bounds} (1 to 5, count 3)"),
        ("k = 4; s[k to].count", f"{order} (4 to 3)"),
        ("k = 2; s[k to 1].count", f"{order} (2 to 1)"),
        ("p: I64@ := a; k = -1; p[0 to k].count", f"{order} (0 to -1)"),
    ]

    def stops(job):
        number, (line, message), flags = job
        cwd = root / str(number)
        cwd.mkdir()
        build(prefix + line, *flags, cwd=cwd)
        result = run(cwd)
        assert result.returncode == -signal.SIGABRT, (line, flags, result)
        assert result.stdout == "before\n", (line, flags, result)
        assert result.stderr == f"main.at:6: {message}\n", (line, flags, result)

    cases = [(case, flags) for case in failures for flags in ((), ("--release", "--bounds-checks"))]
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(stops, [(i, *case) for i, case in enumerate(cases)]))

    # Each object follows the profile it was compiled with.
    (root / "lib.at").write_text("get := (xs: I64[]@, i: I64): I64 => xs[i]\n")
    (root / "main.at").write_text('import * as lib from "./lib"\na := [1, 2]\nlib.get(a[0 to 1], 1) + 40\n')
    subprocess.run([at, "-c", "main.at"], cwd=root, check=True)
    subprocess.run([at, "-c", "lib.at", "--release"], cwd=root, check=True)
    subprocess.run([at, "main.o", "lib.o", "-o", "main"], cwd=root, check=True)
    assert run().returncode == 42
    subprocess.run([at, "-c", "lib.at", "--release", "--bounds-checks"], cwd=root, check=True)
    subprocess.run([at, "main.o", "lib.o", "-o", "main"], cwd=root, check=True)
    result = run()
    assert result.returncode == -signal.SIGABRT and result.stderr == f"lib.at:1: {index} (index 1, count 1)\n", result

    # Constant evaluation reports the same mistakes while compiling.
    for source, error in [
        ("a := [1, 2]\nat := (n: I64): I64@ => &a[n]\nb := at(2)\n", "array index out of bounds"),
        ("a := [1, 2]\ncut := (n: I64): I64[]@ => a[0 to n]\nb := cut(3)\n", "slice bounds are outside the array"),
        ("a := [1, 2]\nb: I64[]@ := a\nc := b[1 to 3]\n", "slice bounds are outside the array"),
    ]:
        (root / "data.at").write_text(source)
        (root / "main.at").write_text("import data\ndata.a[0]\n")
        result = subprocess.run([at], cwd=root, capture_output=True, text=True)
        assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
