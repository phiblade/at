import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as temp:
    root = Path(temp)

    def check(source, output=b"", error=None):
        if isinstance(source, bytes):
            (root / "main.at").write_bytes(source)
        else:
            (root / "main.at").write_text(dedent(source).strip() + "\n", encoding="utf-8")
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, "--emit-c"], cwd=root, capture_output=True,
                                encoding="utf-8", errors="backslashreplace", env=env)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
            return
        assert result.returncode == 0, result.stderr
        run = subprocess.run([root / "main"], cwd=root, capture_output=True, timeout=5)
        assert (run.returncode, run.stdout) == (0, output), (run, source)

    check(r'''
        import text
        type Byte = U8
        function change(p: ~U8@) => Void: p[0] = b"X"
        original := "猫\n\0!"
        bytes: ~Byte[7] := "猫\n\0!"
        copy := bytes
        change(bytes)
        empty: U8[] := ""
        escaped: Byte[] := "\"\\\t\r"
        ok := bytes[0] == b"X" and bytes[3] == 10 and bytes[4] == 0 and bytes[5] == 33 and bytes[6] == 0
        same := text.compare(copy, original) == 0 and &copy[0] != original and empty[0] == 0
        escapes := escaped[0] == 34 and escaped[1] == 92 and escaped[2] == 9 and escaped[3] == 13 and escaped[4] == 0
        0 if ok and same and escapes and text.write(original) else 1
    ''', "猫\n".encode())

    check(r'''
        import text
        function picked(first: Bool) => Bool:
            word: ~U8[] := "cat" if first else "dog"
            word[2] = b"b"
            text.compare(word, "cab" if first else "dob") == 0
        code: U8[2] := match 1:
            1: "A"
            _: "B"
        order := text.compare("a", "ab") < 0 and text.compare("猫", "z") > 0
        0 if picked(true) and picked(false) and code[0] == 65 and order and text.compare("a\0b", "a\0c") == 0 else 1
    ''')
    check(r'''
        import text
        label: ~U8[] := "value"
        args: text.Arg[] := [label, -9223372036854775808, 0, 9223372036854775807]
        label[0] = b"V"
        ok := text.print("%s %d/%d/%d %%\n", args, 4)
        0 if ok and text.print("%%", 0, 0) and text.write("") else 1
    ''', b"Value -9223372036854775808/0/9223372036854775807 %\n%")
    check(r'''
        import text
        nullText: U8@ := 0
        formats := not text.print("%", 0, 0) and not text.print("%x", [2], 1)
        counts := not text.print("%d", 0, 0) and not text.print("", [2], 1) and not text.print("", 0, -1)
        types := not text.print("%s", [123], 1) and not text.print("%d", ["wrong"], 1)
        nulls := not text.print(0, 0, 0) and not text.print("%s", [nullText], 1) and not text.print("%d", 0, 1)
        0 if formats and counts and types and nulls else 1
    ''')

    check(r'''
        type Letter = Rune
        structure Label: first: ~Letter
        function set(p: ~Rune@, r: Rune) => Void: p@ = r
        function tag(x: Rune | U8 | I64):
            match x:
                c"A": 1
                b"A": 2
                65: 3
                Rune: (r) => I64(r)
                _: 0
        label: ~Label := {}
        zero := label.first == c"\0"
        set(&label.first, c"猫")
        marks := [c"é", c"猫", c"🍵"]
        raw := marks[0] == c"\u{e9}" and marks[1] == c"\u{732B}" and marks[2] == c"\u{1F375}"
        ordered := c"\u{D7FF}" < c"\u{E000}" and c"\u{FFFF}" < c"\u{10000}"
        escaped := U32(c"\u{10ffff}") == 0x10ffff and I64(c"\\") == 92 and c"\"" == c"\u{22}"
        typed := tag(c"A") == 1 and tag(b"A") == 2 and tag(65) == 3 and tag(label.first) == 0x732b
        fallback := c"\0" or c"🍵"
        0 if zero and raw and ordered and escaped and typed and fallback == marks[2] and c"\n" == c"\u{00000A}" else 1
    ''')

    for literal in ('c""', 'c"ab"', 'c"e\u0301"', r'c"\u{41}B"'):
        check(literal, error="exactly one Unicode scalar")
    for digits in ("D800", "dfff", "110000", "FFFFFF"):
        check(r'c"\u{' + digits + '}"', error="outside the Unicode scalar range")
    for digits in ("", "1234567", "0x41", "-1", "xyz"):
        check(r'c"\u{' + digits + '}"', error="one to six hex digits")
    for invalid in (b"\x80", b"\xc0\x80", b"\xc2", b"\xe2\x28\xa1", b"\xe0\x9f\x80",
                    b"\xf0\x8f\xbf\xbf", b"\xf0\x9f\x8d", b"\xf5\x80\x80\x80"):
        check(b'c"' + invalid + b'"\n', error="invalid UTF-8")
    for invalid in (b"\xed\xa0\x80", b"\xf4\x90\x80\x80"):
        check(b'c"' + invalid + b'"\n', error="outside the Unicode scalar range")

    for source, error in [
        (r'c"\u0041"', "expected '{'"),
        (r'c"\u{41"', "expected '}'"),
        (r'c"\q"', "unknown rune escape"),
        (r'c"\"', "unterminated rune literal"),
        ('x: Rune := 65', "expected type 'Rune'"),
        ('x: U32 := c"A"', "got 'Rune'"),
        ('c"A" + c"B"', "got 'Rune'"),
        ('match c"A": b"A": 0', "match pattern must have the subject's type"),
        ('match c"A": c"A": 0', "match must cover all possible values"),
        ('x: U8[2] := "ab"', "array length does not match"),
        ('x: U8[4] := "ab"', "array length does not match"),
        ('x: I64[] := "ab"', "requires U8 or CChar array elements"),
        ('x: U8[] := "ab"; x[0] = 9', "requires writable storage"),
        ('x := "ab"; x[0] = 9', "requires writable storage"),
        ('x: ~U8@ := "ab"', "writable pointer requires writable storage"),
        ('x: U8[] := ""; x[1]', "array index out of bounds"),
    ]:
        check(source, error=error)

    (root / "exports").mkdir()
    (root / "exports" / "motion.at").write_text("structure Velocity: x: I64\ntype Speed = I64\n")
    (root / "exports" / "index.at").write_text("import motion: Velocity as Movement, Speed as Rate\n")
    check(r'''
        import exports as api
        import exports: Movement as V
        import stdio
        import text
        range Labels:
            First = nameof(Later)
        structure Later: label: CChar@
        function label() => CChar@: nameof(api.Movement)
        copy: ~U8[] := nameof(V)
        copy[0] = b"v"
        item: Later := {nameof(api.Rate)}
        stdio.puts(label())
        stdio.puts(item.label)
        stdio.puts(nameof(CInt))
        0 if sizeof(copy) == 9 and text.compare(copy, "velocity") == 0 and text.compare($First, "Later") == 0 else 1
    ''', b"Velocity\nSpeed\nCInt\n")
    check("nameof()", error="nameof requires a named type")
    check("nameof(Unknown)", error="unknown type")
    check("value := 1; nameof(value)", error="unknown type")
    check("nameof(I64@)", error="expected ')' after the named type")
    check("function sideEffect(): 1\nnameof(sideEffect())", error="expected ')' after the named type")

    (root / "text.at").write_text("function local(): 42\n")
    check('import text\ntext.compare("at", "at")')
    check("import text: local", error="unknown name in import")
