from pathlib import Path
import os
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

compiler = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as tmp:
    root = Path(tmp)

    def check(source, error=None):
        (root / "main.at").write_text(dedent(source).strip() + "\n")
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([compiler, "--emit-c"], cwd=root, env=env, capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
            return
        assert result.returncode == 0, (source, result.stderr)
        subprocess.run([env.get("CC") or "cc", "-std=c11", "-pedantic-errors", "-O2",
                        "main.c", "-o", "strict"], check=True, cwd=root)
        result = subprocess.run([root / "strict"], timeout=5)
        assert result.returncode == 42, (source, result.returncode)

    check("""
        range Foo from 0 to 9 by 2: Bar = "Hi"; Baz = 5
        function isBaz(v: ordinal | I64) => Bool:
            match v:
                Baz: true
                _: false
        function classify(v: I64 | Foo) => I64:
            match v:
                Bar: 10
                Baz: 20
                I64: (i) => i
        v: ~I64 | ordinal := Baz
        first := isBaz(v)
        v = Baz + 0
        42 if first and not isBaz(v) and classify(Baz) == 20 and classify(2) == 2 and not isBaz(2)
    """)

    check("""
        range Allowed from 2 to 8 by 2: First; Second
        range Other: Zero
        function inspect(v: I64 | ordinal) => I64:
            match v:
                Allowed: (k) => Allowed[k] + 10
                ordinal: 7
                I64: (n) => n
        function get(v: Allowed | I64) => ordinal | I64: v
        42 if inspect(get(First)) == 12 and inspect(Zero) == 7 and inspect(First + 0) == 2
    """)

    # Range-generated variants and differently ordered explicit signatures interoperate.
    check("""
        range Things: Name = "A"; Count = 2
        function read(k: I64) => I64 | @U8: Things[k]
        function number(v: Bool | @U8 | I64) => I64:
            match v:
                true: 5
                false: 6
                @U8: (s) => s[0]
                I64: (n) => n
        function choose(k: Bool) => @U8 | I64:
            match k:
                true: $Name
                false: $Count
        function widen(b: Bool) => @U8 | I64: b
        42 if number(read(Name)) == 65 and number(choose(false)) == 2 and number(true) == 5 and number(widen(true)) == 1
    """)

    (root / "geometry.at").write_text("struct Point: x: I64\n")
    check("""
        import geometry as geo
        struct Packet: data: Sample | Bool
        struct Sample: point: geo.Point
        struct Arguments: s: Sample; n: Bool
        function read(v: Sample | Bool | I64) => I64:
            match v:
                Sample: (s) => s.point.x
                Bool: (b) => b
                I64: (n) => n
        function pass(p: Packet) => I64 | Bool | Sample: p.data
        function add(s: I64 | Sample, n: Bool | I64) => I64: read(s) + read(n)
        function positive(p: Sample | Bool) => Bool:
            match p:
                Sample: (s) => s.point.x > 0
                Bool: (b) => b
        sample := Sample{geo.Point{41}}
        packet := Packet{sample}
        args := Arguments{sample, true}
        42 if read(pass(packet)) == 41 and add(..args) == 42 and positive(sample)
    """)

    check("""
        range Data: Place = 65
        struct S: v: ~I64 | range | @I64
        function score(v: @I64 | I64 | range) => I64:
            match v:
                I64: (n) => n
                range: (t) => match t[Place]:
                    I64: (i) => i
                    _: 0
                @I64: (p) => p[0]
        function update(p: @~S, ok: Bool):
            p@.v = Data if ok else 2
        value: ~I64 := 40
        s: ~S := {&value}
        a := score(s.v)
        update(&s, true)
        b := score(s.v)
        update(&s, false)
        42 if a == 40 and b == 65 and score(s.v) == 2
    """)

    check("""
        function count(p: @~I64) => Bool: (p[0] += 1) == 1
        function choose(p: @~I64) => Bool | I64: count(p) or 2
        function inspect(v: Bool | I64) => I64:
            match v:
                Bool: (b) => 40 if b
                I64: (n) => n
        n: ~I64 := 0
        values: ~Bool | I64[] := [choose(&n), choose(&n), 0]
        values[2] = true
        p := &values[2]
        p @= false
        42 if inspect(values[0]) == 40 and inspect(values[1]) == 2 and inspect(values[2]) == 0 and n == 2
    """)

    check("""
        struct Num: n: I64
        function read(x: Num | I64 | Bool) => I64:
            match x:
                Num: (n) => n.n
                I64: (n: I64 | Bool) => match n:
                    I64: (i) => i + 1
                    Bool: 0
                Bool: (b) => b
        function feed(x: I64 | Bool) => Num | Bool | I64: x
        function forward(x: Num | I64) => Bool | I64 | Num: x
        42 if read(feed(5)) == 6 and read(forward(Num{42})) == 42
    """)

    check("""
        range Numbers: One = 1; Two = 2
        function encode(x: ordinal | Bool | I64) => I64:
            match x:
                ordinal: 7
                Bool: 8
                I64: (n) => n
        function forward(k: Numbers) => I64 | Bool: k
        function byte(x: U8 | I64) => I64:
            match x:
                U8: (b) => b
                I64: 0
        42 if encode(forward(Two)) == 1 and encode(Two) == 7 and byte("*"[0]) == 42
    """)

    check("""
        function load(v: @~I64 | @I64 | Bool) => I64:
            match v:
                @~I64: (p) => p[0] += 2
                @I64: (p) => p[0]
                Bool: 0
        function classify(v: @I64 | I64) => I64:
            match v:
                @I64: 3
                I64: 4
        function empty(v: @I64 | Bool) => Bool:
            match v:
                @I64: (p) => p == 0
                Bool: false
        buffer: ~I64[] := [40]
        pair := load(buffer) == 42 and load([41]) == 41
        v: @I64 | Bool := match pair:
            true: [42] if buffer[0] == 42 else false
            false: [0]
        42 if pair and load(v) == 42 and buffer[0] == 42 and classify(0) == 4 and empty(0)
    """)
    check("""
        struct Box: value: I64
        function get(v: Box | Bool) => I64:
            match v:
                Box: (b) => b.value
                Bool: 0
        function f(flag: Bool) => I64 | Bool: (40 if flag else 0) or true
        function n(x: Bool | I64) => I64:
            match x:
                I64: (i) => i
                Bool: 2
        42 if get({42}) == 42 and n(f(true)) + n(f(false)) == 42
    """)

    (root / "other.at").write_text("struct Point: x: I64\n")
    check("""
        import geometry as a, other as b
        struct Node: next: @Node | Bool
        function sum(v: a.Point | b.Point) => I64:
            match v:
                a.Point: (p) => p.x
                b.Point: (p) => -p.x
        function unpack(v: @Node | Bool) => I64:
            match v:
                @Node: 10
                Bool: 20
        node := Node{false}
        42 if sum(a.Point{42}) == 42 and sum(b.Point{42}) == -42 and unpack(&node) == 10 and unpack(node.next) == 20
    """)
    check("""
        range First from 2 to 8 by 2: A; B
        range Second: Zero; One; Two
        function finite(v: First | I64) => I64:
            match v:
                A: 42
                B: 14
                I64: (n) => n
        finite(Two)
    """)

    for source, message in [
        ('v: @I64 | Bool := [3, "no"]', "same type"),
        ("function f() => @I64 | Bool: [1]", "local array storage"),
        ("v: @I64 | @U8 := 0", "null matches several variant alternatives"),
        ("v: I64 | I64 := 1", "duplicate variant alternative"),
        ("v: I64 | := 1", "expected a type name"),
        ('v: I64 | Bool := "x"', "does not match any variant alternative"),
        ("function f(v: I64 | Bool) => I64: v", "expected type 'I64'"),
        ("function f(v: I64 | Bool) => I64 | @U8: v", "does not admit every source alternative"),
        ("function f(v: I64 | Bool): match v: I64: 42", "cover all possible values"),
        ("range Foo: A; B\nfunction f(v: Foo | I64):\n  match v:\n    I64: 1\n    A: 2", "does not cover 'B'"),
        ("range Foo: A\nfunction f(v: ordinal | I64):\n  match v:\n    I64: 1\n    Foo: 2", "cover all possible values"),
        ("function f(v: I64 | Bool):\n  match v:\n    I64 if true: 0\n    Bool: 1", "cover all possible values"),
        ("function f(v: I64 | Bool):\n  match v:\n    @U8: 0\n    _: 1", "subject's type"),
        ("function f(v: I64 | Bool): v + 1", "expected type 'I64'"),
        ("x: ~Bool | I64 := 1\nx += 2\n0", "compound assignment requires a numeric"),
        ("x: Bool | I64 := 1 if false", "requires an explicit else"),
        ("x := true if true else 2", "different types"),
        ("struct S: v: S | I64", "recursive struct has no finite by-value layout"),
        ("struct S: v: Bool | I64\ns: S := {}", "requires an explicit initializer"),
        ("function bad() => @I64 | Bool:\n  n := 1\n  &n", "cannot return the address of a local"),
        ("function bad() => @I64 | Bool:\n  n := 5\n  x: Bool | @I64 := &n\n  x", "cannot return the address of a local"),
    ]:
        check(source, message)
