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
        result = subprocess.run([compiler, "--emit-c"], cwd=root, env=env, capture_output=True, text=True, timeout=10)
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
        function read(k: I64) => I64 | U8@: Things[k]
        function number(v: Bool | U8@ | I64) => I64:
            match v:
                true: 5
                false: 6
                U8@: (s) => s[0]
                I64: (n) => n
        function choose(k: Bool) => U8@ | I64:
            match k:
                true: $Name
                false: $Count
        function widen(b: Bool) => U8@ | I64: b
        42 if number(read(Name)) == 65 and number(choose(false)) == 2 and number(true) == 5 and number(widen(true)) == 1
    """)

    (root / "geometry.at").write_text("structure Point: x: I64\n")
    check("""
        import geometry as geo
        structure Packet: data: Sample | Bool
        structure Sample: point: geo.Point
        structure Arguments: s: Sample; n: Bool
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
        structure S: v: ~I64 | range | I64@
        function score(v: I64@ | I64 | range) => I64:
            match v:
                I64: (n) => n
                range: (t) => match t[Place]:
                    I64: (i) => i
                    _: 0
                I64@: (p) => p[0]
        function update(p: ~S@, ok: Bool) => Void:
            @p.v = Data if ok else 2
        value: ~I64 := 40
        s: ~S := {&value}
        a := score(s.v)
        update(&s, true)
        b := score(s.v)
        update(&s, false)
        42 if a == 40 and b == 65 and score(s.v) == 2
    """)

    check("""
        function count(p: ~I64@) => Bool: (p[0] += 1) == 1
        function choose(p: ~I64@) => Bool | I64: count(p) or 2
        function inspect(v: Bool | I64) => I64:
            match v:
                Bool: (b) => 40 if b
                I64: (n) => n
        n: ~I64 := 0
        values: ~Bool | I64[] := [choose(&n), choose(&n), 0]
        values[2] = true
        p := &values[2]
        p@ = false
        42 if inspect(values[0]) == 40 and inspect(values[1]) == 2 and inspect(values[2]) == 0 and n == 2
    """)

    check("""
        structure Num: n: I64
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
        function pick(flag: Bool) => U8 | Bool: 255 if flag else false
        function tag(v: U8 | I64) => I64:
            match v:
                U8: 1
                I64: 2
        function nullOrByte(v: I64@ | U8) => Bool: v is I64@
        b: U8 := 42
        v := pick(true)
        42 if tag(42) == 2 and tag(b) == 1 and v is U8 and v == 255 and nullOrByte(0)
    """)

    check("""
        function load(v: ~I64@ | I64@ | Bool) => I64:
            match v:
                ~I64@: (p) =>
                    p[0] += 2
                    p[0]
                I64@: (p) => p[0]
                Bool: 0
        function classify(v: I64@ | I64) => I64:
            match v:
                I64@: 3
                I64: 4
        function empty(v: I64@ | Bool) => Bool:
            match v:
                I64@: (p) => p == 0
                Bool: false
        buffer: ~I64[] := [40]
        pair := load(buffer) == 42 and load([41]) == 41
        v: I64@ | Bool := match pair:
            true: [42] if buffer[0] == 42 else false
            false: [0]
        42 if pair and load(v) == 42 and buffer[0] == 42 and classify(0) == 4 and empty(0)
    """)
    check("""
        structure Box: value: I64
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

    (root / "other.at").write_text("structure Point: x: I64\n")
    check("""
        import geometry as a
        import other as b
        structure Node: next: Node@ | Bool
        function sum(v: a.Point | b.Point) => I64:
            match v:
                a.Point: (p) => p.x
                b.Point: (p) => -p.x
        function unpack(v: Node@ | Bool) => I64:
            match v:
                Node@: 10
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

    # An inferred return keeps the ordinal tag even when its number is zero.
    check("""
        range EncodeError: InvalidInput; InvalidReading
        function encodeZero(valid: Bool): 0 if valid else InvalidInput
        function encode(valid: Bool, reading: Bool):
            encodeZero(valid) if reading else InvalidReading
        function classify(x: I64 | EncodeError) => I64:
            match x:
                0: 10
                I64: 11
                InvalidInput: 20
                InvalidReading: 30
        function widened(valid: Bool) => I64: 0 if valid else InvalidInput
        42 if classify(encode(true, true)) == 10 and classify(encode(false, true)) == 20 and classify(encode(true, false)) == 30 and classify(widened(false)) == 10
    """)
    # All ordinary arms contribute, including guarded arms. Cleanup runs once.
    check("""
        structure Box: n: I64
        function choose(i: I64, calls: ~I64@):
            match i:
                0: true
                1 if i > 0: later()
                2: Box{42}
                _: false if i < 0 else 3
                *: calls[0] += 1
        function later(): "hi"
        function score(x: Box | U8@ | I64 | Bool) => I64:
            match x:
                Box: (b) => b.n
                U8@: (s) => s[0]
                Bool: (b) => b
                I64: (n) => n
        calls: ~I64 := 0
        a := score(choose(0, &calls)) == 1 and score(choose(1, &calls)) == 104
        b := score(choose(2, &calls)) == 42 and score(choose(3, &calls)) == 3
        42 if a and b and calls == 4
    """)
    # Already-tagged inputs can have different C layouts and overlapping sets.
    check("""
        structure Box: n: I64
        function choose(i: I64):
            a: Bool | I64 := 10
            b: Box | Bool := Box{22}
            match i:
                0: a
                1: b
                _: true
        function score(i: I64) => I64:
            match choose(i):
                Box: (b) => b.n
                I64: (n) => n
                Bool: (flag) => 10 if flag
        score(0) + score(1) + score(2)
    """)
    check("""
        function first(n: I64):
            if n <= 0: true
            else: second(n - 1)
        function second(n: I64):
            match n:
                0: "x"
                1: 3
                _: first(n - 1)
        function classify(v: Bool | U8@ | I64) => I64:
            match v:
                Bool: 1
                U8@: 2
                I64: 3
        42 if classify(first(0)) == 1 and classify(first(1)) == 2 and classify(first(2)) == 3 and classify(second(4)) == 2
    """)
    check("""
        function self(n: I64):
            if n > 0: self(n - 1)
            else: false
        function narrow(b: Bool): 42 if not b
        narrow(self(3))
    """)
    check("""
        range A: One = 1
        range B: Two = "B"
        function table(b: Bool): A if b else B
        function fetch(b: Bool, key: I64): table(b)[key]
        function number(b: Bool) => I64:
            match fetch(b, 0):
                I64: (n) => n
                U8@: (s) => s[0]
                Bool: 0
        42 if number(true) == 1 and number(false) == 66
    """)
    check("""
        function side(p: ~I64@) => Bool: (p[0] += 1) > 0
        function fallback(b: Bool, p: ~I64@): value := b or (p[0] += 10); value
        function score(v: Bool | I64) => I64:
            match v:
                Bool: (b) => 1 if b
                I64: (n) => n
        n: ~I64 := 0
        first := score(fallback(side(&n), &n))
        second := score(fallback(false, &n))
        42 if first == 1 and second == 11 and n == 11
    """)

    check("""
        function set(p: ~I64@, b: Bool): p[0] = false if b else 42; p[0]
        answer: ~I64 := 0
        set(&answer, false)
        answer
    """)
    check("""
        function dead(): left() + right()
        function left(): dead()
        function right(): dead()
        42
    """)

    check("""
        function f(n: I64):
            v := g(n - 1) if n else true
            p := &v
            @p
        function g(n: I64): f(n - 1) if n else "x"
        function tag(v: Bool | U8@) => I64:
            match v:
                Bool: 1
                U8@: 2
        42 if tag(f(0)) == 1 and tag(g(0)) == 2
    """)

    # Zero is both a valid reading and an error key. Short-circuiting and
    # both forms of if expose only the payload established by the test.
    check("""
        range Error: Invalid; Missing
        function choose(ok: Bool): 0 if ok else Invalid
        function pack(v: I64 | Error) => I64:
            if v is I64: v + 40
            else: Error[v] + 2
        function invalid(v: I64 | Error) => Bool: v is Error and v == Invalid
        sample := choose(true)
        packed := sample + 42 if sample is I64 else 0
        42 if pack(sample) + pack(choose(false)) == packed and invalid(Invalid) and not invalid(0)
    """)

    check("""
        import geometry as geo
        function get(v: geo.Point | I64) => I64:
            if not (v is geo.Point): v
            else: v.x
        function guard(v: geo.Point | Bool) => I64:
            if v is geo.Point and v.x > 0:
                old := v.x
                v := 1
                old + v
            else: 0
        function forward():
            x := later()
            x.x if x is geo.Point else x
        function later(): 1 if false else geo.Point{40}
        42 if get(geo.Point{42}) == 42 and get(7) == 7 and guard(geo.Point{41}) == 42 and forward() == 40
    """)

    # A range tests membership even when ordinals share a tag. A call,
    # including one with a statically known type, must run exactly once.
    check("""
        range Even from 0 to 6 by 2: Zero; Two
        range Odd from 1 to 3: One
        function read(v: ordinal | I64, p: ~I64@) => ordinal | I64:
            p[0] += 1
            v
        function scalar(p: ~I64@) => Bool: (p[0] += 1) > 0
        function accepts(v: ordinal | I64) => Bool:
            if v is Even: Even[v] == v
            else: v is ordinal
        calls: ~I64 := 0
        yes := read(Zero, &calls) is Even
        no := read(One, &calls) is Even
        other := read(0, &calls) is Even
        yesAgain := scalar(&calls) is Bool
        42 if yes and not no and not other and accepts(One) and not accepts(0) and yesAgain and calls == 4
    """)

    # A narrowed name designates the real payload storage, including the
    # small scalar members and a pointer whose pointee is writable.
    check("""
        function load(b: Bool@, c: U8@) => I64: c[0] if b[0] else 0
        function small(b: Bool | I64, c: U8 | I64) => I64:
            if b is Bool and c is U8: load(&b, &c)
            else: 0
        function write(p: ~I64@ | Bool) => I64:
            if p is ~I64@:
                p[0] += 1
                p[0]
            else: 0
        n: ~I64 := 41
        42 if small(true, "*"[0]) == 42 and write(&n) == 42 and n == 42
    """)

    check("""
        structure Box: n: I64
        function matches(v: ~Box | Bool) => Bool:
            before := v is Box
            v = false
            before and v is Bool
        function fallback(v: Box | I64) => I64:
            v is Box or v == 0
        function loop(v: Box | I64) => I64:
            n: ~I64 := 0
            while v is Box and n == 0: n = v.n
            n
        42 if matches(Box{1}) and fallback(0) and loop(Box{42}) == 42
    """)

    check("""
        range Keys: First = 20; Second = 22
        function read(k: Keys) => I64: Keys[k]
        function lookup(v: Keys | I64) => I64:
            match true:
                true if v is ordinal: read(v)
                _: 0
        function add(slot: ~I64@, v: Keys | I64) => Void:
            if v is Keys: dest(slot)[0] = read(v)
        function dest(p: ~I64@): p
        n: ~I64 := 0
        add(&n, First)
        First is Keys
        slots: I64[1 + (Second is Keys)] := [n, lookup(Second)]
        slots[0] + slots[1]
    """)

    # The importing file has its own Count. Resolve Packet in its defining file
    # and compare the canonical Result to the independently inferred return.
    (root / "wire.at").write_text(dedent("""
        type Result = Count | Failure
        type Packet = Frame
        type Count = I64
        range Failure: Empty
        structure Frame: value: Result
        function encode(ok: Bool): 0 if ok else Empty
    """))
    check("""
        import wire as w
        type Count = Bool
        type Answer = w.Result
        function value(v: Answer) => w.Count:
            match v:
                w.Count: (n) => n + 40
                Empty: 2
        packet := w.Packet{w.encode(true)}
        x: Failure | I64 := w.encode(false)
        value(packet.value) + value(x)
    """)
    check("""
        structure Box: n: I64
        structure Other: n: I64
        type Result = Count | Box
        type Full = Result | Bool
        type Count = I64
        type Overlap = Other | Box | I64
        function number(x: Result) => I64:
            match x:
                Box: (b) => b.n
                Count: (n) => n
        function inspect(x: Full) => I64:
            if x is Overlap: number(x)
            else: 1 if x else 0
        function byPointer(p: Result@) => I64: number(@p)
        function snapshot(x: Full) => I64:
            if x is Result:
                r := x
                byPointer(&r)
            else: 0
        function grouped(x: Full) => I64:
            match x:
                Result: (r) => number(r)
                Bool: (b) => b
        function side(p: ~I64@) => Full:
            p[0] += 1
            Box{1}
        n: ~I64 := 0
        once := side(&n) is Result
        42 if once and n == 1 and inspect(Box{40}) + grouped(2) == 42 and inspect(false) == 0 and grouped(true) == 1 and snapshot(Box{42}) == 42
    """)
    check("""
        range Even from 0 to 6 by 2: Zero; Two
        range Odd from 1 to 3: One
        type Number = I64 | Even
        type Keys = Even | Odd
        function classify(v: I64 | ordinal) => I64:
            match v:
                Number: (n) => 10 if n is Even else 20
                ordinal: 30
        function one(k: ordinal) => I64:
            match k:
                Number: (n) => 1 if n is Even else 0
                _: 0
        function covered(k: Odd | Even) => I64:
            match k: Keys: 1
        lengths: I64[1 + (One is Keys)] := [2, 40]
        42 if classify(Zero) == 10 and classify(0) == 20 and classify(One) == 30 and one(Two) == 1 and covered(One) == 1 and lengths[1] == 40
    """)
    check("""
        type CellPtr = ~Cell@
        type Value = I64 | Bool
        structure Cell: v: ~Value
        function set(p: CellPtr, n: I64) => Void: @p.v = n
        function number(p: Value@) => I64:
            v := @p
            v if v is I64 else 0
        type := 1
        cells: ~Cell[] := [{false}]
        for p: CellPtr in cells: set(p, type + 41)
        number(&cells[0].v)
    """)
    check("""
        type List = Node
        structure Node: next: List@; n: I64
        first := List{0, 42}
        second := Node{&first, 0}
        @(second.next).n
    """)

    check("""
        type Ref = ~I64@
        number: ~I64 := 0
        ref: ~Ref := 0
        ref = &number
        ref@ = 42
        slot: I64~@ | Bool := ref
        slot = true
        number if slot is Bool else 0
    """)

    check("""
        type Ref = I64@
        type Slot = Ref@
        type Load = (Slot) => Ref
        function read(slot: I64@@): slot@
        function inspect(v: Slot | Bool):
            match v:
                I64@@: (slot) => slot@@
                Bool: 0
        n := 42; p := &n; slot := &p
        f: Load := read
        inspect(slot) if f(slot) == p
    """)

    (root / "a.at").write_text("import b\ntype First = b.Second\n")
    (root / "b.at").write_text("import a\ntype Second = I64 | a.First\n")
    check("import a", "cyclic type alias")

    for source, message in [
        ("type Bad = I64~@", "binding mutability is not allowed"),
        ("function f(v: I64 | ~U8@): match v: I64: 0", "missing coverage for '~U8@'"),
        ("type A = A", "cyclic type alias"),
        ("type A = B@\ntype B = A", "cyclic type alias"),
        ("type Unused = Missing", "unknown type"),
        ("type A = I64\ntype A = Bool", "type alias name already in use"),
        ("structure A: n: I64\ntype A = I64", "type alias name already in use"),
        ("type A = I64\nstructure A: n: I64", "structure name already in use"),
        ("type A = Bool\nfunction A(): 1", "function name conflicts"),
        ("type wire = Bool\nimport wire", "import name already in use"),
        ("type I64 = Bool", "type alias name already in use"),
        ("range Table: Item\ntype Item = Bool", "name already in use"),
        ("type Pair = Bool | I64\ntype Bad = U8 | Pair | Bool", "duplicate variant alternative"),
        ("v: Bool | U8 := 256", "outside U8 range"),
        ("type P = I64@\nfunction f(p: ~P): 0", "rebinding pointer parameters"),
        ("function f(v: ~I64~@@ | Bool): match v: Bool: 0", "missing coverage for '~I64~@@'"),
        ("type Loop = Box | I64\nstructure Box: v: Loop", "recursive structure has no finite"),
        ("type AB = I64 | Bool\nfunction f(v: AB | U8): match v: AB: 0", "missing coverage"),
        ("type AB = I64 | Bool\nfunction f(v: U8@): v is AB", "cannot match the subject"),
        ("type AB = I64 | Bool\nfunction f(v: AB | U8): if v is AB: &v", "bind the narrowed variant"),
        ("function f(v: I64 | Bool): v is U8@", "cannot match the subject"),
        ("function f(v: I64 | Bool): v is MissingType", "unknown type"),
        ("function f(v: Bool): v is", "expected a type name"),
        ("function f(v: I64 | Bool): v is I64 is Bool", "chained comparisons"),
        ("function f(v: ~Bool | I64) => I64: v if v is I64 else 0", "expected type 'I64'"),
        ("function f(v: Bool | I64) => I64: b := v is I64; v if b else 0", "expected type 'I64'"),
        ("function f(v: Bool | I64) => I64: x := v if v is I64 else 0; v", "expected type 'I64'"),
        ("function f(v: Bool | I64) => I64@: &v if v is I64 else 0", "address of a value parameter"),
        ("function f(v: Bool | I64): if v is I64: v = 2", "requires writable storage"),
        ("function bad(b: Bool):\n  n := 1\n  &n if b else false", "cannot return the address of a local"),
        ("function grow(b: Bool):\n  v := grow(false)\n  &v if b else 0", "recursive storage type"),
        ("function f(b: Bool): x := [1] if b else 0; 42", "mixed array result types"),
        ('v: I64@ | Bool := [3, "no"]', "same type"),
        ("function f() => I64@ | Bool: [1]", "local array storage"),
        ("v: I64@ | U8@ := 0", "null matches several variant alternatives"),
        ("v: I64 | I64 := 1", "duplicate variant alternative"),
        ("v: I64 | := 1", "expected a type name"),
        ('v: I64 | Bool := "x"', "does not match any variant alternative"),
        ("function f(v: I64 | Bool) => I64: v", "expected type 'I64'"),
        ("function f(v: I64 | Bool) => I64 | U8@: v", "does not admit every source alternative"),
        ("function f(v: I64 | Bool): match v: I64: 42", "cover all possible values"),
        ("range Foo: A; B\nfunction f(v: Foo | I64):\n  match v:\n    I64: 1\n    A: 2", "does not cover 'B'"),
        ("range Foo: A\nfunction f(v: ordinal | I64):\n  match v:\n    I64: 1\n    Foo: 2", "cover all possible values"),
        ("function f(v: I64 | Bool):\n  match v:\n    I64 if true: 0\n    Bool: 1", "cover all possible values"),
        ("function f(v: I64 | Bool):\n  match v:\n    U8@: 0\n    _: 1", "subject's type"),
        ("function f(v: I64 | Bool): v + 1", "expected type 'I64'"),
        ("x: ~Bool | I64 := 1\nx += 2\n0", "compound assignment requires a numeric"),
        ("x: Bool | I64 := 1 if false", "requires an explicit else"),
        ("x := true if true else 2\nmatch x: Bool: 0", "missing coverage for 'I64'"),
        ("structure S: v: S | I64", "recursive structure has no finite by-value layout"),
        ("structure S: v: Bool | I64\ns: S := {}", "requires an explicit initializer"),
        ("function bad() => I64@ | Bool:\n  n := 1\n  &n", "cannot return the address of a local"),
        ("function bad() => I64@ | Bool:\n  n := 5\n  x: Bool | I64@ := &n\n  x", "cannot return the address of a local"),
    ]:
        check(source, message)
