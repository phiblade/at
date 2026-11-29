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
        (root / "main.at").write_text(dedent(source).strip() + "\n", encoding="utf-8")
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, "--emit-c"], cwd=root, capture_output=True, text=True, env=env)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
            return
        assert result.returncode == 0, result.stderr
        run = subprocess.run([root / "main"], cwd=root, capture_output=True, timeout=5)
        assert (run.returncode, run.stdout) == (0, output), (run, source)

    check(r'''
        import text
        type Byte = U8
        function change(p: ~U8@): p[0] = b"X"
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

    for source, error in [
        ('x: U8[2] := "ab"', "array length does not match"),
        ('x: U8[4] := "ab"', "array length does not match"),
        ('x: I64[] := "ab"', "requires U8 or CChar array elements"),
        ('x: U8[] := "ab"; x[0] = 9', "requires writable storage"),
        ('x := "ab"; x[0] = 9', "requires writable storage"),
        ('x: ~U8@ := "ab"', "writable pointer requires writable storage"),
        ('x: U8[] := ""; x[1]', "array index out of bounds"),
    ]:
        check(source, error=error)

    (root / "text.at").write_text("function local(): 42\n")
    check("import text\ntext.local() - 42")
