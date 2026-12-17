import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as temp:
    root = Path(temp)

    def compile_at(source, error=None):
        (root / "main.at").write_text(dedent(source).strip() + "\n")
        result = subprocess.run([at, "--emit-c"], cwd=root, capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
        else:
            assert result.returncode == 0, (source, result.stderr)
        return result.stderr

    def run(status=42, error=None, program="main"):
        result = subprocess.run([root / program], capture_output=True, text=True, timeout=5)
        assert result.returncode == status, (result.returncode, result.stderr)
        if error:
            assert error in result.stderr, result.stderr

    compile_at("""
        weight := (k: Foo): I64 =>
            match k:
                Bar: 1
                Baz: 2
        enum Foo from 0 to 10 by 2:
            Bar = "Hello"
            Baz = 5
        order: ~I64 := 0
        for k in Foo: order = order * 10 + weight(k)
        pairs: ~I64 := 0
        for k, v in Foo:
            digit := match v:
                U8@: (s) => s[1] - 100
                I64: (n) => n
            pairs = pairs * 10 + k + digit
        values: ~I64 := 0
        for _, v in Foo:
            values = 10 * values + match v:
                valueof(Bar): 1
                valueof(Baz): 5
                _: 9
        42 if order == 12 and pairs == 17 and values == 15 and Foo[Baz] == 5 and Foo[0] == valueof(Bar) else 0
    """)
    run()
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-O2", "-pedantic-errors",
                    root / "main.c", "-o", root / "strict"], check=True)
    run(program="strict")

    compile_at("""
        enum Foo from 6 to -10 by -3:
            First
            Middle = false
            Last = "At"
        select := (calls: ~I64@): enum =>
            calls[0] += 1
            return Foo
        calls: ~I64 := 0
        keys: ~I64 := 0
        values: ~I64 := 0
        for k, v in select(&calls):
            keys = keys * 10 + k
            values = 10 * values + match v:
                I64: (n) => n
                Bool: (b) => 1 if b else 2
                U8@: (s) => s[1] - 110
        42 if calls == 1 and keys == 630 and values == 626 and valueof(First) == 6 and valueof(Last)[0] == 65 else 0
    """)
    run()

    compile_at("""
        enum Lowest from 0 to -9223372036854775808 by -9223372036854775808: Beginning = 42
        enum High from 9223372036854775806 to 9223372036854775807 by 9: Big
        enum Cross from 9223372036854775807 to -9223372036854775808 by -9223372036854775808:
            Positive = 7
            Negative = 8
        fetch := (key: I64) => Cross[key]
        hits: ~I64 := 0
        for k, _ in High: hits += k == Big
        for k, v in Cross: hits += fetch(k) == v
        42 if hits == 3 and Lowest[0] == 42 and fetch(-1) == 8 and Big + 0 == 9223372036854775806 else 0
    """)
    run()

    compile_at("""
        enum One: A; B
        enum Two from 1 to 5: C; D
        struct Record: key: One
        classify := (key: ordinal) =>
            match key:
                Two: (k) => Two[k] + 1
                _: 0
        record: Record := {}
        42 if classify(A) == 0 and classify(B) == 2 and record.key == A and valueof(B) == 1 else 0
    """)
    run()

    compile_at("""
        enum Values from 10 to 0 by -2: Yes = true; One = 1; No = false; Word = "Hi"
        read := (key: I64): I64 =>
            match Values[key]:
                true: 1
                false: 2
                1: 3
                I64: 4
                U8@: (s) => s[1] - 100
        42 if read(Yes) == 1 and read(One) == 3 and read(No) == 2 and read(Word) == 5 else 0
    """)
    run()

    compile_at("""
        enum Named from 2 to 8 by 2: A; B
        struct Record: key: Named; count: I64
        report := (ok: Bool): Named => A if ok else B
        r := Record{key = report(false)}
        42 if r.key == B and r.count == 0 else 0
    """)
    run()

    (root / "codes.at").write_text("enum Codes: Ok = 42; Retry = 2\n")
    assert "unused import" not in compile_at("import codes\nCodes[Ok]")
    run()

    table = "enum Foo from 2 to 8 by 2: A = 42; B = 5\n"
    for key in [1, 3, 6, 8, -9223372036854775808, 9223372036854775807]:
        compile_at(table + f"get := (i: I64) => Foo[i]\nget({key})")
        run(1, "enum index out of bounds")

    for body, error in [
        ("A = B", "ordinals are read-only"),
        ("A += 1", "ordinals are read-only"),
        ("a: ~ordinal := A", "ordinals are read-only"),
        ("put := (k: ~Foo@) => k[0] = A", "ordinals are read-only"),
        ("Foo[A] = 5", "requires writable storage"),
        ("for k in Foo: k = B", "ordinals are read-only"),
        ("for _, v in Foo: v = 5", "requires writable storage"),
        ("for _, v in Foo: _", "unknown name"),
        ("for k, k in Foo: 1", "duplicate loop binding"),
        ("for k, v in [1]: v", "key/value iteration requires an enum table"),
        ("for k, v from 0 to 2: v", "key/value iteration requires 'in'"),
        ("for k, v: I64@ in Foo: v", "key/value iteration uses inferred bindings"),
        ("for k, v in Foo: k + v\nk", "unknown name"),
        ("match A:\n  A: 42\n  B if true: 1", "match does not cover 'B'"),
        ("match A:\n  2: 42\n  _: 1", "subject's type"),
        ("match A + 0:\n  A: 42\n  _: 1", "subject's type"),
        ("key: Foo := 2", "expected type 'Foo'"),
        ("struct S: k: Foo\ns: S := {}", "field 'k' requires an explicit initializer"),
        ("struct S: k: Foo\nstruct T: s: S; v: I64\nt: T := {v = 1}", "field 's' requires"),
        ("f := (ok: Bool): Foo => A if ok", "requires an explicit else"),
        ("enum B: Next", "enum name already in use"),
        ("enum Other: A", "enum name already in use"),
        ("A := () => 0", "enum name already in use"),
        ("struct Foo: x: I64", "enum name already in use"),
        ("import codes\nenum Other: Retry", "enum name already in use"),
        ("valueof(Nope)", "unknown enum member"),
        ("valueof()", "valueof requires a named enum member"),
        ("valueof(2)", "valueof requires a named enum member"),
        ("valueof(A, B)", "expected ')' after enum member in valueof"),
        ("$A", "use valueof(Member)"),
        ("match 42:\n  $A: 42\n  _: 0", "use valueof(Member)"),
    ]:
        compile_at(table + body, error)

    for decl, error in [
        ("enum Bad from 1 to 5 by 0: A", "enum step must be nonzero"),
        ("enum Bad from 2 to 6 by 2: A; B; C", "exceeds the declared bounds"),
        ("enum Bad from 9223372036854775806 to 9223372036854775807 by 5: A; B",
         "enum key overflows I64"),
    ]:
        compile_at(decl, error)
