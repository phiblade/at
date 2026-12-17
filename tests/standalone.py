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

    entry.write_text("""enum Flags from 0b10 to 0o10 by 0x2:
    Read = 0xfF
    Write = -0b10
bytes: U8[0b10] := [0o377, 0x2A]
mask: U64 := 0xffffffffffffffff
low := -0x8000000000000000
limitsOK := mask == 18446744073709551615 and low == -9223372036854775808
flagsOK := Flags[2] == 255 and Flags[0b100] == -2
match I64(bytes[0x0]):
    0b11111111: I64(bytes[0o1]) if limitsOK and flagsOK else 0
    _: 0
""")
    run(root, at, "--emit-c")
    run(root, os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
        "main.c", "-o", "from-c")
    run(root, root / "from-c", status=42)

    for source, location, message in [
        ("# comment\n40 +\n", "2:5", "expected an expression"),
        ("40 +", "1:5", "expected an expression"),
        ("40 +\n2\n", "1:5", "expected an expression"),
        ("(40 + 2", "1:8", "expected ')'"),
        ("40 2", "1:4", "unexpected text"),
        ("9" * 20, "1:19", "integer literal exceeds I64 range"),
        ("0x", "1:1", "expected digits after integer prefix"),
        ("-0o", "1:2", "expected digits after integer prefix"),
        ("0b102", "1:5", "invalid digit '2' in base-2 integer"),
        ("0o8", "1:3", "invalid digit '8' in base-8 integer"),
        ("0x1G", "1:4", "invalid digit 'G' in base-16 integer"),
        ("0xFF_FF", "1:5", "invalid digit '_' in base-16 integer"),
        ("0b1u", "1:4", "invalid digit 'u' in base-2 integer"),
        ("0x10000000000000000", "1:19", "integer literal exceeds I64 range and U64 range"),
        ("-0x8000000000000001", "1:19", "integer literal exceeds I64 range"),
        ("0b1" + "0" * 64, "1:66", "integer literal exceeds I64 range and U64 range"),
        ("n: U8 := 0o400", "1:10", "integer literal outside U8 range"),
        ('b""', "1:1", "byte literal must contain exactly one byte"),
        ('b"ab"', "1:1", "byte literal must contain exactly one byte"),
        ('b"é"', "1:1", "byte literal must contain exactly one byte"),
        (r'b"\nA"', "1:1", "byte literal must contain exactly one byte"),
        (r'b"\x0"', "1:1", "expected two hex digits"),
        (r'b"\xGG"', "1:1", "expected two hex digits"),
        (r'b"\x00F"', "1:1", "byte literal must contain exactly one byte"),
        (r'b"\q"', "1:1", "unknown byte escape"),
        (r'b"\"', "1:1", "unterminated byte literal"),
        ('x := b"x\n42', "1:6", "unterminated byte literal"),
        ('match b"A": b"AB": 1', "1:13", "byte literal must contain exactly one byte"),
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

    entry.write_text("add := (a: I64, b: I64): I64 =>\n"
                     "\ta + b\n\n"
                     "add(20, 22)\n")
    run(root, at)
    run(root, root / "main", status=42)

    # All three calls precede their declarations. The inner calls must run in order.
    entry.write_text("combine(\n  left(),\n  right(), # trailing comma\n)\n"
                     "left := (): I64 => value(4)\n"
                     "right := () =>\n  # body\n  value(2)\n"
                     "combine := (\n  a: I64, b: I64,\n) => a * 10 + b\n"
                     "value := (a: I64): I64 => a\n")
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
    entry.write_text("main := (int: I64) => -(-int)\nmain(21) * 2\n")
    run(root, at)
    run(root, root / "main", status=42)

    for source, location, message in [
        ("f := (x: I64) => y", "1:18", "unknown name"),
        ("f := (x: I64) => x\nx", "2:1", "unknown name"),
        ("f := () => missing()", "1:12", "unknown function"),
        ("missing(42)", "1:1", "unknown function"),
        ("f := (x: I64) => x\nf()", "2:1", "too few arguments"),
        ("f := () => 0\nf(1)", "2:3", "too many arguments"),
        ("f := (x: I64, x: I64) => x", "1:15", "duplicate parameter name"),
        ("f := () => 1\nf := () => 2", "2:1", "duplicate function name"),
        ("g := () => 1\nf := (g: I64) => g()", "2:18", "parameter cannot be called"),
        ("f := () =>\n42", "2:1", "expected an indented function body"),
        ("f := (x: Foo) => x", "1:10", "unknown type"),
        ("f := (): Foo => 1", "1:10", "unknown type"),
        ("f := () => 4\nf(,)", "2:3", "expected an expression"),
    ]:
        entry.write_text(source)
        failure = run(root, at, status=1, env={**os.environ, "CC": str(root / "absent-cc")})
        assert f"main.at:{location}: error: {message}" in failure.stderr, failure.stderr
    run(root, root / "main", status=42)

    if sizeof(c_int) < 8:
        entry.write_text("large := () => 9223372036854775807\nlarge()\n")
        run(root, at)
        failure = run(root, root / "main", status=1)
        assert "entry result must fit a C int" in failure.stderr

    entry.write_text("first := () => second()\nsecond := () => first()\n")
    run(root, at)
    run(root, root / "main")

    entry.write_text("distanceSquared := (x: I64, y: I64): I64 =>\n"
                     "\txx := x * x\n\tyy := y * y\n\treturn xx + yy\n\n"
                     "answer := distanceSquared(3, 4)\nanswer\n")
    run(root, at, "--emit-c")
    run(root, root / "main", status=25)
    run(root, os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
        "main.c", "-o", "from-c")
    run(root, root / "from-c", status=25)

    # Each initializer runs once, discarded calls still execute, and only the
    # final executable statement sets the exit status (even across declarations).
    entry.write_text("saved := first(); middle(); saved + saved\n"
                     "first := () => 21\nmiddle := () => 100\n")
    run(root, at, "--emit-c")
    run(root, root / "main", status=42)
    main_c = (root / "main.c").read_text().split("int main(void)", 1)[1]
    assert main_c.count("at_fn_first(") == main_c.count("at_fn_middle(") == 1
    assert main_c.index("at_fn_first(") < main_c.index("at_fn_middle(")

    for source, status in [
        ("4\n2", 2),
        ("f := (): I64 => x: I64 := 5; return x * x\nf()", 25),
        ("f := (): I64 => x := 5; return x * x\nf()", 25),
        ("a: I64 := f(\r\n  4,\r\n); b := a + 1\r\n"
         "f := (n: I64): I64 =>\r\n  a := n * n; b := a + 1\r\n"
         "  # keep the same block\r\n\r\n  return b\r\nb", 18),
        ("box := () => 21\nbox := box(); box + box", 42),
        ("square := (x: I64): I64 => result := x * x; return result\nsquare(5)", 25),
        ("bump := (): I64 => n: ~I64 := 40; n = n + 2; return n\nbump()", 42),
        ("bump := (n: ~I64): I64 =>\n  n = n + 2\n  return n\nn := 40\nbump(n) + n", 82),
        ("n: ~I64 := 40; n = 41; n = n + 1", 42),
        ("n: ~I64 := 1; a := (n = 5); a + n", 10),
        ("n: ~I64 := 10; n + (n = 32)", 42),
        ("n: ~I64 := 30; n+=3 * 4", 42),
        ("n: ~I64 := 45; n -= 3; n", 42),
        ("n: ~I64 := -6; saved := n *= -7; saved + n", 84),
        ("n: ~I64 := -85; n /= 2; -n", 42),
        ("rem := (n: ~I64): I64 => n %= 5; return n\n40 - rem(-7)", 42),
        ("n: ~I64 := 41; n += true if n else 2", 42),
        ("n: ~I64 := 14; n + (n += n)", 42),
        ("n: ~I64 := 13; (n += 1) + (n *= 2)", 42),
        ("pack := (a: I64, b: I64, c: I64) => a * 100 + b * 10 + c\n"
         "n: ~I64 := 1; pack(n, (n = 2), n)", 122),
        ("n: ~I64 := ?initial; initial = 41; n += 1; n", 42),
        ("n := 42; p: I64@ := ?ptr; ptr = &n; @p", 42),
        ("a: ~I64[2] := [?base, ?base]; base = 21; a[1] += a[0]; a[1]", 42),
        ("struct World: id: I64\ncreate := () => World{42}\n"
         "space: World := ?created\ncreated = create()\nspace.id", 42),
        ("n: ~I64 := 0\na := ?x + (n += 1)\nb := ?x + (n += 1)\nx = 0\na * 10 + b", 12),
        ("alias Cb = (I64): I64\ncb: Cb := ?link\nlink = (n: I64) => n + 1\ncb(41)", 42),
        ("r: I64 := ?x\nfor i from 42 to 43:\n    x = i\nr", 42),
        ("freezer_stock := 9; freezer_stock", 9),
    ]:
        entry.write_text(source)
        run(root, at)
        run(root, root / "main", status=status)

    entry.write_text("read := (flag: Bool): I64 =>\n"
                     "    offset: ~I64 := 10\n"
                     "    result: I64 := ?left + ?right + offset\n"
                     "    left = 2\n    offset = 20\n"
                     "    if flag:\n        right = 3\n    else:\n        right = 4\n"
                     "    offset = 0\n    return result\nread(true) + read(false)\n")
    run(root, at)
    run(root, root / "main", status=51)

    entry.write_text("f := (): I64 =>\n  42\n  unused := 9\n  return 0\nf()")
    warning = run(root, at)
    assert "main.at:3:3: warning: unused local" in warning.stderr
    run(root, root / "main")
    entry.write_text("42; unused := 9")
    run(root, at)
    run(root, root / "main")

    for source, location, message in [
        ("a := later\nlater := 2", "1:6", "local used before its declaration"),
        ("f := (): I64 => a := a; return a", "1:22", "local used before its declaration"),
        ("f := (): I64 =>\n  a\n  a := 1", "2:3", "local used before its declaration"),
        ("f := (): I64 => x := 5", "1:17", "use an explicit return on every successful path"),
        ("square := (x: I64): I64 =>\n  result := x * x\n  # end\n",
         "2:3", "use an explicit return on every successful path"),
        ("f := (): I64 => answer: ~I64 := 1", "1:17", "use an explicit return"),
        ("n: I64", "1:7", "expected ':=' in binding"),
        ("p: ~I64@", "1:9", "expected ':=' in binding"),
        ("n: ~I64 = 42", "1:9", "expected ':=' in binding"),
        ("n: ~I64", "1:8", "expected ':=' in binding"),
        ("n: ~I64 := ?x\nn\nx = 1", "2:1", "use of a deferred value before initialization"),
        ("x := ?v\n0", "1:7", "placeholder is never bound in this scope"),
        ("a := ?x\nx = 1\nx = 2\na", "3:1", "placeholder already bound on this path"),
        ("r: I64 := ?x\nif true:\n    x = 42\nr", "1:1", "placeholder must be bound consistently"),
        ("r: I64 := ?x\nfor i from 1 to 43:\n    x = i\nr", "1:1",
         "binding an outer placeholder requires exactly one loop iteration"),
        ("f := (flag: Bool): I64 =>\n    r: I64 := ?x\n    if flag:\n        return 1\n"
         "    x = 42\n    return r\nf(true)", "2:5", "deferred initializer must resolve before leaving its scope"),
        ('n: ~I64 := ?x\nx = "x"', "2:5", "unexpected pointer value"),
        ("x := y := 5", "1:8", "':=' starts a declaration"),
        ("x: ~I64 := 1; x = x = 9", "1:21", "assignments cannot be nested"),
        ("x: ~I64 := 1; x = (x = 9) + 2", "1:17", "assignments cannot be nested"),
        ("x: ~I64 := 1; x += (x = 2)", "1:17", "assignments cannot be nested"),
        ("x: ~I64 := 1; x = (x *= 2)", "1:17", "assignments cannot be nested"),
        ("x: ~I64 := 1; x += x -= 2", "1:22", "assignments cannot be nested"),
        ("x := 1; x %= 2", "1:9", "assignment requires writable storage"),
        ("1 /= 2", "1:3", "expected a writable name, field, array element, or dereference"),
        ("b: ~Bool := true; b += true", "1:21", "expected type 'Bool', got 'I64'"),
        ("f := (x: I64) => x = 3", "1:18", "assignment requires writable storage"),
        ("x = 2\nx: ~I64 := 4", "1:1", "local used before its declaration"),
        ("x = 2", "1:1", "unknown name"),
        ("1 = 2", "1:3", "expected a writable name"),
        ("f := (a: I64) => a\nx: ~I64 := 1; f(x = 2)", "2:17", "function arguments are positional"),
        ("a := 1; a := 2", "1:9", "duplicate local name"),
        ("f := (x: I64): I64 => x := 1; return x", "1:23", "duplicate local name"),
        ("x := 1\nf := () => x", "2:12", "unknown name"),
        ("f := (): I64 => x := 1; return x\nx", "2:1", "unknown name"),
        ("x := 1; x = 2", "1:9", "assignment requires writable storage"),
        ("f := () => 1\nf := f()\nf()", "3:1", "local cannot be called"),
        ("a: Foo := 1", "1:4", "unknown type"),
        ("a := 1; # trailing separator\na", "1:7", "expected a statement after ';'"),
        ("f := () =>\n  a := 1\n   a", "3:4", "unexpected indentation"),
        ("f := (): I64 =>\n    a := 1\n  a", "3:3", "unexpected indentation"),
    ]:
        entry.write_text(source)
        failure = run(root, at, status=1, env={**os.environ, "CC": str(root / "absent-cc")})
        assert f"main.at:{location}: error: {message}" in failure.stderr, failure.stderr

    if sizeof(c_int) < 8:
        entry.write_text("value := 9223372036854775807\nvalue")
        run(root, at)
        assert "entry result must fit a C int" in run(root, root / "main", status=1).stderr
        entry.write_text("f := () => 1\nf()\n9223372036854775807")
        assert "entry result must fit a C int" in run(root, at, status=1).stderr
